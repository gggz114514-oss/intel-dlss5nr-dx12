#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "ipc_protocol.h"
#include "hotkey_manager.h"
#include "overlay_panel.h"
#include "upscaler_interface.h"
#include "window_capture.h"
#include "presenter_cursor.h"
#include "screenshot.h"
#include <shellapi.h>
#include <windowsx.h>

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <imgui_impl_win32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <DirectXMath.h>
#include <wrl/client.h>

#include <nr_bridge.h>
#include <nr_input_contract.h>
#include <nr_intel_composite.h>

#include <xess_fg/xefg_swapchain.h>
#include <xess_fg/xefg_swapchain_d3d12.h>
#include <xell/xell.h>
#include <xell/xell_d3d12.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <share.h>
#include <string>
#include <thread>
#include <tuple>
#include <utility>

namespace
{
static_assert(sizeof(ovl::IntelNrOverlayIpc) == 488 && offsetof(ovl::IntelNrOverlayIpc, frameSeq) == 56 &&
                  offsetof(ovl::IntelNrOverlayIpc, presenterAliveTick) == 152,
              "IPC ABI mismatch");
using Microsoft::WRL::ComPtr;
using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                      UINT, UINT, ID3DBlob**, ID3DBlob**);

constexpr UINT64 PresenterAck(UINT64 previousAck, UINT64 presentedSeq, bool reNativeFeed, bool paced)
{
    // RE already limits the producer to two in flight and waits for the fence for frame N
    // before publishing N+2. A startup or resize can skip directly to a newer snapshot.
    if (reNativeFeed || !paced)
        return presentedSeq;
    constexpr UINT64 queued = ovl::kOverlaySlots - 1;
    return std::min(presentedSeq, std::max(previousAck + 1, presentedSeq > queued ? presentedSeq - queued : 1));
}

static_assert(PresenterAck(0, 3, true, true) == 3, "RE startup must acknowledge a skipped snapshot");
static_assert(PresenterAck(3, 4, true, true) == 4, "RE steady state must advance one slot");
static_assert(PresenterAck(0, 3, false, true) == 1, "Other paced feeders retain single-slot release");

FILE* g_logFile = nullptr;
FILE* g_crashLog = nullptr;
std::mutex g_logMu;
std::condition_variable g_logCv;
std::deque<std::string> g_logQueue;
bool g_logStop = false;
std::thread g_logThread;

void OpenLog(const std::filesystem::path& exeDir)
{
    const auto p = exeDir / L"intel_nr_overlay.log";
    const auto previous = exeDir / L"intel_nr_overlay.prev.log";
    DWORD rotationError = 0;
    if (GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES &&
        !MoveFileExW(p.c_str(), previous.c_str(), MOVEFILE_REPLACE_EXISTING))
        rotationError = GetLastError();
    // Append so a separate crash stream can write without taking the logger's lock.
    g_logFile = _wfsopen(p.c_str(), L"a", _SH_DENYNO);
    if (!g_logFile)
        return;
    g_crashLog = _wfsopen(p.c_str(), L"a", _SH_DENYNO);
    if (rotationError)
        std::fprintf(g_logFile, "[ERR] Log rotation failed: Win32=%lu\n", rotationError);
    g_logStop = false;
    g_logThread = std::thread([] {
        std::deque<std::string> batch;
        for (;;)
        {
            {
                std::unique_lock<std::mutex> lk(g_logMu);
                g_logCv.wait(lk, [] { return g_logStop || !g_logQueue.empty(); });
                batch.swap(g_logQueue);
                if (batch.empty() && g_logStop)
                    break;
            }
            for (const auto& line : batch)
                std::fwrite(line.data(), 1, line.size(), g_logFile);
            std::fflush(g_logFile);
            batch.clear();
        }
        std::fflush(g_logFile);
    });
}

LONG WINAPI LogUnhandledException(EXCEPTION_POINTERS* fault)
{
    if (g_crashLog && fault && fault->ExceptionRecord)
    {
        const auto& record = *fault->ExceptionRecord;
        HMODULE module = nullptr;
        wchar_t modulePath[MAX_PATH] = L"(unknown)";
        uintptr_t offset = 0;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(record.ExceptionAddress), &module))
        {
            GetModuleFileNameW(module, modulePath, ARRAYSIZE(modulePath));
            offset = reinterpret_cast<uintptr_t>(record.ExceptionAddress) - reinterpret_cast<uintptr_t>(module);
        }
        const auto* leaf = std::wcsrchr(modulePath, L'\\');
        char utf8[MAX_PATH * 4] {};
        WideCharToMultiByte(CP_UTF8, 0, leaf ? leaf + 1 : modulePath, -1, utf8, ARRAYSIZE(utf8), nullptr, nullptr);
        std::fprintf(g_crashLog, "[ERR] Unhandled exception Code=0x%08lX Address=%p Module=%s Offset=0x%llX\n",
                     record.ExceptionCode, record.ExceptionAddress, utf8, static_cast<unsigned long long>(offset));
        std::fflush(g_crashLog);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void LogLine(const char* level, const char* fmt, ...)
{
    if (!g_logFile)
        return;
    SYSTEMTIME st {};
    GetLocalTime(&st);
    char prefix[48];
    const int plen = std::snprintf(prefix, sizeof(prefix), "[%02u:%02u:%02u.%03u] [%s] ",
                                   st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, level);
    char stackBuf[512];
    va_list args;
    va_start(args, fmt);
    va_list argsCopy;
    va_copy(argsCopy, args);
    const int n = std::vsnprintf(stackBuf, sizeof(stackBuf), fmt, args);
    va_end(args);

    std::string line;
    if (plen > 0)
        line.append(prefix, static_cast<size_t>(plen));
    if (n >= 0 && static_cast<size_t>(n) < sizeof(stackBuf))
    {
        line.append(stackBuf, static_cast<size_t>(n));
    }
    else if (n > 0)
    {
        std::string dyn(static_cast<size_t>(n) + 1, '\0');
        std::vsnprintf(dyn.data(), dyn.size(), fmt, argsCopy);
        line.append(dyn.data(), static_cast<size_t>(n));
    }
    va_end(argsCopy);
    line.push_back('\n');

    {
        std::lock_guard<std::mutex> lock(g_logMu);
        if (g_logQueue.size() < 2048)
            g_logQueue.push_back(std::move(line));
    }
    g_logCv.notify_one();
}

DWORD ProcessIntegrity(HANDLE process)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return 0;
    alignas(TOKEN_MANDATORY_LABEL) BYTE data[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE] {};
    DWORD returned = 0, rid = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, data, sizeof(data), &returned))
    {
        PSID sid = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(data)->Label.Sid;
        const BYTE count = *GetSidSubAuthorityCount(sid);
        if (count)
            rid = *GetSidSubAuthority(sid, count - 1);
    }
    CloseHandle(token);
    return rid;
}

void CheckCaptureHotkeyIntegrity(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
    {
        if (GetLastError() == ERROR_ACCESS_DENIED)
            LogLine("WARN", "无法查询目标游戏权限，全局快捷键拦截可能受 Windows UIPI 限制");
        return;
    }
    const DWORD target = ProcessIntegrity(process);
    const DWORD current = ProcessIntegrity(GetCurrentProcess());
    CloseHandle(process);
    LogLine("INFO", "Capture input integrity: game=%lu presenter=%lu", target, current);
    if (current && target > current)
        LogLine("WARN", "目标游戏权限高于增强进程，快捷键可能受 Windows UIPI 限制；可用 Manager 打开增强面板");
}

void CloseLog()
{
    {
        std::lock_guard<std::mutex> lock(g_logMu);
        g_logStop = true;
    }
    g_logCv.notify_all();
    if (g_logThread.joinable())
        g_logThread.join();
    if (g_logFile)
    {
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
    if (g_crashLog)
    {
        auto* crash = std::exchange(g_crashLog, nullptr);
        std::fclose(crash);
    }
}

void CaptureLog(const char* fmt, ...)
{
    char message[512] {};
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    if (std::strncmp(message, "[ERR] ", 6) == 0)
        LogLine("ERR", "%s", message + 6);
    else
        LogLine("CAP", "%s", message);
}

bool CheckHr(const char* stage, HRESULT hr)
{
    if (FAILED(hr))
        LogLine("ERR", "%s failed: HRESULT=0x%08X", stage, unsigned(hr));
    return SUCCEEDED(hr);
}

struct XeFgApi
{
    HMODULE mod = nullptr;
    decltype(&xefgSwapChainD3D12CreateContext) CreateContext = nullptr;
    decltype(&xefgSwapChainGetProperties) GetProperties = nullptr;
    decltype(&xefgSwapChainD3D12InitFromSwapChainDesc) InitFromDesc = nullptr;
    decltype(&xefgSwapChainD3D12GetSwapChainPtr) GetSwapChainPtr = nullptr;
    decltype(&xefgSwapChainTagFrameConstants) TagFrameConstants = nullptr;
    decltype(&xefgSwapChainD3D12TagFrameResource) TagFrameResource = nullptr;
    decltype(&xefgSwapChainSetPresentId) SetPresentId = nullptr;
    decltype(&xefgSwapChainSetEnabled) SetEnabled = nullptr;
    decltype(&xefgSwapChainGetLastPresentStatus) GetLastPresentStatus = nullptr;
    decltype(&xefgSwapChainSetNumInterpolatedFrames) SetNumInterpolatedFrames = nullptr;
    decltype(&xefgSwapChainSetLatencyReduction) SetLatencyReduction = nullptr;
    decltype(&xefgSwapChainSetUiCompositionState) SetUiCompositionState = nullptr;
    decltype(&xefgSwapChainSetLoggingCallback) SetLoggingCallback = nullptr;
    decltype(&xefgSwapChainDestroy) Destroy = nullptr;

    bool Load(const std::filesystem::path& dir)
    {
        const auto dll = dir / L"libxess_fg.dll";
        mod = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!mod)
        {
            LogLine("ERR", "LoadLibraryExW(libxess_fg.dll) failed err=%lu", GetLastError());
            return false;
        }
#define LOAD_SYM(field, sym) field = reinterpret_cast<decltype(field)>(GetProcAddress(mod, sym))
        LOAD_SYM(CreateContext, "xefgSwapChainD3D12CreateContext");
        LOAD_SYM(GetProperties, "xefgSwapChainGetProperties");
        LOAD_SYM(InitFromDesc, "xefgSwapChainD3D12InitFromSwapChainDesc");
        LOAD_SYM(GetSwapChainPtr, "xefgSwapChainD3D12GetSwapChainPtr");
        LOAD_SYM(TagFrameConstants, "xefgSwapChainTagFrameConstants");
        LOAD_SYM(TagFrameResource, "xefgSwapChainD3D12TagFrameResource");
        LOAD_SYM(SetPresentId, "xefgSwapChainSetPresentId");
        LOAD_SYM(SetEnabled, "xefgSwapChainSetEnabled");
        LOAD_SYM(GetLastPresentStatus, "xefgSwapChainGetLastPresentStatus");
        LOAD_SYM(SetNumInterpolatedFrames, "xefgSwapChainSetNumInterpolatedFrames");
        LOAD_SYM(SetLatencyReduction, "xefgSwapChainSetLatencyReduction");
        LOAD_SYM(SetUiCompositionState, "xefgSwapChainSetUiCompositionState");
        LOAD_SYM(SetLoggingCallback, "xefgSwapChainSetLoggingCallback");
        LOAD_SYM(Destroy, "xefgSwapChainDestroy");
#undef LOAD_SYM
        return CreateContext && GetProperties && InitFromDesc && GetSwapChainPtr && TagFrameConstants &&
               TagFrameResource && SetPresentId && SetEnabled && Destroy;
    }
};

struct XeLlApi
{
    HMODULE mod = nullptr;
    decltype(&xellD3D12CreateContext) CreateContext = nullptr;
    decltype(&xellDestroyContext) DestroyContext = nullptr;
    decltype(&xellSetSleepMode) SetSleepMode = nullptr;
    decltype(&xellSleep) SleepFrame = nullptr;
    decltype(&xellAddMarkerData) AddMarkerData = nullptr;

    bool Load(const std::filesystem::path& dir)
    {
        const auto dll = dir / L"libxell.dll";
        mod = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!mod)
            return false;
        CreateContext = reinterpret_cast<decltype(CreateContext)>(GetProcAddress(mod, "xellD3D12CreateContext"));
        DestroyContext = reinterpret_cast<decltype(DestroyContext)>(GetProcAddress(mod, "xellDestroyContext"));
        SetSleepMode = reinterpret_cast<decltype(SetSleepMode)>(GetProcAddress(mod, "xellSetSleepMode"));
        SleepFrame = reinterpret_cast<decltype(SleepFrame)>(GetProcAddress(mod, "xellSleep"));
        AddMarkerData = reinterpret_cast<decltype(AddMarkerData)>(GetProcAddress(mod, "xellAddMarkerData"));
        return CreateContext != nullptr && DestroyContext != nullptr;
    }
};

void XeFgLogCallback(const char* msg, xefg_swapchain_logging_level_t lvl, void*)
{
    if (lvl >= XEFG_SWAPCHAIN_LOGGING_LEVEL_INFO && msg)
        LogLine("XeFG", "%s", msg);
}

struct RuntimeConfig
{
    uint32_t abi_size;
    const char* manifest_dir;
    const char* cache_dir;
    const char* status_json_path;
    uint32_t output_ring_slots;
    uint32_t log_verbose;
};

using AttachFn = int (*)(ID3D12Device*, const RuntimeConfig*, int (*)(const void*));
using ShutdownFn = int (*)();

std::atomic<NRB_Processor*> g_regSlot { nullptr };

int RegisterProc(const void* p)
{
    auto* slot = g_regSlot.load(std::memory_order_acquire);
    if (!slot)
        return 0;
    if (!p)
    {
        *slot = {};
        return 1;
    }
    const auto* v = static_cast<const NRB_Processor*>(p);
    if (v->abi_size != sizeof(*v) || !v->process || !v->retire)
        return 0;
    *slot = *v;
    return 1;
}

D3DCompileFn GetSystemD3DCompile()
{
    static const auto fn = []() -> D3DCompileFn
    {
        wchar_t sys[MAX_PATH] {};
        const UINT len = GetSystemDirectoryW(sys, MAX_PATH);
        if (!len || len >= MAX_PATH)
            return nullptr;
        const std::wstring path = std::wstring(sys) + L"\\d3dcompiler_47.dll";
        const HMODULE mod = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return mod ? reinterpret_cast<D3DCompileFn>(GetProcAddress(mod, "D3DCompile")) : nullptr;
    }();
    return fn;
}

constexpr const char* kFormatConvertHlsl = R"(
Texture2D<float4> g_in : register(t0);
RWTexture2D<float4> g_out : register(u0);
cbuffer Params : register(b0)
{
    uint width;
    uint height;
    uint pad0;
    uint pad1;
};
[numthreads(8, 8, 1)]
void cs_copy(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x < width && tid.y < height)
        g_out[tid.xy] = g_in.Load(int3(tid.xy, 0));
}
struct VSOut
{
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
};
VSOut vs_full(uint id : SV_VertexID)
{
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    o.uv = uv;
    return o;
}
float4 ps_copy(VSOut i) : SV_TARGET
{
    uint2 extent;
    g_in.GetDimensions(extent.x, extent.y);
    return g_in.Load(int3(min(uint2(i.uv * extent), extent - 1), 0));
}
)";

constexpr const char* kStabilizerHlsl = R"(
Texture2D<float4> g_orig : register(t0);
Texture2D<float4> g_nr : register(t1);
Texture2D<float2> g_mv : register(t2);
Texture2D<float> g_depth : register(t3);
Texture2D<float4> g_hist : register(t4);
RWTexture2D<float4> g_out : register(u0);
RWTexture2D<float4> g_nextHist : register(u1);
cbuffer StabParams : register(b0)
{
    uint width;
    uint height;
    uint flags;
    uint pad0;
    float mvScaleX;
    float mvScaleY;
    float alpha;
    float threshold;
};
float3 EncodeCol(float3 c, bool isHdr)
{
    c = max(c, 0.0f);
    if (!isHdr) return saturate(c);
    c = clamp(c, 0.0f, 65504.0f);
    float3 t = c / (1.0f + c);
    return t <= 0.0031308f ? 12.92f * t : 1.055f * pow(t, 1.0f / 2.4f) - 0.055f;
}
float3 DecodeCol(float3 e, bool isHdr)
{
    if (!isHdr) return saturate(e);
    float3 t = clamp(e, 0.0f, 0.99999326f);
    t = t <= 0.04045f ? t / 12.92f : pow((t + 0.055f) / 1.055f, 2.4f);
    return clamp(t / max(1.0f - t, 1e-7f), 0.0f, 65504.0f);
}
float DepthKey(int2 p, bool hasDepth, bool invDepth)
{
    if (!hasDepth) return 0.5f;
    float d = g_depth.Load(int3(p, 0));
    if (!isfinite(d) || d < 0.0f || d > 1.0f) return -1.0f;
    return invDepth ? d : (1.0f - d);
}
void AccumHist(int2 p, float w, float key, bool hasDepth, inout float3 sum, inout float total)
{
    float4 h = g_hist.Load(int3(p, 0));
    if (all(isfinite(h)) && h.a >= 0.0f)
    {
        if (!hasDepth || abs(h.a - key) <= 0.1f * max(max(h.a, key), 1e-6f))
        {
            sum += h.rgb * w;
            total += w;
        }
    }
}
[numthreads(8, 8, 1)]
void cs_stabilize(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= width || tid.y >= height) return;
    int2 p = int2(tid.xy);
    bool hasHist = (flags & 1u) != 0;
    bool invDepth = (flags & 2u) != 0;
    bool hasDepth = (flags & 4u) != 0;
    bool isHdr = (flags & 8u) != 0;
    bool hasMv = (flags & 16u) != 0;
    bool allowZeroMv = (flags & 32u) != 0;
    float effThresh = hasMv ? threshold : min(threshold, 0.15f);

    float4 orig = g_orig.Load(int3(p, 0));
    float4 nr = g_nr.Load(int3(p, 0));
    bool colOk = all(isfinite(orig.rgb)) && all(isfinite(nr.rgb));
    float3 oSafe = all(isfinite(orig.rgb)) ? orig.rgb : 0.0f;
    float3 nSafe = all(isfinite(nr.rgb)) ? nr.rgb : oSafe;

    float3 encO = EncodeCol(oSafe, isHdr);
    float3 residual = EncodeCol(nSafe, isHdr) - encO;
    float3 filtered = residual;

    int2 tap = p;
    float key = DepthKey(p, hasDepth, invDepth);
    if (hasDepth && key >= 0.0f)
    {
        float best = key;
        [unroll] for (int y = -1; y <= 1; ++y)
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            int2 q = clamp(p + int2(x, y), int2(0, 0), int2(int(width) - 1, int(height) - 1));
            float k = DepthKey(q, true, invDepth);
            if (k > best) { best = k; tap = q; }
        }
    }

    float2 mv = hasMv ? g_mv.Load(int3(tap, 0)) : float2(0.0f, 0.0f);
    bool mvOk = all(isfinite(mv));
    float2 prev = float2(p) + mv * float2(mvScaleX, mvScaleY);
    bool valid = hasHist && (hasMv || allowZeroMv) && colOk && mvOk && key >= 0.0f && all(isfinite(prev)) &&
                 all(prev >= 0.0f) && all(prev <= float2(float(width) - 1.0f, float(height) - 1.0f));
    if (valid)
    {
        int2 lo = int2(floor(prev));
        int2 hi = min(lo + int2(1, 1), int2(int(width) - 1, int(height) - 1));
        float2 f = frac(prev);
        float3 sum = 0.0f;
        float total = 0.0f;
        AccumHist(lo, (1.0f - f.x) * (1.0f - f.y), key, hasDepth, sum, total);
        AccumHist(int2(hi.x, lo.y), f.x * (1.0f - f.y), key, hasDepth, sum, total);
        AccumHist(int2(lo.x, hi.y), (1.0f - f.x) * f.y, key, hasDepth, sum, total);
        AccumHist(hi, f.x * f.y, key, hasDepth, sum, total);
        if (total > 1e-6f)
        {
            float3 hAvg = sum / total;
            filtered = lerp(residual, clamp(hAvg, residual - effThresh, residual + effThresh), alpha);
        }
    }

    g_nextHist[p] = float4(filtered, (colOk && mvOk && key >= 0.0f) ? key : -1.0f);
    g_out[p] = float4(DecodeCol(encO + filtered, isHdr), nr.a);
}
)";

constexpr const char* kHudHlsl = R"(
cbuffer HudParams : register(b0)
{
    uint hudX;
    uint hudY;
    uint hudW;
    uint hudH;
    uint4 lines[6];
};
struct VSOut
{
    float4 pos : SV_POSITION;
};
VSOut vs_hud(uint id : SV_VertexID)
{
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return o;
}
uint2 PackG(uint r0, uint r1, uint r2, uint r3, uint r4, uint r5, uint r6)
{
    return uint2(r0 | (r1 << 5) | (r2 << 10) | (r3 << 15) | (r4 << 20) | (r5 << 25), r6);
}
uint2 GlyphBits(uint ch)
{
    switch (ch)
    {
    case 48u: return PackG(0x0E,0x11,0x13,0x15,0x19,0x11,0x0E); // 0
    case 49u: return PackG(0x04,0x0C,0x04,0x04,0x04,0x04,0x0E); // 1
    case 50u: return PackG(0x0E,0x11,0x01,0x06,0x08,0x10,0x1F); // 2
    case 51u: return PackG(0x1E,0x01,0x01,0x0E,0x01,0x01,0x1E); // 3
    case 52u: return PackG(0x02,0x06,0x0A,0x12,0x1F,0x02,0x02); // 4
    case 53u: return PackG(0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E); // 5
    case 54u: return PackG(0x06,0x08,0x10,0x1E,0x11,0x11,0x0E); // 6
    case 55u: return PackG(0x1F,0x01,0x02,0x04,0x08,0x08,0x08); // 7
    case 56u: return PackG(0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E); // 8
    case 57u: return PackG(0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C); // 9
    case 65u: return PackG(0x0E,0x11,0x11,0x1F,0x11,0x11,0x11); // A
    case 66u: return PackG(0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E); // B
    case 67u: return PackG(0x0E,0x11,0x10,0x10,0x10,0x11,0x0E); // C
    case 68u: return PackG(0x1E,0x11,0x11,0x11,0x11,0x11,0x1E); // D
    case 69u: return PackG(0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F); // E
    case 70u: return PackG(0x1F,0x10,0x10,0x1E,0x10,0x10,0x10); // F
    case 71u: return PackG(0x0E,0x11,0x10,0x17,0x11,0x11,0x0E); // G
    case 72u: return PackG(0x11,0x11,0x11,0x1F,0x11,0x11,0x11); // H
    case 73u: return PackG(0x0E,0x04,0x04,0x04,0x04,0x04,0x0E); // I
    case 74u: return PackG(0x07,0x02,0x02,0x02,0x02,0x12,0x0C); // J
    case 75u: return PackG(0x11,0x12,0x14,0x18,0x14,0x12,0x11); // K
    case 76u: return PackG(0x10,0x10,0x10,0x10,0x10,0x10,0x1F); // L
    case 77u: return PackG(0x11,0x1B,0x15,0x15,0x11,0x11,0x11); // M
    case 78u: return PackG(0x11,0x19,0x15,0x13,0x11,0x11,0x11); // N
    case 79u: return PackG(0x0E,0x11,0x11,0x11,0x11,0x11,0x0E); // O
    case 80u: return PackG(0x1E,0x11,0x11,0x1E,0x10,0x10,0x10); // P
    case 82u: return PackG(0x1E,0x11,0x11,0x1E,0x14,0x12,0x11); // R
    case 83u: return PackG(0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E); // S
    case 84u: return PackG(0x1F,0x04,0x04,0x04,0x04,0x04,0x04); // T
    case 85u: return PackG(0x11,0x11,0x11,0x11,0x11,0x11,0x0E); // U
    case 86u: return PackG(0x11,0x11,0x11,0x11,0x11,0x0A,0x04); // V
    case 87u: return PackG(0x11,0x11,0x11,0x15,0x15,0x1B,0x11); // W
    case 88u: return PackG(0x11,0x11,0x0A,0x04,0x0A,0x11,0x11); // X
    case 89u: return PackG(0x11,0x11,0x0A,0x04,0x04,0x04,0x04); // Y
    case 46u: return PackG(0x00,0x00,0x00,0x00,0x00,0x0C,0x0C); // .
    case 58u: return PackG(0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00); // :
    case 45u: return PackG(0x00,0x00,0x00,0x1F,0x00,0x00,0x00); // -
    case 47u: return PackG(0x01,0x02,0x02,0x04,0x08,0x08,0x10); // /
    case 40u: return PackG(0x02,0x04,0x08,0x08,0x08,0x04,0x02); // (
    case 41u: return PackG(0x08,0x04,0x02,0x02,0x02,0x04,0x08); // )
    case 124u: return PackG(0x04,0x04,0x04,0x04,0x04,0x04,0x04); // |
    default: return uint2(0u, 0u);
    }
}
float4 ps_hud(VSOut i) : SV_TARGET
{
    int2 lp = int2(floor(i.pos.xy)) - int2(int(hudX), int(hudY));
    if (lp.x < 0 || lp.y < 0 || lp.x >= int(hudW) || lp.y >= int(hudH))
        discard;

    float4 col = float4(0.04f, 0.06f, 0.09f, 0.74f);
    if (lp.x == 0 || lp.y == 0 || lp.x == int(hudW) - 1 || lp.y == int(hudH) - 1)
        col = float4(0.24f, 0.56f, 0.78f, 0.88f);

    int tx = lp.x - 8;
    int ty = lp.y - 6;
    if (tx >= 0 && ty >= 0)
    {
        uint colIdx = uint(tx) / 12u;
        uint lineIdx = uint(ty) / 18u;
        uint sx = uint(tx) % 12u;
        uint sy = uint(ty) % 18u;
        if (lineIdx < 3u && colIdx < 30u && sx < 10u && sy < 14u)
        {
            uint gx = sx >> 1u;
            uint gy = sy >> 1u;
            uint wordIdx = colIdx >> 2u;
            uint4 v = lines[lineIdx * 2u + (wordIdx >> 2u)];
            uint comp = wordIdx & 3u;
            uint packed = (comp == 0u) ? v.x : ((comp == 1u) ? v.y : ((comp == 2u) ? v.z : v.w));
            uint ch = (packed >> ((colIdx & 3u) * 8u)) & 0xFFu;
            uint2 g = GlyphBits(ch);
            uint rowBits = (gy < 6u) ? ((g.x >> (gy * 5u)) & 0x1Fu) : (g.y & 0x1Fu);
            if (((rowBits >> (4u - gx)) & 1u) != 0u)
            {
                if (lineIdx == 0u) col = float4(0.45f, 0.96f, 0.70f, 1.0f);
                else if (lineIdx == 1u) col = float4(0.68f, 0.90f, 1.00f, 1.0f);
                else col = float4(0.95f, 0.90f, 0.65f, 1.0f);
            }
        }
    }
    return col;
}
)";

ComPtr<ID3D12Resource> CreateTex2D(ID3D12Device* dev, UINT w, UINT h, DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags,
                                   D3D12_RESOURCE_STATES initial)
{
    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = fmt;
    desc.Flags = flags;
    D3D12_HEAP_PROPERTIES hp {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    ComPtr<ID3D12Resource> res;
    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &desc, initial, nullptr, IID_PPV_ARGS(&res))))
        return {};
    return res;
}

HRESULT WaitFenceCpu(ID3D12Fence* fence, UINT64 val, DWORD timeoutMs = 2000)
{
    if (!fence || val == 0)
        return S_OK;
    const UINT64 completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX)
        return DXGI_ERROR_DEVICE_REMOVED;
    if (completed >= val)
        return S_OK;
    thread_local struct EvWrap
    {
        HANDLE h = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        ~EvWrap() { if (h) CloseHandle(h); }
    } ev;
    if (!ev.h)
        return HRESULT_FROM_WIN32(GetLastError());
    ResetEvent(ev.h);
    const HRESULT hr = fence->SetEventOnCompletion(val, ev.h);
    if (FAILED(hr))
        return hr;
    const auto wait = WaitForSingleObject(ev.h, timeoutMs);
    if (wait == WAIT_OBJECT_0)
        return fence->GetCompletedValue() == UINT64_MAX ? DXGI_ERROR_DEVICE_REMOVED : S_OK;
    return HRESULT_FROM_WIN32(wait == WAIT_FAILED ? GetLastError() : ERROR_TIMEOUT);
}

static constexpr const char* kStage2ScaleHlsl = R"(
Texture2D<float4> g_srcA : register(t0);
Texture2D<float4> g_srcB : register(t1);
RWTexture2D<float4> g_dst : register(u0);
cbuffer Params : register(b0)
{
    uint inW;
    uint inH;
    uint outW;
    uint outH;
    uint mode; // 0 = bilinear scale g_srcA (inW x inH -> outW x outH), 1 = split left=bilinear(g_srcA) right=g_srcB(outW x outH)
    uint pad0;
    uint pad1;
    uint pad2;
};

float4 SampleBilinearIn(float2 uv)
{
    float2 fc = uv * float2(inW, inH) - 0.5;
    int2 p0 = clamp(int2(floor(fc)), int2(0, 0), int2(int(inW) - 1, int(inH) - 1));
    int2 p1 = min(p0 + int2(1, 1), int2(int(inW) - 1, int(inH) - 1));
    float2 f = saturate(fc - float2(p0));
    float4 c00 = g_srcA.Load(int3(p0.x, p0.y, 0));
    float4 c10 = g_srcA.Load(int3(p1.x, p0.y, 0));
    float4 c01 = g_srcA.Load(int3(p0.x, p1.y, 0));
    float4 c11 = g_srcA.Load(int3(p1.x, p1.y, 0));
    return lerp(lerp(c00, c10, f.x), lerp(c01, c11, f.x), f.y);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= outW || id.y >= outH) return;
    if (mode == 1 && id.x >= (outW / 2))
    {
        g_dst[id.xy] = g_srcB.Load(int3(id.xy, 0));
        return;
    }
    float2 uv = (float2(id.xy) + 0.5) / float2(outW, outH);
    g_dst[id.xy] = SampleBilinearIn(uv);
}
)";

static constexpr const char* kStage2AlignHlsl = R"(
Texture2D<float2> g_mv : register(t0);
Texture2D<float> g_depth : register(t1);
RWTexture2D<float2> g_outMv : register(u0);
RWTexture2D<float> g_outDepth : register(u1);
cbuffer Params : register(b0)
{
    uint inW;
    uint inH;
    uint outW;
    uint outH;
    uint hasMv;
    uint hasDepth;
    uint contentX;
    uint contentY;
    uint contentW;
    uint contentH;
};

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= outW || id.y >= outH) return;
    uint2 contentPixel = id.xy - uint2(contentX, contentY);
    if (contentPixel.x >= contentW || contentPixel.y >= contentH)
    {
        g_outMv[id.xy] = 0;
        g_outDepth[id.xy] = 0.5;
        return;
    }
    float2 scale = float2(contentW, contentH) / float2(inW, inH);
    uint2 src = min(uint2((float2(contentPixel) + 0.5) / scale), uint2(inW - 1, inH - 1));
    g_outMv[id.xy] = hasMv ? g_mv.Load(int3(src, 0)) * scale : float2(0.0, 0.0);
    g_outDepth[id.xy] = hasDepth ? g_depth.Load(int3(src, 0)) : 0.5;
}
)";

struct Stage2Slot
{
    ComPtr<ID3D12Resource> srInTex;
    ComPtr<ID3D12Resource> srOutTex;
    ComPtr<ID3D12Resource> srSplitTex;
    ComPtr<ID3D12Resource> alignedMv;
    ComPtr<ID3D12Resource> alignedDepth;
    ComPtr<ID3D12CommandAllocator> preAlloc;
    ComPtr<ID3D12GraphicsCommandList> preList;
    ComPtr<ID3D12CommandAllocator> postAlloc;
    ComPtr<ID3D12GraphicsCommandList> postList;
    ComPtr<ID3D12DescriptorHeap> heap;
};

struct NrSlot
{
    ComPtr<ID3D12CommandAllocator> preAlloc;
    ComPtr<ID3D12GraphicsCommandList> preList;
    ComPtr<ID3D12CommandAllocator> postAlloc;
    ComPtr<ID3D12GraphicsCommandList> postList;
    ComPtr<ID3D12DescriptorHeap> convHeap;
    ComPtr<ID3D12Resource> bbCopy;
    ComPtr<ID3D12Resource> srcCopy;
    ComPtr<ID3D12Resource> mvTex;
    ComPtr<ID3D12Resource> depthTex;
    ComPtr<ID3D12Resource> dstOut;
    ComPtr<ID3D12Resource> stabOut;
    ComPtr<ID3D12DescriptorHeap> stabHeap;
    ComPtr<ID3D12Resource> nrReadyTex;
    ComPtr<ID3D12Fence> nrReadyFence;
    ComPtr<ID3D12Resource> rbSrc;
    ComPtr<ID3D12Resource> rbDst;
    UINT64 nrReadyVal = 0;
    UINT64 tailValue = 0;
    UINT64 stage2PresVal = 0;
    bool hasPendingNr = false;
    bool retired = true;
    bool rbPending = false;
    std::unique_ptr<nrb::IntelInputAdapter> adapter;
};

struct NrBridgeModule
{
    HMODULE dll = nullptr;
    AttachFn attach = nullptr;
    ShutdownFn shutdown = nullptr;
};

struct SharedImportSlot
{
    ComPtr<ID3D12Resource> color;
    WindowCapture::Slot captureSlot;
    ComPtr<ID3D12CommandAllocator> captureAlloc;
    ComPtr<ID3D12GraphicsCommandList> captureList;
    ComPtr<ID3D12Resource> mv;
    ComPtr<ID3D12Resource> depth;
    ComPtr<ID3D12Resource> presMv;
    ComPtr<ID3D12Resource> presDepth;
    ComPtr<ID3D12CommandAllocator> cmdAlloc;
    ComPtr<ID3D12GraphicsCommandList> cmdList;
    ComPtr<ID3D12CommandAllocator> hudAlloc;
    ComPtr<ID3D12GraphicsCommandList> hudList;
    UINT64 lastPresVal = 0;
    bool zeroMv = false;
    bool flatDepth = false;
};

struct Presenter
{
    std::filesystem::path exeDir;
    uint32_t gamePid = 0;
    HWND gameHwnd = nullptr;
    HWND overlayHwnd = nullptr;
    bool overlayVisible = false;
    RECT lastWinRect {};
    bool haveLastRect = false;
    HMONITOR detachedMonitor = nullptr;
    RECT detachedUserRect {};
    uint32_t detachedClientW = 0, detachedClientH = 0;
    bool nativeWindow = false, movingWindow = false, changingWindowStyle = false, detachedMaximized = false;
    bool appliedExcludeFromCapture = false;
    bool nativeMouseEngaged = false;
    ULONGLONG panelFocusDeadline = 0;
    bool panelPreservesGameFocus = false;
    ovl::HotkeyManager hotkeys;
    int recordHotkey = -1;
    bool hotkeyFailureLogged = false, stopCaptureRequested = false;
    std::array<ovl::KeyBinding, ovl::kHotkeyCount> fallbackRegistrations {};
    std::array<bool, ovl::kHotkeyCount> fallbackDown {}, fallbackQueued {};
    PresenterCursor pointer;
    bool cursorFault = false, cursorMapWasEnabled = true;
    ScreenshotWriter screenshotWriter;
    ScreenshotWriter::Status screenshotStatus = ScreenshotWriter::Status::Idle;
    ULONGLONG screenshotToastUntil = 0;
    bool screenshotRequested = false;
    bool externalCapture = false;
    bool reNativeFeed = false;
    std::unique_ptr<WindowCapture> wgc;
    std::unique_ptr<optihost::CaptureSource> obs;
    optihost::CaptureSourceTracker captureTracker;
    optihost::CompletedCaptureCache captureCache;
    UINT64 cachedFrameValue = 0;
    bool captureIdle = false;
    bool captureReset = true;
    UINT64 captureSeq = 0;
    using Clock = std::chrono::steady_clock;
    Clock::time_point lastContent {}, lastRedraw {}, lastCaptureSubmit {}, lastPacedSubmit {};
    bool captureReconfigure = false;
    float refreshHz = 60.0f;
    ULONGLONG refreshNextTick = 0;

    ComPtr<IDXGIFactory4> factory4;
    ComPtr<IDXGIAdapter1> selectedAdapter;
    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12CommandQueue> presentQueue;
    ComPtr<ID3D12CommandQueue> nrQueue;
    bool allowTearing = false;
    bool swapChainAllowTearing = false;

    ComPtr<ID3D12Fence> sharedGameDoneFence;
    ComPtr<ID3D12Fence> sharedPresenterDoneFence;
    ComPtr<ID3D12Fence> presSyncFence;
    ComPtr<ID3D12Fence> nrTailFence;
    UINT64 presSyncVal = 0;
    UINT64 nrTailVal = 0;
    UINT64 sharedAck = 0;

    SharedImportSlot sharedSlots[ovl::kOverlaySlots] {};
    std::unique_ptr<optihost::FrameModule> amdFlow;
    bool amdFlowAttempted = false;
    uint64_t amdFrameSeq = 0;
    int lastGuideSource = -1;
    ComPtr<ID3D12DescriptorHeap> guideCpuHeap, guideGpuHeap;
    uint32_t openGen = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t outWidth = 0;
    uint32_t outHeight = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;

    // Stage 2: Decoupled Super Resolution (lazily allocated only when active)
    ComPtr<ID3D12RootSignature> s2ScaleRoot;
    ComPtr<ID3D12PipelineState> s2ScalePso;
    ComPtr<ID3D12RootSignature> s2AlignRoot;
    ComPtr<ID3D12PipelineState> s2AlignPso;
    Stage2Slot srSlots[ovl::kOverlaySlots] {};
    uint32_t srAllocInW = 0, srAllocInH = 0, srAllocOutW = 0, srAllocOutH = 0;
    uint32_t srAllocContentW = 0, srAllocContentH = 0;
    DXGI_FORMAT srAllocFmt = DXGI_FORMAT_UNKNOWN;
    std::unique_ptr<ovl::INativeUpscaler> activeUpscaler;
    ovl::UpscalerKind activeUpscalerKind = ovl::UpscalerKind::Off;
    bool upscalerInitAttempted = false;
    bool srActiveNow = false;
    std::string srStatusText = "关闭 (1:1 零额外开销)";

    ComPtr<ID3D12RootSignature> convRoot;
    ComPtr<ID3D12PipelineState> convCsPso;
    ComPtr<ID3D12RootSignature> blitRoot;
    ComPtr<ID3D12PipelineState> blitPso;
    ComPtr<ID3D12RootSignature> stabRoot;
    ComPtr<ID3D12PipelineState> stabPso;
    ComPtr<ID3D12RootSignature> hudRoot;
    ComPtr<ID3D12PipelineState> hudPso;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    DXGI_FORMAT blitTargetFmt = DXGI_FORMAT_UNKNOWN;

    nrb::IntelInputShaders inputShaders;
    ComPtr<ID3D12Resource> normCommit;
    ComPtr<ID3D12Resource> stabHistory[2];
    uint32_t stabIdx = 0;
    bool stabHistoryValid = false;
    uint64_t nrSubmitSeq = 0;
    NrSlot nrSlots[ovl::kOverlaySlots] {};
    size_t nrCursor = 0;
    bool directUavWork = false;
    DXGI_FORMAT nrWorkFormat = DXGI_FORMAT_UNKNOWN;
    NrBridgeModule fullMod {}, smallMod {};
    NrBridgeModule* activeMod = nullptr;
    NRB_Processor processor {};
    int attachedModel = -1;
    ULONGLONG nrRetryTick = 0;
    std::string manifestDir;
    std::string statusPathText;
    std::filesystem::path tempStatusPath;
    std::filesystem::path mirrorStatusPath;
    std::mutex statusMirrorMu;
    std::condition_variable statusMirrorCv;
    bool statusMirrorStop = false;
    std::thread statusMirrorThread;
    bool xeLlConfigured = false;
    bool appliedXeLl = false;
    uint32_t appliedXeLlInterval = 0;
    NRB_Controls lastControls {};
    uint64_t controlEpoch = 0;
    uint32_t inputToken = 0;
    nrb::InputHistoryIdentity lastInput {};
    bool inputPrimed = false;
    ULONGLONG submittedAt = 0;
    ULONGLONG resetAt = 0;

    XeFgApi xefg;
    XeLlApi xell;
    xefg_swapchain_handle_t fgCtx = nullptr;
    xell_context_handle_t llCtx = nullptr;
    ComPtr<IDXGISwapChain3> swapChain;
    uint32_t maxFgInterp = 1;
    uint32_t appliedFgInterp = 1;
    bool fgInvertedDepth = true;
    bool fgEnabledState = false;
    uint32_t fgFrameCounter = 0;
    uint32_t fgEnableErrCount = 0;
    int32_t lastFgResult = 0;
    int32_t lastNrRc = 0;
    std::optional<int> loggedNrProcessError;
    unsigned loggedNrPreflightErrors = 0;
    bool nrActiveNow = false;
    bool fgActiveNow = false;
    bool hasPresented = false;

    long long totalPresented = 0;
    long long totalNr = 0;
    long long totalFg = 0;
    float lastNrMeanDiff = 0.0f;
    float lastNrMaxDiff = 0.0f;
    uint32_t diffLogCount = 0;
    std::chrono::steady_clock::time_point fpsWindowStart {};
    bool haveFpsWindow = false;
    uint32_t fpsWinBaseFrames = 0;
    uint64_t fpsWinOutFrames = 0;
    float curBaseFps = 0.0f;
    float curOutFps = 0.0f;
    float curBaseMs = 0.0f;
    float curOutMs = 0.0f;
    float pipeMs = 0.0f;
    unsigned pipeWarmup = 0;
    Clock::time_point reDiagnosticStart {};
    uint32_t reResetCount = 0;
    uint32_t gameplayFgMult = 1;
    uint32_t lastPresMult = 1;
    char statusText[256] {};

    ComPtr<ID3D12DescriptorHeap> imguiSrvHeap;
    DescriptorHeapAllocator imguiAlloc {};
    bool imguiCtxReady = false;
    bool imguiDx12Ready = false;
    DXGI_FORMAT imguiRtvFmt = DXGI_FORMAT_UNKNOWN;
    bool panelOpen = false;
    bool firstPanelDraw = false;
    bool panelSeeded = false;
    bool reloadPending = false;
    bool panelDirty = false;
    ovl::PanelConfig panelCfg {};
    ULONGLONG savedToastUntil = 0;

    static void ImGuiSrvAlloc(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                              D3D12_GPU_DESCRIPTOR_HANDLE* outGpu)
    {
        auto* self = static_cast<Presenter*>(info->UserData);
        self->imguiAlloc.Alloc(outCpu, outGpu);
    }

    static void ImGuiSrvFree(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                             D3D12_GPU_DESCRIPTOR_HANDLE gpu)
    {
        auto* self = static_cast<Presenter*>(info->UserData);
        self->imguiAlloc.Free(cpu, gpu);
    }

    void StartStatusMirror()
    {
        if (statusMirrorThread.joinable() || tempStatusPath.empty() || mirrorStatusPath.empty() ||
            tempStatusPath == mirrorStatusPath)
            return;
        statusMirrorStop = false;
        statusMirrorThread = std::thread([this] {
            auto mirrorOnce = [this] {
                std::ifstream in(tempStatusPath, std::ios::binary);
                if (!in)
                    return;
                const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                if (text.empty())
                    return;
                std::error_code ec;
                std::filesystem::create_directories(mirrorStatusPath.parent_path(), ec);
                std::ofstream out(mirrorStatusPath, std::ios::binary | std::ios::trunc);
                if (out)
                    out.write(text.data(), static_cast<std::streamsize>(text.size()));
            };
            for (;;)
            {
                std::unique_lock<std::mutex> lk(statusMirrorMu);
                if (statusMirrorCv.wait_for(lk, std::chrono::seconds(5), [this] { return statusMirrorStop; }))
                    break;
                lk.unlock();
                mirrorOnce();
            }
            mirrorOnce();
        });
    }

    void StopStatusMirror()
    {
        {
            std::lock_guard<std::mutex> lk(statusMirrorMu);
            statusMirrorStop = true;
        }
        statusMirrorCv.notify_all();
        if (statusMirrorThread.joinable())
            statusMirrorThread.join();
    }

    void InitImGuiContext()
    {
        if (imguiCtxReady || !overlayHwnd)
            return;
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        // Load Chinese-capable system font via GetWindowsDirectoryW so Chinese Insert labels match OptiScaler cleanly.
        wchar_t winDir[MAX_PATH] {};
        const UINT wLen = GetWindowsDirectoryW(winDir, MAX_PATH);
        bool fontLoaded = false;
        if (wLen > 0 && wLen < MAX_PATH)
        {
            const std::filesystem::path fontsDir = std::filesystem::path(winDir) / L"Fonts";
            const wchar_t* cjkCandidates[] = { L"msyh.ttc", L"msyh.ttf", L"simhei.ttf" };
            for (const wchar_t* fname : cjkCandidates)
            {
                const auto fp = fontsDir / fname;
                std::error_code ec;
                if (std::filesystem::exists(fp, ec))
                {
                    const std::string utf8Path = fp.string();
                    if (io.Fonts->AddFontFromFileTTF(utf8Path.c_str(), 17.0f) != nullptr)
                    {
                        fontLoaded = true;
                        break;
                    }
                }
            }
            if (!fontLoaded)
            {
                const auto segoe = fontsDir / L"segoeui.ttf";
                std::error_code ec;
                if (std::filesystem::exists(segoe, ec))
                    io.Fonts->AddFontFromFileTTF(segoe.string().c_str(), 16.5f);
            }
        }
        ovl::ApplyOptiStyle();
        ImGui_ImplWin32_Init(overlayHwnd);
        imguiCtxReady = true;
    }

    bool EnsureImGuiDx12(DXGI_FORMAT fmt)
    {
        if (!imguiCtxReady || !dev || !presentQueue)
            return false;
        if (imguiDx12Ready && imguiRtvFmt == fmt)
            return true;
        if (imguiDx12Ready)
        {
            if (presSyncFence)
            {
                presentQueue->Signal(presSyncFence.Get(), ++presSyncVal);
                WaitFenceCpu(presSyncFence.Get(), presSyncVal);
            }
            ImGui_ImplDX12_Shutdown(false, true);
            imguiDx12Ready = false;
            imguiRtvFmt = DXGI_FORMAT_UNKNOWN;
        }
        if (!imguiSrvHeap)
        {
            D3D12_DESCRIPTOR_HEAP_DESC hd {};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.NumDescriptors = 64;
            hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&imguiSrvHeap))))
                return false;
            imguiAlloc.Create(dev.Get(), imguiSrvHeap.Get());
        }
        ImGui_ImplDX12_InitInfo info {};
        info.Device = dev.Get();
        info.CommandQueue = presentQueue.Get();
        info.NumFramesInFlight = 3;
        info.RTVFormat = fmt;
        info.DSVFormat = DXGI_FORMAT_UNKNOWN;
        info.SrvDescriptorHeap = imguiSrvHeap.Get();
        info.UserData = this;
        info.SrvDescriptorAllocFn = &Presenter::ImGuiSrvAlloc;
        info.SrvDescriptorFreeFn = &Presenter::ImGuiSrvFree;
        if (!ImGui_ImplDX12_Init(&info))
            return false;
        imguiRtvFmt = fmt;
        imguiDx12Ready = true;
        return true;
    }

    void ShutdownImGui()
    {
        if (presentQueue && presSyncFence)
        {
            presentQueue->Signal(presSyncFence.Get(), ++presSyncVal);
            WaitFenceCpu(presSyncFence.Get(), presSyncVal);
        }
        if (imguiDx12Ready)
        {
            ImGui_ImplDX12_Shutdown(true, true);
            imguiDx12Ready = false;
            imguiRtvFmt = DXGI_FORMAT_UNKNOWN;
        }
        imguiAlloc.Destroy();
        imguiSrvHeap.Reset();
        if (imguiCtxReady)
        {
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            imguiCtxReady = false;
        }
    }

    void FocusWindow(HWND hwnd, bool activateOverlay = false)
    {
        if (!hwnd || !IsWindow(hwnd))
            return;
        if (activateOverlay)
        {
            const DWORD front = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
            const DWORD current = GetCurrentThreadId();
            const bool attached = front && front != current && AttachThreadInput(current, front, TRUE);
            BringWindowToTop(hwnd);
            if (!SetForegroundWindow(hwnd) && !(GetAsyncKeyState(VK_MENU) & 0x8000))
            {
                INPUT alt[2] {};
                alt[0].type = alt[1].type = INPUT_KEYBOARD;
                alt[0].ki.wVk = alt[1].ki.wVk = VK_MENU;
                alt[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(ARRAYSIZE(alt), alt, sizeof(INPUT));
                BringWindowToTop(hwnd);
                SetForegroundWindow(hwnd);
            }
            if (GetForegroundWindow() == hwnd)
            {
                SetActiveWindow(hwnd);
                SetFocus(hwnd);
            }
            if (attached)
                AttachThreadInput(current, front, FALSE);
            return;
        }
        if (!SetForegroundWindow(hwnd))
        {
            const DWORD front = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
            const DWORD current = GetCurrentThreadId();
            if (front && front != current && AttachThreadInput(current, front, TRUE))
            {
                SetForegroundWindow(hwnd);
                if (hwnd == overlayHwnd && GetForegroundWindow() == hwnd)
                    SetFocus(hwnd);
                AttachThreadInput(current, front, FALSE);
            }
        }
        if (hwnd == overlayHwnd && GetForegroundWindow() == hwnd)
            SetFocus(hwnd);
    }

    void SetPanelOpen(bool open, bool fromManager = false)
    {
        if (!overlayHwnd || (panelOpen == open && !fromManager))
            return;
        if (open && !hasPresented)
            return;
        if (open)
        {
            pointer.Stop();
            panelPreservesGameFocus = !externalCapture && !fromManager && GameHasFocus(GetForegroundWindow());
            const ULONGLONG now = GetTickCount64();
            panelFocusDeadline = now + (fromManager ? 5000 : 300);
            firstPanelDraw = true;
        }
        else
        {
            recordHotkey = -1;
            panelPreservesGameFocus = false;
        }
        panelOpen = open;
        const bool restoreFocus = GetForegroundWindow() == overlayHwnd;
        if (!nativeWindow)
        {
            LONG_PTR ex = GetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE);
            if (open)
            {
                ex &= ~WS_EX_TRANSPARENT;
                if (!panelPreservesGameFocus)
                    ex &= ~WS_EX_NOACTIVATE;
            }
            else
                ex |= WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
            SetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE, ex);
            SetWindowPos(overlayHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
            overlayVisible = true;
        }
        if (open)
        {
            if (!panelPreservesGameFocus)
                FocusWindow(overlayHwnd, !nativeWindow);
            const bool focused = GetForegroundWindow() == overlayHwnd;
            if (focused)
                panelFocusDeadline = GetTickCount64() + 300;
            LogLine("INFO", "SetPanelOpen(true) source=%s fgMatch=%d preserveGameFocus=%d",
                    fromManager ? "manager" : "hotkey", int(focused), int(panelPreservesGameFocus));
        }
        else
        {
            panelCfg.SaveIni(exeDir / L"intel_nr_overlay.ini");
            if (restoreFocus && gameHwnd && IsWindow(gameHwnd))
            {
                HWND root = GetAncestor(gameHwnd, GA_ROOT);
                FocusWindow(root ? root : gameHwnd);
            }
        }
        panelDirty = true;
        UpdateHotkeyFocus();
        LogLine("INFO", "Unified panel %s", open ? "OPENED" : "CLOSED");
    }

    void SeedPanelConfig(const ovl::IntelNrOverlayIpc& rawSnap)
    {
        if (panelSeeded)
            return;
        panelCfg.ResetDefaultsFrom(&rawSnap);
        reNativeFeed = (rawSnap.flags & ovl::OVL_FLAG_RE_NATIVE) != 0;
        panelCfg.hotkeys = ovl::DefaultHotkeys(externalCapture || reNativeFeed);
        panelCfg.detachedWindow = externalCapture || reNativeFeed;
        if (reNativeFeed)
        {
            const char* source = (rawSnap.flags & ovl::OVL_FLAG_RE_VIA_RESHADE) ? "REFramework via ReShade" : "REFramework";
            LogLine("INFO", "%s native D3D12 feed: %ux%u, jitter=(%.4f, %.4f), MV scale=(%.3f, %.3f)",
                    source, rawSnap.width, rawSnap.height, rawSnap.jitterX, rawSnap.jitterY, rawSnap.mvScaleX, rawSnap.mvScaleY);
        }
        const bool loadedIni = panelCfg.LoadIni(exeDir / L"intel_nr_overlay.ini");
        panelSeeded = true;
        SyncDisplayAffinity(true);
        hotkeys.SetBindings(panelCfg.hotkeys, externalCapture);
        if (reNativeFeed)
            SyncWindowStyle();
        LogLine("INFO", "Panel config seeded (%s)", loadedIni ? "intel_nr_overlay.ini" : "runtime defaults");
        LogLine("INFO", "Panel shortcut=%s block=%d",
                ovl::HotkeyText(panelCfg.Hotkey(ovl::HotkeyAction::TogglePanel)).c_str(), int(panelCfg.hotkeyBlockGame));
        if (reloadPending && loadedIni)
            LogLine("INFO", "Reloaded intel_nr_overlay.ini from Manager");
        reloadPending = false;
    }

    void SetStatus(const char* msg)
    {
        std::snprintf(statusText, sizeof(statusText), "%s", msg ? msg : "");
    }

    bool CompileBlitPipelines(DXGI_FORMAT rtvFmt, bool needConv)
    {
        auto compileFn = GetSystemD3DCompile();
        if (!compileFn)
            return false;

        if (needConv && (!convRoot || !convCsPso))
        {
            ComPtr<ID3DBlob> csBlob, errBlob, rsBlob;
            if (FAILED(compileFn(kFormatConvertHlsl, std::strlen(kFormatConvertHlsl), "FormatConvert.hlsl", nullptr,
                                 nullptr, "cs_copy", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &csBlob, &errBlob)))
                return false;
            D3D12_DESCRIPTOR_RANGE cRanges[2] {};
            cRanges[0] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
            cRanges[1] = { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0 };
            D3D12_ROOT_PARAMETER cRp[3] {};
            cRp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            cRp[0].DescriptorTable = { 1, &cRanges[0] };
            cRp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            cRp[1].DescriptorTable = { 1, &cRanges[1] };
            cRp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            cRp[2].Constants = { 0, 0, 4 };
            D3D12_ROOT_SIGNATURE_DESC crsd {};
            crsd.NumParameters = 3;
            crsd.pParameters = cRp;
            if (FAILED(D3D12SerializeRootSignature(&crsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob)) ||
                FAILED(dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                                IID_PPV_ARGS(&convRoot))))
                return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC cpd {};
            cpd.pRootSignature = convRoot.Get();
            cpd.CS = { csBlob->GetBufferPointer(), csBlob->GetBufferSize() };
            if (FAILED(dev->CreateComputePipelineState(&cpd, IID_PPV_ARGS(&convCsPso))))
                return false;
        }

        if (!stabRoot || !stabPso)
        {
            ComPtr<ID3DBlob> csBlob, errBlob, rsBlob;
            if (FAILED(compileFn(kStabilizerHlsl, std::strlen(kStabilizerHlsl), "Stabilizer.hlsl", nullptr, nullptr,
                                 "cs_stabilize", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &csBlob, &errBlob)))
            {
                LogLine("ERR", "Stabilizer.hlsl compile failed: %s",
                        errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "unknown");
                return false;
            }
            D3D12_DESCRIPTOR_RANGE sRanges[2] {};
            sRanges[0] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 5, 0, 0, 0 };
            sRanges[1] = { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 0 };
            D3D12_ROOT_PARAMETER sRp[3] {};
            sRp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            sRp[0].DescriptorTable = { 1, &sRanges[0] };
            sRp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            sRp[1].DescriptorTable = { 1, &sRanges[1] };
            sRp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            sRp[2].Constants = { 0, 0, 8 };
            D3D12_ROOT_SIGNATURE_DESC srsd {};
            srsd.NumParameters = 3;
            srsd.pParameters = sRp;
            if (FAILED(D3D12SerializeRootSignature(&srsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob)) ||
                FAILED(dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                                IID_PPV_ARGS(&stabRoot))))
                return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC spd {};
            spd.pRootSignature = stabRoot.Get();
            spd.CS = { csBlob->GetBufferPointer(), csBlob->GetBufferSize() };
            if (FAILED(dev->CreateComputePipelineState(&spd, IID_PPV_ARGS(&stabPso))))
                return false;
        }

        if (!hudRoot || !hudPso || blitTargetFmt != rtvFmt)
        {
            hudPso.Reset();
            ComPtr<ID3DBlob> vsBlob, psBlob, errBlob, rsBlob;
            if (FAILED(compileFn(kHudHlsl, std::strlen(kHudHlsl), "Hud.hlsl", nullptr, nullptr, "vs_hud", "vs_5_0",
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, &errBlob)) ||
                FAILED(compileFn(kHudHlsl, std::strlen(kHudHlsl), "Hud.hlsl", nullptr, nullptr, "ps_hud", "ps_5_0",
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, &errBlob)))
            {
                LogLine("ERR", "Hud.hlsl compile failed: %s",
                        errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "unknown");
                return false;
            }
            if (!hudRoot)
            {
                D3D12_ROOT_PARAMETER hRp {};
                hRp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
                hRp.Constants = { 0, 0, 28 };
                hRp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                D3D12_ROOT_SIGNATURE_DESC hrsd {};
                hrsd.NumParameters = 1;
                hrsd.pParameters = &hRp;
                if (FAILED(D3D12SerializeRootSignature(&hrsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob)) ||
                    FAILED(dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                                    IID_PPV_ARGS(&hudRoot))))
                    return false;
            }
            D3D12_GRAPHICS_PIPELINE_STATE_DESC hpso {};
            hpso.pRootSignature = hudRoot.Get();
            hpso.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
            hpso.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
            hpso.BlendState.RenderTarget[0].BlendEnable = TRUE;
            hpso.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
            hpso.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
            hpso.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
            hpso.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ZERO;
            hpso.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ONE;
            hpso.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
            hpso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            hpso.SampleMask = UINT_MAX;
            hpso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            hpso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            hpso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            hpso.NumRenderTargets = 1;
            hpso.RTVFormats[0] = rtvFmt;
            hpso.SampleDesc.Count = 1;
            if (FAILED(dev->CreateGraphicsPipelineState(&hpso, IID_PPV_ARGS(&hudPso))))
                return false;
        }

        if (!blitRoot || !blitPso || blitTargetFmt != rtvFmt)
        {
            blitPso.Reset();
            ComPtr<ID3DBlob> vsBlob, psBlob, errBlob, rsBlob;
            if (FAILED(compileFn(kFormatConvertHlsl, std::strlen(kFormatConvertHlsl), "FormatConvert.hlsl", nullptr,
                                 nullptr, "vs_full", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vsBlob, &errBlob)) ||
                FAILED(compileFn(kFormatConvertHlsl, std::strlen(kFormatConvertHlsl), "FormatConvert.hlsl", nullptr,
                                 nullptr, "ps_copy", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &psBlob, &errBlob)))
                return false;
            if (!blitRoot)
            {
                D3D12_DESCRIPTOR_RANGE bRange { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
                D3D12_ROOT_PARAMETER bRp {};
                bRp.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                bRp.DescriptorTable = { 1, &bRange };
                bRp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
                D3D12_ROOT_SIGNATURE_DESC brsd {};
                brsd.NumParameters = 1;
                brsd.pParameters = &bRp;
                if (FAILED(D3D12SerializeRootSignature(&brsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob)) ||
                    FAILED(dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                                    IID_PPV_ARGS(&blitRoot))))
                    return false;
            }
            D3D12_GRAPHICS_PIPELINE_STATE_DESC gpso {};
            gpso.pRootSignature = blitRoot.Get();
            gpso.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
            gpso.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
            gpso.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
            gpso.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
            gpso.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
            gpso.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
            gpso.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
            gpso.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
            gpso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            gpso.SampleMask = UINT_MAX;
            gpso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            gpso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            gpso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            gpso.NumRenderTargets = 1;
            gpso.RTVFormats[0] = rtvFmt;
            gpso.SampleDesc.Count = 1;
            if (FAILED(dev->CreateGraphicsPipelineState(&gpso, IID_PPV_ARGS(&blitPso))))
                return false;
            blitTargetFmt = rtvFmt;
        }

        if (!rtvHeap)
        {
            D3D12_DESCRIPTOR_HEAP_DESC rhd {};
            rhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            rhd.NumDescriptors = 2;
            if (FAILED(dev->CreateDescriptorHeap(&rhd, IID_PPV_ARGS(&rtvHeap))))
                return false;
        }
        return true;
    }

    void RetireNrCompleted()
    {
        if (!nrTailFence)
            return;
        const UINT64 done = nrTailFence->GetCompletedValue();
        for (auto& s : nrSlots)
        {
            if (s.hasPendingNr && s.tailValue <= done)
            {
                if (processor.retire && s.nrReadyFence)
                    processor.retire(processor.context, s.nrReadyFence.Get(), s.nrReadyVal);
                s.nrReadyTex.Reset();
                s.nrReadyFence.Reset();
                s.nrReadyVal = 0;
                s.hasPendingNr = false;
                s.retired = true;
            }
        }
    }

    void ReleaseNrResources()
    {
        if (nrTailFence && nrTailVal > 0)
            WaitFenceCpu(nrTailFence.Get(), nrTailVal);
        RetireNrCompleted();
        for (auto& s : nrSlots)
            s = {};
        stabHistory[0].Reset();
        stabHistory[1].Reset();
        stabIdx = 0;
        stabHistoryValid = false;
        if (activeMod && activeMod->shutdown)
            activeMod->shutdown();
        processor = {};
        attachedModel = -1;
        loggedNrProcessError.reset();
        loggedNrPreflightErrors = 0;
        normCommit.Reset();
    }

    void ReleaseStage2Resources()
    {
        if (presentQueue && presSyncFence)
        {
            presentQueue->Signal(presSyncFence.Get(), ++presSyncVal);
            WaitFenceCpu(presSyncFence.Get(), presSyncVal);
        }
        for (auto& s : srSlots)
            s = {};
        srAllocInW = srAllocInH = srAllocOutW = srAllocOutH = 0;
        srAllocFmt = DXGI_FORMAT_UNKNOWN;
    }

    void ShutdownUpscaler()
    {
        if (presentQueue && presSyncFence)
        {
            presentQueue->Signal(presSyncFence.Get(), ++presSyncVal);
            WaitFenceCpu(presSyncFence.Get(), presSyncVal);
        }
        if (activeUpscaler)
        {
            activeUpscaler->Shutdown();
            activeUpscaler.reset();
        }
        activeUpscalerKind = ovl::UpscalerKind::Off;
        upscalerInitAttempted = false;
        srActiveNow = false;
        srStatusText = "关闭 (1:1 零额外开销)";
    }

    static RECT ClientScreenRect(HWND hwnd)
    {
        RECT client {};
        POINT origin {};
        if (!hwnd || !GetClientRect(hwnd, &client) || !ClientToScreen(hwnd, &origin))
            return {};
        OffsetRect(&client, origin.x, origin.y);
        return client;
    }

    RECT SourceClientRect() const { return ClientScreenRect(gameHwnd); }

    bool GameHasFocus(HWND hwnd) const
    {
        if (!hwnd || !gameHwnd)
            return false;
        const HWND gameOwner = GetAncestor(gameHwnd, GA_ROOTOWNER);
        if (hwnd == gameHwnd || hwnd == GetAncestor(gameHwnd, GA_ROOT) ||
            (gameOwner && GetAncestor(hwnd, GA_ROOTOWNER) == gameOwner))
            return true;
        DWORD pid = 0;
        return gamePid && GetWindowThreadProcessId(hwnd, &pid) && pid == gamePid;
    }

    void RefreshHotkeyTitle()
    {
        if (!nativeWindow)
            return;
        using ovl::HotkeyAction;
        const auto title = L"Intel NR 独立增强窗口  [" + ovl::FormatHotkey(panelCfg.Hotkey(HotkeyAction::TogglePanel)) +
            L" 设置 | " + ovl::FormatHotkey(panelCfg.Hotkey(HotkeyAction::Screenshot)) +
            L" 截图 | " + ovl::FormatHotkey(panelCfg.Hotkey(HotkeyAction::ToggleFullscreen)) + L" 全屏]";
        SetWindowTextW(overlayHwnd, title.c_str());
    }

    RECT DetachedOuterRect(LONG clientW, LONG clientH) const
    {
        RECT rect {0, 0, clientW, clientH};
        AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, WS_EX_APPWINDOW,
                                  std::max(96u, GetDpiForWindow(overlayHwnd)));
        return rect;
    }

    void RememberDetachedWindow()
    {
        if (!nativeWindow || changingWindowStyle || movingWindow || IsIconic(overlayHwnd))
            return;
        detachedMaximized = IsZoomed(overlayHwnd) != FALSE;
        if (!detachedMaximized)
            GetWindowRect(overlayHwnd, &detachedUserRect);
        RECT client {};
        if (!GetClientRect(overlayHwnd, &client) || IsRectEmpty(&client))
            return;
        const auto w = uint32_t(client.right);
        const auto h = uint32_t(client.bottom);
        if (w != detachedClientW || h != detachedClientH)
        {
            detachedClientW = w;
            detachedClientH = h;
            captureReconfigure = externalCapture && hasPresented;
            panelDirty = true;
        }
    }

    void SyncDisplayAffinity(bool force = false)
    {
        const bool wantExclude = panelCfg.excludeFromCapture;
        if (!force && wantExclude == appliedExcludeFromCapture)
            return;
        if (overlayHwnd)
        {
            SetWindowDisplayAffinity(overlayHwnd, wantExclude ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
            appliedExcludeFromCapture = wantExclude;
            LogLine("INFO", "Window display affinity=%s", wantExclude ? "WDA_EXCLUDEFROMCAPTURE" : "WDA_NONE");
        }
    }

    void SyncWindowStyle()
    {
        SyncDisplayAffinity(false);
        const bool wantNative = panelCfg.detachedWindow && !panelCfg.scaleToMonitor;
        if (wantNative == nativeWindow)
            return;
        const bool restoreGameFocus = !wantNative && !panelOpen && GetForegroundWindow() == overlayHwnd;
        pointer.Stop();
        nativeMouseEngaged = false;
        if (nativeWindow)
        {
            RememberDetachedWindow();
            detachedMonitor = MonitorFromWindow(overlayHwnd, MONITOR_DEFAULTTONEAREST);
        }
        changingWindowStyle = true;
        nativeWindow = wantNative;
        const auto visible = IsWindowVisible(overlayHwnd) ? WS_VISIBLE : 0L;
        if (nativeWindow)
        {
            SetWindowLongPtrW(overlayHwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | visible);
            SetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE, WS_EX_APPWINDOW);
            if (reNativeFeed)
            {
                constexpr UINT settingsCommand = 0x1AF0;
                HMENU systemMenu = GetSystemMenu(overlayHwnd, FALSE);
                if (systemMenu && GetMenuState(systemMenu, settingsCommand, MF_BYCOMMAND) == UINT(-1))
                    InsertMenuW(systemMenu, 0, MF_BYPOSITION | MF_STRING, settingsCommand, L"Intel NR 设置");
            }
            RefreshHotkeyTitle();
            if (IsRectEmpty(&detachedUserRect))
            {
                const HMONITOR monitor = MonitorFromWindow(gameHwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO info {sizeof(info)};
                if (GetMonitorInfoW(monitor, &info))
                {
                    const RECT outer = DetachedOuterRect(1280, 720);
                    const RECT work = info.rcWork;
                    const LONG w = std::min(outer.right - outer.left, work.right - work.left);
                    const LONG h = std::min(outer.bottom - outer.top, work.bottom - work.top);
                    const LONG x = work.left + (work.right - work.left - w) / 2;
                    const LONG y = work.top + (work.bottom - work.top - h) / 2;
                    detachedUserRect = {x, y, x + w, y + h};
                }
            }
            const auto r = detachedUserRect;
            SetWindowPos(overlayHwnd, HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOACTIVATE | SWP_FRAMECHANGED);
            if (visible && detachedMaximized)
                ShowWindow(overlayHwnd, SW_MAXIMIZE);
        }
        else
        {
            SetWindowLongPtrW(overlayHwnd, GWL_STYLE, WS_POPUP | visible);
            const LONG ex = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
                            ((!panelOpen || panelPreservesGameFocus) ? WS_EX_NOACTIVATE : 0) |
                            (panelOpen ? 0 : WS_EX_TRANSPARENT);
            SetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE, ex);
            SetWindowTextW(overlayHwnd, L"Intel NR + XeFG Overlay");
            SetLayeredWindowAttributes(overlayHwnd, 0, 255, LWA_ALPHA);
            SetWindowPos(overlayHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
        SyncDisplayAffinity(true);
        changingWindowStyle = false;
        haveLastRect = false;
        RememberDetachedWindow();
        if (restoreGameFocus && gameHwnd)
        {
            const HWND root = GetAncestor(gameHwnd, GA_ROOT);
            FocusWindow(root ? root : gameHwnd);
        }
        LogLine("INFO", "Window mode=%s client=%ux%u", nativeWindow ? "detached-native" : "overlay",
                detachedClientW, detachedClientH);
    }

    HMONITOR PresentationMonitor()
    {
        HMONITOR current = MonitorFromWindow(gameHwnd ? gameHwnd : overlayHwnd, MONITOR_DEFAULTTONEAREST);
        if (nativeWindow)
            return MonitorFromWindow(overlayHwnd, MONITOR_DEFAULTTONEAREST);
        if (!panelCfg.detachedWindow)
        {
            detachedMonitor = nullptr;
            return current;
        }
        MONITORINFO info {sizeof(info)};
        if (!detachedMonitor || !GetMonitorInfoW(detachedMonitor, &info))
            detachedMonitor = current;
        return detachedMonitor;
    }

    RECT PresentationRect()
    {
        if (nativeWindow)
            return ClientScreenRect(overlayHwnd);
        if (!panelCfg.detachedWindow && !panelCfg.scaleToMonitor)
            return SourceClientRect();
        MONITORINFO mi {};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(PresentationMonitor(), &mi))
            return SourceClientRect();
        if (panelCfg.scaleToMonitor)
            return mi.rcMonitor;
        return mi.rcWork;
    }

    void ComputeTargetOutputSize(uint32_t inW, uint32_t inH, uint32_t& ow, uint32_t& oh)
    {
        ow = inW;
        oh = inH;
        if (nativeWindow && detachedClientW && detachedClientH)
        {
            ow = detachedClientW;
            oh = detachedClientH;
            return;
        }
        if (panelCfg.detachedWindow || panelCfg.scaleToMonitor)
        {
            const RECT target = PresentationRect();
            const LONG w = target.right - target.left;
            const LONG h = target.bottom - target.top;
            if (w > 0 && h > 0 && w <= 8192 && h <= 8192)
            {
                ow = static_cast<uint32_t>(w);
                oh = static_cast<uint32_t>(h);
            }
        }
    }

    RECT ContentRect() const
    {
        const LONG surfaceW = LONG(outWidth);
        const LONG surfaceH = LONG(outHeight);
        if (!panelCfg.keepAspect || !width || !height || !outWidth || !outHeight)
            return {0, 0, surfaceW, surfaceH};
        const double scale = std::min(double(outWidth) / width, double(outHeight) / height);
        const LONG fitW = std::clamp(LONG(std::lround(width * scale)), 1L, surfaceW);
        const LONG fitH = std::clamp(LONG(std::lround(height * scale)), 1L, surfaceH);
        const LONG left = (surfaceW - fitW) / 2, top = (surfaceH - fitH) / 2;
        return {left, top, left + fitW, top + fitH};
    }

    void UpdateDisplayRefresh()
    {
        const auto now = GetTickCount64();
        if (now < refreshNextTick)
            return;
        refreshNextTick = now + 1000;
        MONITORINFOEXW monitor {};
        monitor.cbSize = sizeof(monitor);
        DEVMODEW mode {};
        mode.dmSize = sizeof(mode);
        if (GetMonitorInfoW(PresentationMonitor(), &monitor) &&
            EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
            refreshHz = float(mode.dmDisplayFrequency);
    }

    float BaseFpsLimit() const
    {
        static constexpr float rates[] = {0, 0, 30, 36, 40, 45, 48, 50, 54, 60, 72, 80, 90, 120};
        if (panelCfg.baseFpsLimit != 1)
            return rates[panelCfg.baseFpsLimit];
        const auto mult = panelCfg.enableFg && !panelOpen && fgCtx
            ? std::clamp(uint32_t(panelCfg.fgMultiplier), 2u, maxFgInterp + 1) : 1u;
        return refreshHz / float(mult);
    }

    std::chrono::nanoseconds SoftwarePacingRemaining(bool xeLlPaces, float fps) const
    {
        if (xeLlPaces || fps <= 0 || lastPacedSubmit == Clock::time_point{})
            return {};
        const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / fps));
        return std::chrono::duration_cast<std::chrono::nanoseconds>(lastPacedSubmit + period - Clock::now());
    }

    int SuggestedGameFps(uint32_t fgMult) const
    {
        static constexpr int tiers[] = {24, 30, 36, 40, 45, 48, 50, 54, 60, 72, 75, 80, 90, 100, 120, 144};
        const float refreshCap = refreshHz / float(fgMult);
        const float budgetCap = pipeMs > 0.5f ? 1000.0f / (pipeMs * 1.30f) : refreshCap;
        const float conservative = std::min(refreshCap, budgetCap) * 0.92f;
        int suggested = 0;
        for (const auto tier : tiers)
        {
            if (float(tier) > conservative)
                break;
            suggested = tier;
        }
        return suggested;
    }

    bool WantXeLlActive(bool wantFg, float baseFps) const
    {
        return panelCfg.enableXeLl && (!externalCapture || !captureIdle) &&
               ((xell.SleepFrame && baseFps > 0.0f) || (xell.AddMarkerData && ((wantFg && fgCtx) || externalCapture)));
    }

    bool ApplyXeLl(bool enabled, float baseFps)
    {
        if (!llCtx || !xell.SetSleepMode)
            return false;
        const uint32_t interval = enabled && xell.SleepFrame && baseFps > 0
            ? uint32_t(std::ceil(1000000.0 / double(baseFps))) : 0u;
        if (!xeLlConfigured || appliedXeLl != enabled || appliedXeLlInterval != interval)
        {
            xell_sleep_params_t params {};
            params.bLowLatencyMode = enabled;
            params.minimumIntervalUs = interval;
            if (xell.SetSleepMode(llCtx, &params) != XELL_RESULT_SUCCESS)
                return appliedXeLlInterval != 0;
            xeLlConfigured = true;
            appliedXeLl = enabled;
            appliedXeLlInterval = interval;
            LogLine("INFO", "XeLL sleep mode lowLatency=%d intervalUs=%u", enabled, interval);
        }
        return interval != 0;
    }

    bool StopFrameGeneration()
    {
        if (!fgEnabledState)
            return true;
        if (!CheckHr("XeFG/drain previous presentation", WaitFenceCpu(presSyncFence.Get(), presSyncVal)))
            return false;
        const auto result = xefg.SetEnabled(fgCtx, 0);
        if (result != XEFG_SWAPCHAIN_RESULT_SUCCESS)
        {
            lastFgResult = static_cast<int32_t>(result);
            LogLine("ERR", "XeFG SetEnabled(0) failed res=%d", lastFgResult);
            return false;
        }
        fgEnabledState = false;
        fgActiveNow = false;
        LogLine("INFO", "XeFG SetEnabled(0) succeeded after presentation fence");
        return true;
    }

    void DestroySwapChain()
    {
        if (presentQueue && presSyncFence)
        {
            presentQueue->Signal(presSyncFence.Get(), ++presSyncVal);
            WaitFenceCpu(presSyncFence.Get(), presSyncVal);
        }
        captureCache.Invalidate();
        cachedFrameValue = 0;
        if (imguiDx12Ready)
        {
            ImGui_ImplDX12_Shutdown(false, true);
            imguiDx12Ready = false;
            imguiRtvFmt = DXGI_FORMAT_UNKNOWN;
        }
        if (fgCtx && xefg.SetEnabled)
            xefg.SetEnabled(fgCtx, 0);
        swapChain.Reset();
        swapChainAllowTearing = false;
        if (fgCtx && xefg.Destroy)
        {
            xefg.Destroy(fgCtx);
            fgCtx = nullptr;
        }
        if (llCtx && xell.DestroyContext)
        {
            xell.DestroyContext(llCtx);
            llCtx = nullptr;
        }
        fgEnabledState = false;
        fgFrameCounter = 0;
        fgEnableErrCount = 0;
        xeLlConfigured = false;
        appliedXeLl = false;
        appliedXeLlInterval = 0;
    }

    void ReleaseSharedImports()
    {
        if (nrTailFence && nrTailVal > 0)
            WaitFenceCpu(nrTailFence.Get(), nrTailVal);
        DestroySwapChain();
        amdFlow.reset();
        amdFlowAttempted = false;
        amdFrameSeq = 0;
        lastGuideSource = -1;
        pipeWarmup = 0;
        pipeMs = 0.0f;
        guideCpuHeap.Reset();
        guideGpuHeap.Reset();
        ShutdownUpscaler();
        ReleaseStage2Resources();
        ReleaseNrResources();
        for (auto& s : sharedSlots)
            s = {};
        sharedGameDoneFence.Reset();
        sharedPresenterDoneFence.Reset();
        sharedAck = 0;
        openGen = 0;
        width = 0;
        height = 0;
        outWidth = 0;
        outHeight = 0;
        format = DXGI_FORMAT_UNKNOWN;
    }

    bool InitDevice(const LUID* adapterLuid)
    {
        using CreateDXGIFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
        HMODULE sysDxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto pCreateDXGIFactory2 = sysDxgi
            ? reinterpret_cast<CreateDXGIFactory2Fn>(GetProcAddress(sysDxgi, "CreateDXGIFactory2"))
            : nullptr;
        if (!pCreateDXGIFactory2 || FAILED(pCreateDXGIFactory2(0, IID_PPV_ARGS(&factory4))))
        {
            LogLine("ERR", "CreateDXGIFactory2 failed");
            return false;
        }
        ComPtr<IDXGIFactory5> factory5;
        BOOL tearingSupported = FALSE;
        allowTearing = SUCCEEDED(factory4.As(&factory5)) &&
            SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                     &tearingSupported, sizeof(tearingSupported))) &&
            tearingSupported != FALSE;

        ComPtr<IDXGIAdapter1> adapter;
        if (adapterLuid && FAILED(factory4->EnumAdapterByLuid(*adapterLuid, IID_PPV_ARGS(&adapter))))
        {
            LogLine("ERR", "EnumAdapterByLuid failed low=%lu high=%ld", adapterLuid->LowPart, adapterLuid->HighPart);
            return false;
        }
        if (!adapterLuid)
        {
            for (UINT i = 0; SUCCEEDED(factory4->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf())); ++i)
            {
                DXGI_ADAPTER_DESC1 candidate {};
                if (SUCCEEDED(adapter->GetDesc1(&candidate)) && candidate.VendorId == 0x8086 &&
                    SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, __uuidof(ID3D12Device), nullptr)))
                    break;
            }
            if (!adapter && FAILED(factory4->EnumAdapters1(0, &adapter)))
                return false;
        }

        DXGI_ADAPTER_DESC1 ad {};
        adapter->GetDesc1(&ad);
        selectedAdapter = adapter;
        LogLine("INFO", "Selected adapter vendor=0x%04X device=0x%04X", ad.VendorId, ad.DeviceId);

        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&dev))))
        {
            LogLine("ERR", "D3D12CreateDevice failed");
            return false;
        }

        D3D12_COMMAND_QUEUE_DESC qd {};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        const auto createQueue = [&](const char* name, ComPtr<ID3D12CommandQueue>& queue)
        {
            qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
            const HRESULT highResult = dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
            if (FAILED(highResult))
            {
                LogLine("WARN", "%s queue priority=HIGH failed hr=0x%08X; retrying NORMAL", name, unsigned(highResult));
                qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
                if (!CheckHr(name, dev->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue))))
                    return false;
            }
            LogLine("INFO", "D3D12 %s queue created (priority=%s)", name,
                    queue->GetDesc().Priority == D3D12_COMMAND_QUEUE_PRIORITY_HIGH ? "HIGH" : "NORMAL");
            return true;
        };
        if (!createQueue("present", presentQueue) || !createQueue("nr", nrQueue) ||
            FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&presSyncFence))) ||
            FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&nrTailFence))))
        {
            LogLine("ERR", "CreateCommandQueue/Fence failed");
            return false;
        }

        xefg.Load(exeDir);
        xell.Load(exeDir);
        return true;
    }

    bool OpenNamedSharedFence(const std::wstring& name, ComPtr<ID3D12Fence>& out)
    {
        HANDLE h = nullptr;
        HRESULT hrOpen = dev->OpenSharedHandleByName(name.c_str(), GENERIC_ALL, &h);
        if ((FAILED(hrOpen) || !h))
            hrOpen = dev->OpenSharedHandleByName(name.c_str(), GENERIC_READ | GENERIC_WRITE, &h);
        if (FAILED(hrOpen) || !h)
            return false;
        const HRESULT hrDev = dev->OpenSharedHandle(h, IID_PPV_ARGS(&out));
        CloseHandle(h);
        return SUCCEEDED(hrDev);
    }

    bool OpenNamedSharedTex(const std::wstring& name, ComPtr<ID3D12Resource>& out)
    {
        HANDLE h = nullptr;
        HRESULT hrOpen = dev->OpenSharedHandleByName(name.c_str(), GENERIC_ALL, &h);
        if ((FAILED(hrOpen) || !h))
            hrOpen = dev->OpenSharedHandleByName(name.c_str(), GENERIC_READ | GENERIC_WRITE, &h);
        if (FAILED(hrOpen) || !h)
            return false;
        const HRESULT hrDev = dev->OpenSharedHandle(h, IID_PPV_ARGS(&out));
        CloseHandle(h);
        return SUCCEEDED(hrDev);
    }

    bool InitXeFgSwapChain(bool depthInverted, bool wantFg, bool useTearing)
    {
        DestroySwapChain();
        fgInvertedDepth = depthInverted;

        if (!xefg.mod)
        {
            LogLine("ERR", "libxess_fg.dll not loaded");
            SetStatus("libxess_fg.dll missing");
            return false;
        }

        if (xefg.CreateContext(dev.Get(), &fgCtx) != XEFG_SWAPCHAIN_RESULT_SUCCESS || !fgCtx)
        {
            LogLine("ERR", "xefgSwapChainD3D12CreateContext failed");
            SetStatus("XeFG CreateContext failed");
            return false;
        }

        if (xefg.SetLoggingCallback)
            xefg.SetLoggingCallback(fgCtx, XEFG_SWAPCHAIN_LOGGING_LEVEL_WARNING, XeFgLogCallback, nullptr);

        xefg_swapchain_properties_t props {};
        if (xefg.GetProperties(fgCtx, &props) == XEFG_SWAPCHAIN_RESULT_SUCCESS && props.maxSupportedInterpolations > 0)
            maxFgInterp = props.maxSupportedInterpolations;
        else
            maxFgInterp = 1;

        if (xell.CreateContext && xefg.SetLatencyReduction)
        {
            if (xell.CreateContext(dev.Get(), &llCtx) == XELL_RESULT_SUCCESS && llCtx)
            {
                const float baseFps = BaseFpsLimit();
                ApplyXeLl(WantXeLlActive(wantFg, baseFps), baseFps);
                const auto lr = xefg.SetLatencyReduction(fgCtx, llCtx);
                LogLine("INFO", "XeFG SetLatencyReduction res=%d", int(lr));
            }
        }

        const uint32_t scW = outWidth ? outWidth : width;
        const uint32_t scH = outHeight ? outHeight : height;

        DXGI_SWAP_CHAIN_DESC1 scDesc {};
        scDesc.Width = scW;
        scDesc.Height = scH;
        scDesc.Format = format;
        scDesc.SampleDesc = { 1, 0 };
        scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scDesc.BufferCount = 3;
        scDesc.Scaling = DXGI_SCALING_STRETCH;
        scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        scDesc.Flags = useTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

        xefg_swapchain_d3d12_init_params_t initP {};
        initP.pApplicationSwapChain = nullptr;
        initP.initFlags = XEFG_SWAPCHAIN_INIT_FLAG_NONE;
        if (depthInverted)
            initP.initFlags |= XEFG_SWAPCHAIN_INIT_FLAG_INVERTED_DEPTH;
        initP.maxInterpolatedFrames = maxFgInterp;
        initP.creationNodeMask = 1;
        initP.visibleNodeMask = 1;
        initP.uiMode = XEFG_SWAPCHAIN_UI_MODE_NONE;

        const auto res = xefg.InitFromDesc(fgCtx, overlayHwnd, &scDesc, nullptr, presentQueue.Get(), factory4.Get(), &initP);
        if (res != XEFG_SWAPCHAIN_RESULT_SUCCESS)
        {
            if (useTearing)
            {
                LogLine("WARN", "XeFG InitFromDesc with tearing=1 failed res=%d; retrying tearing=0", int(res));
                return InitXeFgSwapChain(depthInverted, wantFg, false);
            }
            LogLine("ERR", "xefgSwapChainD3D12InitFromSwapChainDesc failed res=%d (%ux%u fmt=%u)", int(res), scW,
                    scH, unsigned(format));
            SetStatus("XeFG InitFromDesc failed");
            DestroySwapChain();
            return false;
        }

        if (xefg.GetSwapChainPtr(fgCtx, IID_PPV_ARGS(&swapChain)) != XEFG_SWAPCHAIN_RESULT_SUCCESS || !swapChain)
        {
            LogLine("ERR", "xefgSwapChainD3D12GetSwapChainPtr failed");
            SetStatus("XeFG GetSwapChainPtr failed");
            DestroySwapChain();
            return false;
        }
        DXGI_SWAP_CHAIN_DESC1 actualDesc {};
        swapChainAllowTearing = SUCCEEDED(swapChain->GetDesc1(&actualDesc)) &&
            (actualDesc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0;
        CheckHr("Presenter/MakeWindowAssociation", factory4->MakeWindowAssociation(overlayHwnd,
            DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER));
        if (format == DXGI_FORMAT_R10G10B10A2_UNORM)
            swapChain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
        else if (format == DXGI_FORMAT_R16G16B16A16_FLOAT)
            swapChain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709);
        else
            swapChain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);

        appliedFgInterp = maxFgInterp;
        xefg.SetEnabled(fgCtx, 0);
        fgEnabledState = false;
        fgFrameCounter = 0;
        LogLine("INFO", "XeFG overlay swapchain created (%ux%u fmt=%u maxInterp=%u depthInv=%d tearing=%d)", scW, scH,
                unsigned(format), maxFgInterp, depthInverted, swapChainAllowTearing);
        return true;
    }

    bool InitOutputSwapChain(bool depthInverted, bool wantFg)
    {
        if (InitXeFgSwapChain(depthInverted, wantFg, allowTearing))
            return true;
        if (!externalCapture && !reNativeFeed)
            return false;
        DestroySwapChain();
        DXGI_SWAP_CHAIN_DESC1 desc {};
        desc.Width = outWidth;
        desc.Height = outHeight;
        desc.Format = format;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 3;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags = allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        ComPtr<IDXGISwapChain1> plain;
        if (!CheckHr("CreateSwapChainForHwnd(fallback)", factory4->CreateSwapChainForHwnd(
                presentQueue.Get(), overlayHwnd, &desc, nullptr, nullptr, &plain)) ||
            !CheckHr("QueryInterface(IDXGISwapChain3)", plain.As(&swapChain)))
            return false;
        swapChainAllowTearing = (desc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) != 0;
        CheckHr("Capture/MakeWindowAssociation", factory4->MakeWindowAssociation(overlayHwnd,
            DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER));
        if (xell.CreateContext && xell.CreateContext(dev.Get(), &llCtx) == XELL_RESULT_SUCCESS)
        {
            const float baseFps = BaseFpsLimit();
            ApplyXeLl(WantXeLlActive(wantFg, baseFps), baseFps);
        }
        LogLine("INFO", "Using native DX12 presentation without XeFG (tearing=%d)", swapChainAllowTearing);
        return true;
    }

    bool ResizeCaptureSwapChain(uint32_t w, uint32_t h)
    {
        if (fgCtx && fgEnabledState)
        {
            const auto rc = xefg.SetEnabled(fgCtx, 0);
            if (rc != XEFG_SWAPCHAIN_RESULT_SUCCESS)
            {
                LogLine("ERR", "Capture resize: XeFG SetEnabled(0) failed result=%d", int(rc));
                return false;
            }
        }
        fgEnabledState = false;
        captureCache.Invalidate();
        cachedFrameValue = 0;
        LogLine("INFO", "Resizing capture swap chain buffers to %ux%u", w, h);
        const UINT flags = swapChainAllowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        return CheckHr("Capture/ResizeBuffers", swapChain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, flags));
    }

    bool EnsureGeneration(uint32_t gen, uint32_t w, uint32_t h, DXGI_FORMAT fmt, bool depthInverted, bool wantFg)
    {
        uint32_t targetOutW = w;
        uint32_t targetOutH = h;
        ComputeTargetOutputSize(w, h, targetOutW, targetOutH);

        if (openGen == gen && width == w && height == h && format == fmt && swapChain)
        {
            if (outWidth != targetOutW || outHeight != targetOutH)
            {
                cursorFault = false;
                LogLine("INFO", "Output size changed %ux%u -> %ux%u (in=%ux%u, scaleToMonitor=%d)",
                        outWidth, outHeight, targetOutW, targetOutH, w, h, panelCfg.scaleToMonitor ? 1 : 0);
                ReleaseStage2Resources();
                outWidth = targetOutW;
                outHeight = targetOutH;
                haveLastRect = false;
                if (externalCapture && fgInvertedDepth == depthInverted)
                    return ResizeCaptureSwapChain(targetOutW, targetOutH);
                return InitOutputSwapChain(depthInverted, wantFg) || CheckHr("EnsureGeneration/recreate swapchain", E_FAIL);
            }
            if (fgInvertedDepth != depthInverted)
                return InitOutputSwapChain(depthInverted, wantFg) || CheckHr("EnsureGeneration/recreate swapchain", E_FAIL);
            return true;
        }

        ReleaseSharedImports();
        cursorFault = false;
        width = w;
        height = h;
        outWidth = targetOutW;
        outHeight = targetOutH;
        format = fmt;

        const bool fencesReady = externalCapture
            ? (wgc ? wgc->OpenFences(dev.Get(), &sharedGameDoneFence)
                   : CheckHr("EnsureGeneration/Create OBS fence",
                             dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&sharedGameDoneFence))))
            : (OpenNamedSharedFence(ovl::MakeFenceName(gamePid, gen, false), sharedGameDoneFence) &&
               OpenNamedSharedFence(ovl::MakeFenceName(gamePid, gen, true), sharedPresenterDoneFence));
        if (!fencesReady)
        {
            LogLine("ERR", "EnsureGeneration/shared fences gen=%u HRESULT=0x%08X", gen, unsigned(E_FAIL));
            ReleaseSharedImports();
            return false;
        }

        for (uint32_t i = 0; i < ovl::kOverlaySlots; ++i)
        {
            auto& s = sharedSlots[i];
            const bool imported = externalCapture
                ? (wgc ? wgc->CreateSlot(dev.Get(), w, h, s.captureSlot, &s.color)
                       : bool(s.color = CreateTex2D(dev.Get(), w, h, fmt, D3D12_RESOURCE_FLAG_NONE,
                                                    D3D12_RESOURCE_STATE_COMMON)))
                : (OpenNamedSharedTex(ovl::MakeTexName(gamePid, gen, L"Color", i), s.color) &&
                   OpenNamedSharedTex(ovl::MakeTexName(gamePid, gen, L"Mv", i), s.mv) &&
                   OpenNamedSharedTex(ovl::MakeTexName(gamePid, gen, L"Depth", i), s.depth));
            if (!imported)
            {
                LogLine("ERR", "EnsureGeneration/import color and guides gen=%u slot=%u HRESULT=0x%08X", gen, i, unsigned(E_FAIL));
                ReleaseSharedImports();
                return false;
            }
            s.presMv = CreateTex2D(dev.Get(), w, h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            s.presDepth = CreateTex2D(dev.Get(), w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            if (!s.presMv || !s.presDepth ||
                !CheckHr("EnsureGeneration/Create guide allocator", dev->CreateCommandAllocator(
                    D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.cmdAlloc))) ||
                FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.cmdAlloc.Get(), nullptr,
                                              IID_PPV_ARGS(&s.cmdList))) ||
                !CheckHr("EnsureGeneration/Close guide list", s.cmdList->Close()) ||
                FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.hudAlloc))) ||
                FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.hudAlloc.Get(), nullptr,
                                              IID_PPV_ARGS(&s.hudList))) ||
                !CheckHr("EnsureGeneration/Close HUD list", s.hudList->Close()))
            {
                LogLine("ERR", "EnsureGeneration/create guide resources or command lists slot=%u HRESULT=0x%08X", i, unsigned(E_FAIL));
                ReleaseSharedImports();
                return false;
            }
            if (obs &&
                (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.captureAlloc))) ||
                 FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.captureAlloc.Get(), nullptr,
                                               IID_PPV_ARGS(&s.captureList))) ||
                 FAILED(s.captureList->Close())))
            {
                LogLine("ERR", "EnsureGeneration/create OBS upload commands slot=%u HRESULT=0x%08X", i, unsigned(E_FAIL));
                ReleaseSharedImports();
                return false;
            }
        }

        D3D12_FEATURE_DATA_FORMAT_SUPPORT sup {};
        sup.Format = fmt;
        const bool supOk = SUCCEEDED(dev->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &sup, sizeof(sup)));
        directUavWork = supOk && ((sup.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD) != 0) &&
                        ((sup.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) != 0);
        nrWorkFormat = directUavWork ? fmt : DXGI_FORMAT_R16G16B16A16_FLOAT;

        if (!CompileBlitPipelines(fmt, !directUavWork))
        {
            LogLine("ERR", "EnsureGeneration/CompileBlitPipelines fmt=%u HRESULT=0x%08X", unsigned(fmt), unsigned(E_FAIL));
            ReleaseSharedImports();
            return false;
        }

        if (!InitOutputSwapChain(depthInverted, wantFg))
        {
            CheckHr("EnsureGeneration/InitOutputSwapChain", E_FAIL);
            ReleaseSharedImports();
            return false;
        }

        openGen = gen;
        LogLine("INFO", "Opened shared gen=%u (%ux%u fmt=%u directUav=%d workFmt=%u)", gen, w, h, unsigned(fmt),
                directUavWork ? 1 : 0, unsigned(nrWorkFormat));
        return true;
    }

    bool EnsureNrSlotResources()
    {
        if (!normCommit)
        {
            normCommit =
                nrb::input_texture(dev.Get(), 2, 1, DXGI_FORMAT_R32G32B32A32_FLOAT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            if (!normCommit)
                return false;
        }
        if (!stabHistory[0] || !stabHistory[1])
        {
            stabHistory[0] = CreateTex2D(dev.Get(), width, height, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            stabHistory[1] = CreateTex2D(dev.Get(), width, height, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            if (!stabHistory[0] || !stabHistory[1])
                return false;
            stabIdx = 0;
            stabHistoryValid = false;
        }
        if (nrSlots[0].srcCopy)
            return true;

        const UINT inc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for (auto& s : nrSlots)
        {
            s = {};
            if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.preAlloc))) ||
                FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.preAlloc.Get(), nullptr,
                                              IID_PPV_ARGS(&s.preList))) ||
                FAILED(s.preList->Close()) ||
                FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.postAlloc))) ||
                FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.postAlloc.Get(), nullptr,
                                              IID_PPV_ARGS(&s.postList))) ||
                FAILED(s.postList->Close()))
                return false;

            s.srcCopy = CreateTex2D(dev.Get(), width, height, nrWorkFormat, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            s.mvTex = CreateTex2D(dev.Get(), width, height, DXGI_FORMAT_R16G16_FLOAT,
                                  D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                  D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            s.depthTex = CreateTex2D(dev.Get(), width, height, DXGI_FORMAT_R32_FLOAT,
                                     D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                     D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            s.dstOut = CreateTex2D(dev.Get(), width, height, nrWorkFormat, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            s.stabOut = CreateTex2D(dev.Get(), width, height, nrWorkFormat, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            if (!s.srcCopy || !s.mvTex || !s.depthTex || !s.dstOut || !s.stabOut)
                return false;

            D3D12_DESCRIPTOR_HEAP_DESC shd {};
            shd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            shd.NumDescriptors = 7;
            shd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(dev->CreateDescriptorHeap(&shd, IID_PPV_ARGS(&s.stabHeap))))
                return false;

            if (directUavWork && (format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM))
            {
                D3D12_RESOURCE_DESC rbDesc {};
                rbDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                rbDesc.Width = 256u * 64u;
                rbDesc.Height = 1;
                rbDesc.DepthOrArraySize = 1;
                rbDesc.MipLevels = 1;
                rbDesc.SampleDesc.Count = 1;
                rbDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                D3D12_HEAP_PROPERTIES rbHp {};
                rbHp.Type = D3D12_HEAP_TYPE_READBACK;
                dev->CreateCommittedResource(&rbHp, D3D12_HEAP_FLAG_NONE, &rbDesc, D3D12_RESOURCE_STATE_COPY_DEST,
                                             nullptr, IID_PPV_ARGS(&s.rbSrc));
                dev->CreateCommittedResource(&rbHp, D3D12_HEAP_FLAG_NONE, &rbDesc, D3D12_RESOURCE_STATE_COPY_DEST,
                                             nullptr, IID_PPV_ARGS(&s.rbDst));
            }

            if (!directUavWork)
            {
                D3D12_DESCRIPTOR_HEAP_DESC chd {};
                chd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                chd.NumDescriptors = 4;
                chd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                if (FAILED(dev->CreateDescriptorHeap(&chd, IID_PPV_ARGS(&s.convHeap))))
                    return false;
                s.bbCopy = CreateTex2D(dev.Get(), width, height, format, D3D12_RESOURCE_FLAG_NONE,
                                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                if (!s.bbCopy)
                    return false;
                auto convCpu = [&](UINT idx)
                {
                    auto hCpu = s.convHeap->GetCPUDescriptorHandleForHeapStart();
                    hCpu.ptr += SIZE_T(idx) * inc;
                    return hCpu;
                };
                D3D12_SHADER_RESOURCE_VIEW_DESC sdBb {};
                sdBb.Format = format;
                sdBb.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                sdBb.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                sdBb.Texture2D.MipLevels = 1;
                dev->CreateShaderResourceView(s.bbCopy.Get(), &sdBb, convCpu(0));

                D3D12_SHADER_RESOURCE_VIEW_DESC sdWork {};
                sdWork.Format = nrWorkFormat;
                sdWork.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                sdWork.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                sdWork.Texture2D.MipLevels = 1;
                dev->CreateShaderResourceView(s.dstOut.Get(), &sdWork, convCpu(1));

                D3D12_UNORDERED_ACCESS_VIEW_DESC udWork {};
                udWork.Format = nrWorkFormat;
                udWork.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                dev->CreateUnorderedAccessView(s.srcCopy.Get(), nullptr, &udWork, convCpu(2));

                dev->CreateShaderResourceView(s.stabOut.Get(), &sdWork, convCpu(3));
            }
        }
        return true;
    }

    bool EnsureNrAttached(int reqModel)
    {
        if (processor.process && attachedModel == reqModel)
            return true;
        const ULONGLONG nowTick = GetTickCount64();
        if (nrRetryTick != 0 && nowTick < nrRetryTick)
            return false;
        if (processor.process)
        {
            if (nrTailFence && nrTailVal > 0)
                WaitFenceCpu(nrTailFence.Get(), nrTailVal);
            RetireNrCompleted();
            for (const auto& s : nrSlots)
            {
                if (!s.retired)
                    return false;
            }
            if (activeMod && activeMod->shutdown)
                activeMod->shutdown();
            processor = {};
            attachedModel = -1;
        }

        auto& mod = reqModel ? smallMod : fullMod;
        const auto pkg = exeDir / L"nr-intel" / (reqModel ? L"small" : L"full");
        if (!mod.attach)
        {
            auto dllPath = pkg / L"nrvk_bridge.dll";
            if (!std::filesystem::exists(dllPath))
                dllPath = exeDir / L"nrvk_bridge.dll";
            mod.dll = LoadLibraryExW(dllPath.c_str(), nullptr,
                                     LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (!mod.dll)
            {
                nrRetryTick = nowTick + 3000;
                SetStatus("nrvk_bridge.dll load failed");
                LogLine("ERR", "LoadLibraryExW(nrvk_bridge.dll) failed err=%lu", GetLastError());
                return false;
            }
            mod.attach = reinterpret_cast<AttachFn>(GetProcAddress(mod.dll, "NRVK_AttachToBridge"));
            mod.shutdown = reinterpret_cast<ShutdownFn>(GetProcAddress(mod.dll, "NRVK_Shutdown"));
            if (!mod.attach || !mod.shutdown)
            {
                nrRetryTick = nowTick + 3000;
                SetStatus("nrvk_bridge exports missing");
                return false;
            }
        }

        activeMod = &mod;
        auto manifest = (pkg / L"manifest").lexically_normal();
        // Nested installs, including the built-in player, can exceed MAX_PATH when
        // the frozen bridge resolves the cold weights relative to this directory.
        const auto path = manifest.wstring();
        if (manifest.is_absolute() && !path.starts_with(L"\\\\?\\"))
            manifest = path.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + path.substr(2) : L"\\\\?\\" + path;
        const auto utf8Manifest = manifest.u8string();
        manifestDir.assign(utf8Manifest.begin(), utf8Manifest.end());
        mirrorStatusPath = exeDir / L"nr-intel" / L"status.json";
        tempStatusPath = mirrorStatusPath;
        if (!externalCapture)
        {
            wchar_t tempBuf[MAX_PATH] {};
            const DWORD tLen = GetTempPathW(MAX_PATH, tempBuf);
            if (tLen > 0 && tLen < MAX_PATH)
            {
                std::error_code ec;
                const auto tempDir = std::filesystem::path(tempBuf) / L"IntelNR";
                std::filesystem::create_directories(tempDir, ec);
                if (!ec)
                    tempStatusPath = tempDir / (L"native_status_" + std::to_wstring(GetCurrentProcessId()) + L".json");
            }
        }
        statusPathText = tempStatusPath.string();
        StartStatusMirror();
        RuntimeConfig cfg { sizeof(RuntimeConfig), manifestDir.c_str(), nullptr, statusPathText.c_str(), 4, 0u };
        g_regSlot.store(&processor, std::memory_order_release);
        int rc = mod.attach(dev.Get(), &cfg, RegisterProc);
        if (rc == 0 && !processor.process && mod.shutdown() == 0)
            rc = mod.attach(dev.Get(), &cfg, RegisterProc);
        if (rc != 0 || !processor.process)
        {
            nrRetryTick = nowTick + 3000;
            SetStatus("nrvk attach failed");
            LogLine("ERR", "NRVK_AttachToBridge failed model=%d rc=%d", reqModel, rc);
            return false;
        }
        nrRetryTick = 0;
        attachedModel = reqModel;
        LogLine("INFO", "Attached nrvk_bridge model=%d manifest=%s", reqModel, manifestDir.c_str());
        return true;
    }

    bool RunNr(const ovl::IntelNrOverlayIpc& snap, SharedImportSlot& impSlot, ID3D12Resource* targetBb, uint64_t seq,
               ID3D12Resource** outNrTex = nullptr, ID3D12Resource** outRawTex = nullptr, size_t* outSlotIdx = nullptr)
    {
        const int reqModel = snap.nrModel ? 1 : 0;
        const auto preflightError = [&](unsigned bit, const char* step, HRESULT hr)
        {
            if (!(loggedNrPreflightErrors & bit))
            {
                loggedNrPreflightErrors |= bit;
                LogLine("ERR", "RunNr/%s HRESULT=0x%08X input=%ux%u workFmt=%u model=%d nrInputHeight=%u",
                        step, unsigned(hr), width, height, unsigned(nrWorkFormat), reqModel, snap.nrInputHeight);
            }
            return false;
        };
        if (!EnsureNrSlotResources())
            return preflightError(1, "EnsureNrSlotResources", E_FAIL);
        if (!EnsureNrAttached(reqModel))
            return false;
        if (!inputShaders.Ensure(dev.Get(), (exeDir / L"nr_hdr_proxy.hlsl").wstring()))
        {
            LogLine("ERR", "nr_hdr_proxy.hlsl load failed: %s", inputShaders.error.c_str());
            SetStatus("nr_hdr_proxy.hlsl failed");
            return false;
        }

        const size_t nrIdx = (nrCursor++) % ovl::kOverlaySlots;
        auto& slot = nrSlots[nrIdx];
        if (slot.tailValue > 0)
            WaitFenceCpu(nrTailFence.Get(), slot.tailValue);
        if (slot.stage2PresVal > 0)
            WaitFenceCpu(presSyncFence.Get(), slot.stage2PresVal);
        RetireNrCompleted();

        if (slot.rbPending && slot.rbSrc && slot.rbDst)
        {
            const D3D12_RANGE rbRange { 0, 256u * 64u };
            const uint8_t* pSrc = nullptr;
            const uint8_t* pDst = nullptr;
            if (SUCCEEDED(slot.rbSrc->Map(0, &rbRange, reinterpret_cast<void**>(const_cast<uint8_t**>(&pSrc)))) &&
                SUCCEEDED(slot.rbDst->Map(0, &rbRange, reinterpret_cast<void**>(const_cast<uint8_t**>(&pDst)))))
            {
                double sumDiff = 0.0;
                double maxDiff = 0.0;
                for (uint32_t y = 0; y < 64u; ++y)
                {
                    const uint8_t* rs = pSrc + y * 256u;
                    const uint8_t* rd = pDst + y * 256u;
                    for (uint32_t x = 0; x < 64u; ++x)
                    {
                        for (uint32_t c = 0; c < 3u; ++c)
                        {
                            const double d = std::abs(double(rd[x * 4u + c]) - double(rs[x * 4u + c]));
                            sumDiff += d;
                            if (d > maxDiff)
                                maxDiff = d;
                        }
                    }
                }
                const uint8_t* cs = pSrc + 32u * 256u + 32u * 4u;
                const uint8_t* cd = pDst + 32u * 256u + 32u * 4u;
                lastNrMeanDiff = static_cast<float>(sumDiff / (64.0 * 64.0 * 3.0));
                lastNrMaxDiff = static_cast<float>(maxDiff);
                ++diffLogCount;
                if (diffLogCount <= 5 || (diffLogCount % 10) == 0)
                {
                    LogLine("INFO", "NR diff probe #%u: mean=%.2f max=%.1f center src=(%u,%u,%u) dst=(%u,%u,%u)",
                            diffLogCount, lastNrMeanDiff, lastNrMaxDiff, cs[0], cs[1], cs[2], cd[0], cd[1], cd[2]);
                }
            }
            const D3D12_RANGE emptyRange { 0, 0 };
            if (pDst) slot.rbDst->Unmap(0, &emptyRange);
            if (pSrc) slot.rbSrc->Unmap(0, &emptyRange);
            slot.rbPending = false;
        }

        const bool isHdrPq = (snap.flags & ovl::OVL_FLAG_HDR_PQ) != 0;
        const bool isHdrScRgb = (snap.flags & ovl::OVL_FLAG_HDR_SCRGB) != 0;
        nrb::InputEncoding enc = nrb::InputEncoding::Sdr;
        if (panelCfg.nrSourceEncoding > 0 && panelCfg.nrSourceEncoding <= 5)
            enc = static_cast<nrb::InputEncoding>(panelCfg.nrSourceEncoding);
        else if (isHdrPq && format == DXGI_FORMAT_R10G10B10A2_UNORM)
            enc = nrb::InputEncoding::Pq;
        else if (isHdrScRgb || format == DXGI_FORMAT_R16G16B16A16_FLOAT)
            enc = nrb::InputEncoding::Linear;

        const auto codec = static_cast<nrb::InputCodec>(std::clamp(panelCfg.nrInputCodec, 0, 2));
        const float linearNits = std::clamp(panelCfg.nrLinearUnitNits, 0.0f, 1000.0f);
        const auto colorContract =
            nrb::input_color_contract(nrb::input_storage(format), true, isHdrPq || isHdrScRgb, enc, 0,
                                      codec, linearNits);
        if (!colorContract.valid)
            return preflightError(2, "input color contract", E_INVALIDARG);

        const bool hasMv = (snap.flags & ovl::OVL_FLAG_HAS_MV) != 0;
        const bool depthInv = (snap.flags & ovl::OVL_FLAG_DEPTH_INVERTED) != 0;
        const float mvScaleX = (std::isfinite(snap.mvScaleX) && snap.mvScaleX != 0.0f) ? snap.mvScaleX : 1.0f;
        const float mvScaleY = (std::isfinite(snap.mvScaleY) && snap.mvScaleY != 0.0f) ? snap.mvScaleY : 1.0f;

        nrb::IntelInputConstants ic {};
        ic.width = width;
        ic.height = height;
        ic.sourceWidth = width;
        ic.sourceHeight = height;
        ic.motionWidth = width;
        ic.motionHeight = height;
        ic.motionScaleX = mvScaleX;
        ic.motionScaleY = mvScaleY;
        ic.encoding = colorContract.encoding;
        ic.curve = colorContract.curve;
        ic.hdr = colorContract.hdr;
        ic.feed = 0u;
        ic.divisor = colorContract.divisor;
        ic.preExposure = 1.0f;
        ic.exposureScale = 1.0f;
        const float extrap = std::clamp(snap.nrExtrapolation >= 1.0f ? snap.nrExtrapolation : 1.0f, 1.0f, 4.0f);
        const float shadowFloor = std::clamp(snap.nrShadowFloor, 0.0f, 1.0f);
        ic.extrapolation = extrap;
        ic.strength = std::clamp(snap.nrDisplayStrength, 0.0f, 1.0f);
        ic.shadowFloor = shadowFloor;
        ic.shadowRange = 0.15f;
        ic.hdrKnee = 1.2f;
        ic.chromaClamp = 1;
        ic.token = ++inputToken;
        ic.useMotion = hasMv ? 1u : 0u;
        ic.governor = 3;
        const ULONGLONG nowMs = GetTickCount64();
        const float dt = submittedAt ? std::clamp(float(nowMs - submittedAt) / 1000.0f, 0.0f, 0.1f) : (1.0f / 60.0f);
        ic.attack = 4.0f * dt;
        ic.release = 0.5f * dt;
        const bool resetReq = (snap.flags & ovl::OVL_FLAG_RESET_HISTORY) != 0;
        ic.snap = (resetReq && (!resetAt || nowMs - resetAt >= 250)) ? 1.0f : 0.0f;
        submittedAt = nowMs;
        if (resetReq)
            resetAt = nowMs;
        ic.depthWidth = width;
        ic.depthHeight = height;
        ic.useDepth = 1u;

        if (!slot.adapter)
        {
            auto cand = std::make_unique<nrb::IntelInputAdapter>();
            if (!cand->Initialize(&inputShaders, slot.srcCopy.Get(), slot.mvTex.Get(), nullptr, slot.depthTex.Get(),
                                  DXGI_FORMAT_R32_FLOAT, slot.dstOut.Get(), normCommit.Get(), ic))
            {
                LogLine("ERR", "IntelInputAdapter::Initialize failed");
                return false;
            }
            slot.adapter = std::move(cand);
        }
        else
        {
            slot.adapter->UpdateConstants(ic);
        }

        if (FAILED(slot.preAlloc->Reset()) || FAILED(slot.preList->Reset(slot.preAlloc.Get(), nullptr)))
            return false;

        const UINT inc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

        if (directUavWork)
        {
            nrb::input_barrier(slot.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_COMMON,
                               D3D12_RESOURCE_STATE_COPY_SOURCE);
            nrb::input_barrier(slot.preList.Get(), slot.srcCopy.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_COPY_DEST);
            slot.preList->CopyResource(slot.srcCopy.Get(), impSlot.color.Get());
            nrb::input_barrier(slot.preList.Get(), slot.srcCopy.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            nrb::input_barrier(slot.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                               D3D12_RESOURCE_STATE_COMMON);
        }
        else
        {
            nrb::input_barrier(slot.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_COMMON,
                               D3D12_RESOURCE_STATE_COPY_SOURCE);
            nrb::input_barrier(slot.preList.Get(), slot.bbCopy.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_COPY_DEST);
            slot.preList->CopyResource(slot.bbCopy.Get(), impSlot.color.Get());
            nrb::input_barrier(slot.preList.Get(), slot.bbCopy.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            nrb::input_barrier(slot.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                               D3D12_RESOURCE_STATE_COMMON);

            nrb::input_barrier(slot.preList.Get(), slot.srcCopy.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            ID3D12DescriptorHeap* cHeaps[] = { slot.convHeap.Get() };
            slot.preList->SetDescriptorHeaps(1, cHeaps);
            slot.preList->SetComputeRootSignature(convRoot.Get());
            auto cGpu = slot.convHeap->GetGPUDescriptorHandleForHeapStart();
            slot.preList->SetComputeRootDescriptorTable(0, cGpu);
            cGpu.ptr += 2 * UINT64(inc);
            slot.preList->SetComputeRootDescriptorTable(1, cGpu);
            const uint32_t cConsts[4] = { width, height, 0u, 0u };
            slot.preList->SetComputeRoot32BitConstants(2, 4, cConsts, 0);
            slot.preList->SetPipelineState(convCsPso.Get());
            slot.preList->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
            nrb::input_barrier(slot.preList.Get(), slot.srcCopy.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }

        // Copy presMv / presDepth into NR adapter input textures
        nrb::input_barrier(slot.preList.Get(), impSlot.presMv.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_COPY_SOURCE);
        nrb::input_barrier(slot.preList.Get(), slot.mvTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_COPY_DEST);
        slot.preList->CopyResource(slot.mvTex.Get(), impSlot.presMv.Get());
        nrb::input_barrier(slot.preList.Get(), slot.mvTex.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        nrb::input_barrier(slot.preList.Get(), impSlot.presMv.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        nrb::input_barrier(slot.preList.Get(), impSlot.presDepth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_COPY_SOURCE);
        nrb::input_barrier(slot.preList.Get(), slot.depthTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_COPY_DEST);
        slot.preList->CopyResource(slot.depthTex.Get(), impSlot.presDepth.Get());
        nrb::input_barrier(slot.preList.Get(), slot.depthTex.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        nrb::input_barrier(slot.preList.Get(), impSlot.presDepth.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        nrb::input_barrier(slot.preList.Get(), slot.adapter->proxy_color(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        nrb::input_barrier(slot.preList.Get(), slot.adapter->nr_motion(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (slot.adapter->nr_depth())
        {
            nrb::input_barrier(slot.preList.Get(), slot.adapter->nr_depth(),
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        slot.adapter->RecordPrepare(slot.preList.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (FAILED(slot.preList->Close()))
            return false;

        // Wait on sharedGameDoneFence and presentQueue guide copy before executing NR preList
        presentQueue->Signal(presSyncFence.Get(), ++presSyncVal);
        nrQueue->Wait(presSyncFence.Get(), presSyncVal);

        ID3D12CommandList* preCmd = slot.preList.Get();
        nrQueue->ExecuteCommandLists(1, &preCmd);
        UINT64 capturePrepare = 0;
        if (externalCapture)
        {
            capturePrepare = ++nrTailVal;
            if (!CheckHr("RunNr/Signal capture prepare", nrQueue->Signal(nrTailFence.Get(), capturePrepare)))
                return false;
        }
        const auto releaseCaptureRead = [&]
        {
            if (capturePrepare)
            {
                slot.tailValue = capturePrepare;
                CheckHr("RunNr/Wait capture prepare before fallback", presentQueue->Wait(nrTailFence.Get(), capturePrepare));
            }
        };

        NRB_Frame nf {};
        nf.abi_size = sizeof(nf);
        nf.device = dev.Get();
        nf.queue = nrQueue.Get();
        nf.color = slot.adapter->proxy_color();
        nf.motion = slot.adapter->nr_motion();
        nf.depth = slot.adapter->nr_depth();
        nf.route = NRB_ROUTE_DLSS;
        nf.route_evidence = NRB_EVIDENCE_EXTERNAL_UNTAGGED;
        nf.render_width = width;
        nf.render_height = height;
        nf.output_width = width;
        nf.output_height = height;
        nf.motion_scale_x = 1.0f;
        nf.motion_scale_y = 1.0f;
        nf.motion_scale_origin = NRB_MV_DLSS_NGX;
        nf.pre_exposure = 1.0f;
        nf.exposure_scale = 1.0f;
        nf.low_resolution_motion = 1;
        nf.depth_inverted = depthInv ? 1u : 0u;
        nf.frame_id = ++nrSubmitSeq;
        const bool skinOn = panelCfg.nrAutoMask && panelCfg.nrSkinEnabled;
        nf.controls = {
            sizeof(NRB_Controls),
            1,
            snap.nrInputHeight,
            snap.nrStyle,
            hasMv ? NRB_HISTORY_FUSED : NRB_HISTORY_ZERO_MOTION,
            1,
            panelCfg.nrAutoMask ? 1u : 0u,
            skinOn ? 1u : 0u,
            std::clamp(snap.nrDisplayStrength, 0.0f, 1.0f),
            snap.nrIntensity,
            snap.nrTone,
            std::clamp(panelCfg.nrStructure, 0.0f, 2.0f),
            skinOn ? std::clamp(panelCfg.nrSkin, 0.0f, 2.0f) : -1.0f,
        };
        if (std::memcmp(&lastControls, &nf.controls, sizeof(nf.controls)) != 0)
        {
            lastControls = nf.controls;
            ++controlEpoch;
        }
        nf.control_epoch = controlEpoch;

        const nrb::InputHistoryIdentity curId {
            reinterpret_cast<uintptr_t>(dev.Get()),
            { 0, 0, width, height },
            { 0, 0, width, height },
            { 0, 0, width, height },
            uint32_t(nrWorkFormat),
            uint32_t(DXGI_FORMAT_R16G16_FLOAT),
            uint32_t(DXGI_FORMAT_R32_FLOAT),
            width,
            height,
            colorContract,
            mvScaleX,
            mvScaleY,
            hasMv,
            depthInv,
            0u,
        };
        nf.reset_history = nrb::input_history_reset(lastInput, curId, inputPrimed, resetReq, false) ? 1u : 0u;

        NRB_Result nrRes {};
        nrRes.abi_size = sizeof(nrRes);
        const int rc = processor.process(processor.context, &nf, &nrRes);
        lastNrRc = rc;
        if (rc != NRB_OK || !nrRes.color || !nrRes.ready_fence)
        {
            if (!loggedNrProcessError || *loggedNrProcessError != rc)
            {
                LogLine("ERR", "RunNr/process rc=%d input=%ux%u workFmt=%u model=%d nrInputHeight=%u color=%d fence=%d status=%s",
                        rc, width, height, unsigned(nrWorkFormat), reqModel, snap.nrInputHeight, nrRes.color != nullptr,
                        nrRes.ready_fence != nullptr, statusPathText.c_str());
                loggedNrProcessError = rc;
            }
            releaseCaptureRead();
            SetStatus("nr process failed");
            return false;
        }
        loggedNrProcessError.reset();

        lastInput = curId;
        inputPrimed = true;
        slot.nrReadyTex.Attach(nrRes.color);
        slot.nrReadyFence.Attach(nrRes.ready_fence);
        slot.nrReadyVal = nrRes.ready_value;
        slot.hasPendingNr = true;
        slot.retired = false;

        if (!CheckHr("RunNr/Wait ready slot", nrQueue->Wait(slot.nrReadyFence.Get(), slot.nrReadyVal)) ||
            !CheckHr("RunNr/Reset composite allocator", slot.postAlloc->Reset()) ||
            !CheckHr("RunNr/Reset composite list", slot.postList->Reset(slot.postAlloc.Get(), nullptr)))
        {
            releaseCaptureRead();
            return false;
        }

        if (!slot.adapter->RecordComposite(slot.postList.Get(), slot.nrReadyTex.Get(),
                                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, shadowFloor, 1.2f,
                                           nf.controls.style, nf.controls.model_intensity))
        {
            slot.postList->Close();
            releaseCaptureRead();
            return preflightError(4, "RecordComposite", E_FAIL);
        }

        const bool wantStab = (snap.flags & ovl::OVL_FLAG_ENABLE_STABILIZER) != 0 && stabPso && slot.stabOut &&
                              slot.stabHeap && stabHistory[0] && stabHistory[1];
        ID3D12Resource* nrFinal = slot.dstOut.Get();
        if (wantStab)
        {
            if (resetReq)
                stabHistoryValid = false;

            auto* prevHist = stabHistory[stabIdx].Get();
            auto* nextHist = stabHistory[stabIdx ^ 1u].Get();
            auto stabCpu = [&](UINT idx)
            {
                auto hCpu = slot.stabHeap->GetCPUDescriptorHandleForHeapStart();
                hCpu.ptr += SIZE_T(idx) * inc;
                return hCpu;
            };
            auto makeSrv = [&](UINT idx, ID3D12Resource* r, DXGI_FORMAT fmt)
            {
                D3D12_SHADER_RESOURCE_VIEW_DESC d {};
                d.Format = fmt;
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                d.Texture2D.MipLevels = 1;
                dev->CreateShaderResourceView(r, &d, stabCpu(idx));
            };
            auto makeUav = [&](UINT idx, ID3D12Resource* r, DXGI_FORMAT fmt)
            {
                D3D12_UNORDERED_ACCESS_VIEW_DESC d {};
                d.Format = fmt;
                d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                dev->CreateUnorderedAccessView(r, nullptr, &d, stabCpu(idx));
            };

            makeSrv(0, slot.srcCopy.Get(), nrWorkFormat);
            makeSrv(1, slot.dstOut.Get(), nrWorkFormat);
            makeSrv(2, slot.mvTex.Get(), DXGI_FORMAT_R16G16_FLOAT);
            makeSrv(3, slot.depthTex.Get(), DXGI_FORMAT_R32_FLOAT);
            makeSrv(4, prevHist, DXGI_FORMAT_R16G16B16A16_FLOAT);
            makeUav(5, slot.stabOut.Get(), nrWorkFormat);
            makeUav(6, nextHist, DXGI_FORMAT_R16G16B16A16_FLOAT);

            nrb::input_barrier(slot.postList.Get(), slot.stabOut.Get(),
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            nrb::input_barrier(slot.postList.Get(), nextHist,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

            ID3D12DescriptorHeap* sHeaps[] = { slot.stabHeap.Get() };
            slot.postList->SetDescriptorHeaps(1, sHeaps);
            slot.postList->SetComputeRootSignature(stabRoot.Get());
            auto sGpu = slot.stabHeap->GetGPUDescriptorHandleForHeapStart();
            slot.postList->SetComputeRootDescriptorTable(0, sGpu);
            sGpu.ptr += 5 * UINT64(inc);
            slot.postList->SetComputeRootDescriptorTable(1, sGpu);

            const bool hasDepth = (snap.flags & ovl::OVL_FLAG_HAS_DEPTH) != 0 &&
                                  (snap.flags & ovl::OVL_FLAG_FLAT_DEPTH) == 0;
            const uint32_t sFlags = (stabHistoryValid ? 1u : 0u) | (depthInv ? 2u : 0u) | (hasDepth ? 4u : 0u) |
                                    (colorContract.hdr ? 8u : 0u) | (hasMv ? 16u : 0u) | (!hasMv ? 32u : 0u);
            const float sAlpha = std::clamp(snap.stabAlpha > 0.0f ? snap.stabAlpha : 0.80f, 0.0f, 0.95f);
            const float sThresh = std::clamp(snap.stabThreshold > 0.01f ? snap.stabThreshold : 0.25f, 0.02f, 1.0f);
            struct StabConsts
            {
                uint32_t w, h, fl, p0;
                float msx, msy, al, th;
            } sc { width, height, sFlags, 0u, mvScaleX, mvScaleY, sAlpha, sThresh };
            slot.postList->SetComputeRoot32BitConstants(2, 8, &sc, 0);
            slot.postList->SetPipelineState(stabPso.Get());
            slot.postList->Dispatch((width + 7) / 8, (height + 7) / 8, 1);

            nrb::input_barrier(slot.postList.Get(), slot.stabOut.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            nrb::input_barrier(slot.postList.Get(), nextHist, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

            stabIdx ^= 1u;
            stabHistoryValid = true;
            nrFinal = slot.stabOut.Get();
        }
        else
        {
            stabHistoryValid = false;
        }

        if (targetBb == nullptr)
        {
            // Decoupled Stage 1 -> Stage 2 handoff: keep nrFinal & srcCopy in NON_PIXEL_SHADER_RESOURCE
            const bool wantReadback =
                directUavWork && (totalNr % 60) == 0 && slot.rbSrc && slot.rbDst && width >= 64 && height >= 64;
            if (wantReadback)
            {
                nrb::input_barrier(slot.postList.Get(), slot.srcCopy.Get(),
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
                nrb::input_barrier(slot.postList.Get(), nrFinal, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_COPY_SOURCE);
                const UINT rx = (width - 64u) / 2u;
                const UINT ry = (height - 64u) / 2u;
                const D3D12_BOX rbBox { rx, ry, 0u, rx + 64u, ry + 64u, 1u };
                D3D12_TEXTURE_COPY_LOCATION srcTexLoc {};
                srcTexLoc.pResource = slot.srcCopy.Get();
                srcTexLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                D3D12_TEXTURE_COPY_LOCATION dstTexLoc {};
                dstTexLoc.pResource = nrFinal;
                dstTexLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                D3D12_TEXTURE_COPY_LOCATION rbSrcLoc {};
                rbSrcLoc.pResource = slot.rbSrc.Get();
                rbSrcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                rbSrcLoc.PlacedFootprint.Footprint = { format, 64u, 64u, 1u, 256u };
                D3D12_TEXTURE_COPY_LOCATION rbDstLoc {};
                rbDstLoc.pResource = slot.rbDst.Get();
                rbDstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                rbDstLoc.PlacedFootprint.Footprint = { format, 64u, 64u, 1u, 256u };
                slot.postList->CopyTextureRegion(&rbSrcLoc, 0u, 0u, 0u, &srcTexLoc, &rbBox);
                slot.postList->CopyTextureRegion(&rbDstLoc, 0u, 0u, 0u, &dstTexLoc, &rbBox);
                slot.rbPending = true;
                nrb::input_barrier(slot.postList.Get(), nrFinal, D3D12_RESOURCE_STATE_COPY_SOURCE,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                nrb::input_barrier(slot.postList.Get(), slot.srcCopy.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            }
            if (outNrTex) *outNrTex = nrFinal;
            if (outRawTex) *outRawTex = slot.srcCopy.Get();
            if (outSlotIdx) *outSlotIdx = nrIdx;
        }
        else if (directUavWork)
        {
            const bool splitCompare = (snap.flags & ovl::OVL_FLAG_SPLIT_COMPARE) != 0 && width >= 64;
            const bool wantReadback = (totalNr % 60) == 0 && slot.rbSrc && slot.rbDst && width >= 64 && height >= 64;

            if (splitCompare || wantReadback)
                nrb::input_barrier(slot.postList.Get(), slot.srcCopy.Get(),
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
            nrb::input_barrier(slot.postList.Get(), nrFinal, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_COPY_SOURCE);
            nrb::input_barrier(slot.postList.Get(), targetBb, D3D12_RESOURCE_STATE_PRESENT,
                               D3D12_RESOURCE_STATE_COPY_DEST);

            if (splitCompare)
            {
                const UINT midX = width / 2u;
                D3D12_TEXTURE_COPY_LOCATION bbLoc {};
                bbLoc.pResource = targetBb;
                bbLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                D3D12_TEXTURE_COPY_LOCATION origLoc {};
                origLoc.pResource = slot.srcCopy.Get();
                origLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                D3D12_TEXTURE_COPY_LOCATION nrLoc {};
                nrLoc.pResource = nrFinal;
                nrLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

                const D3D12_BOX leftBox { 0u, 0u, 0u, midX, height, 1u };
                slot.postList->CopyTextureRegion(&bbLoc, 0u, 0u, 0u, &origLoc, &leftBox);

                const D3D12_BOX rightBox { midX, 0u, 0u, width, height, 1u };
                slot.postList->CopyTextureRegion(&bbLoc, midX, 0u, 0u, &nrLoc, &rightBox);
            }
            else
            {
                slot.postList->CopyResource(targetBb, nrFinal);
            }

            if (wantReadback)
            {
                const UINT rx = (width - 64u) / 2u;
                const UINT ry = (height - 64u) / 2u;
                const D3D12_BOX rbBox { rx, ry, 0u, rx + 64u, ry + 64u, 1u };

                D3D12_TEXTURE_COPY_LOCATION srcTexLoc {};
                srcTexLoc.pResource = slot.srcCopy.Get();
                srcTexLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                D3D12_TEXTURE_COPY_LOCATION dstTexLoc {};
                dstTexLoc.pResource = nrFinal;
                dstTexLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;

                D3D12_TEXTURE_COPY_LOCATION rbSrcLoc {};
                rbSrcLoc.pResource = slot.rbSrc.Get();
                rbSrcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                rbSrcLoc.PlacedFootprint.Footprint = { format, 64u, 64u, 1u, 256u };

                D3D12_TEXTURE_COPY_LOCATION rbDstLoc {};
                rbDstLoc.pResource = slot.rbDst.Get();
                rbDstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                rbDstLoc.PlacedFootprint.Footprint = { format, 64u, 64u, 1u, 256u };

                slot.postList->CopyTextureRegion(&rbSrcLoc, 0u, 0u, 0u, &srcTexLoc, &rbBox);
                slot.postList->CopyTextureRegion(&rbDstLoc, 0u, 0u, 0u, &dstTexLoc, &rbBox);
                slot.rbPending = true;
            }

            nrb::input_barrier(slot.postList.Get(), targetBb, D3D12_RESOURCE_STATE_COPY_DEST,
                               D3D12_RESOURCE_STATE_PRESENT);
            nrb::input_barrier(slot.postList.Get(), nrFinal, D3D12_RESOURCE_STATE_COPY_SOURCE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            if (splitCompare || wantReadback)
                nrb::input_barrier(slot.postList.Get(), slot.srcCopy.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        else
        {
            D3D12_RENDER_TARGET_VIEW_DESC rtvDesc {};
            rtvDesc.Format = format;
            rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            const auto rtvH = rtvHeap->GetCPUDescriptorHandleForHeapStart();
            dev->CreateRenderTargetView(targetBb, &rtvDesc, rtvH);

            nrb::input_barrier(slot.postList.Get(), nrFinal, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            nrb::input_barrier(slot.postList.Get(), targetBb, D3D12_RESOURCE_STATE_PRESENT,
                               D3D12_RESOURCE_STATE_RENDER_TARGET);

            const D3D12_VIEWPORT vp { 0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f };
            const D3D12_RECT sc { 0, 0, LONG(width), LONG(height) };
            slot.postList->OMSetRenderTargets(1, &rtvH, FALSE, nullptr);
            slot.postList->RSSetViewports(1, &vp);
            slot.postList->RSSetScissorRects(1, &sc);
            slot.postList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D12DescriptorHeap* cHeaps[] = { slot.convHeap.Get() };
            slot.postList->SetDescriptorHeaps(1, cHeaps);
            slot.postList->SetGraphicsRootSignature(blitRoot.Get());
            auto gpuBlit = slot.convHeap->GetGPUDescriptorHandleForHeapStart();
            gpuBlit.ptr += SIZE_T(wantStab ? 3u : 1u) * inc;
            slot.postList->SetGraphicsRootDescriptorTable(0, gpuBlit);
            slot.postList->SetPipelineState(blitPso.Get());
            slot.postList->DrawInstanced(3, 1, 0, 0);

            nrb::input_barrier(slot.postList.Get(), targetBb, D3D12_RESOURCE_STATE_RENDER_TARGET,
                               D3D12_RESOURCE_STATE_PRESENT);
            nrb::input_barrier(slot.postList.Get(), nrFinal, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }

        if (FAILED(slot.postList->Close()))
            return false;

        ID3D12CommandList* postCmd = slot.postList.Get();
        nrQueue->ExecuteCommandLists(1, &postCmd);
        nrQueue->Signal(presSyncFence.Get(), ++presSyncVal);
        presentQueue->Wait(presSyncFence.Get(), presSyncVal);
        nrQueue->Signal(nrTailFence.Get(), ++nrTailVal);
        slot.tailValue = nrTailVal;

        ++totalNr;
        return true;
    }

    bool EnsureStage2Pipelines()
    {
        if (s2ScaleRoot && s2ScalePso && s2AlignRoot && s2AlignPso)
            return true;
        HMODULE compMod = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto compileFn = compMod ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compMod, "D3DCompile")) : nullptr;
        if (!compileFn)
            return false;

        auto makeCs = [&](const char* hlsl, const char* name, UINT numSrvs, UINT numUavs,
                          ComPtr<ID3D12RootSignature>& rootOut, ComPtr<ID3D12PipelineState>& psoOut) -> bool
        {
            ComPtr<ID3DBlob> csBlob, errBlob, rsBlob;
            if (FAILED(compileFn(hlsl, std::strlen(hlsl), name, nullptr, nullptr, "main", "cs_5_0",
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &csBlob, &errBlob)))
                return false;
            D3D12_DESCRIPTOR_RANGE ranges[2] = {
                { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, numSrvs, 0, 0, 0 },
                { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, numUavs, 0, 0, 0 },
            };
            D3D12_ROOT_PARAMETER p[3] {};
            for (int i = 0; i < 2; ++i)
            {
                p[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                p[i].DescriptorTable = { 1, &ranges[i] };
            }
            p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            p[2].Constants = { 0, 0, 10 };
            D3D12_ROOT_SIGNATURE_DESC rsd {};
            rsd.NumParameters = 3;
            rsd.pParameters = p;
            if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob)) ||
                FAILED(dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                                IID_PPV_ARGS(&rootOut))))
                return false;
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd {};
            pd.pRootSignature = rootOut.Get();
            pd.CS = { csBlob->GetBufferPointer(), csBlob->GetBufferSize() };
            return SUCCEEDED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&psoOut)));
        };

        return makeCs(kStage2ScaleHlsl, "Stage2Scale.hlsl", 2, 1, s2ScaleRoot, s2ScalePso) &&
               makeCs(kStage2AlignHlsl, "Stage2Align.hlsl", 2, 2, s2AlignRoot, s2AlignPso);
    }

    bool EnsureStage2Slots(bool needSplit, bool needGuideScale)
    {
        const uint32_t ow = outWidth ? outWidth : width;
        const uint32_t oh = outHeight ? outHeight : height;
        const RECT content = ContentRect();
        const auto contentW = uint32_t(content.right - content.left);
        const auto contentH = uint32_t(content.bottom - content.top);

        if (srAllocInW != width || srAllocInH != height || srAllocOutW != ow || srAllocOutH != oh ||
            srAllocFmt != nrWorkFormat || !srSlots[0].srOutTex ||
            srAllocContentW != contentW || srAllocContentH != contentH)
        {
            ReleaseStage2Resources();
            for (auto& s : srSlots)
            {
                s.srInTex = CreateTex2D(dev.Get(), width, height, nrWorkFormat,
                                        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                s.srOutTex = CreateTex2D(dev.Get(), contentW, contentH, nrWorkFormat,
                                         D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                D3D12_DESCRIPTOR_HEAP_DESC hd {};
                hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
                hd.NumDescriptors = 16; // [0..2]=scale/conv, [3..5]=split, [6..9]=align, [10]=blitSrv, [11..12]=inConv
                hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
                if (!s.srInTex || !s.srOutTex ||
                    FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.heap))) ||
                    FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.preAlloc))) ||
                    FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.preAlloc.Get(), nullptr,
                                                  IID_PPV_ARGS(&s.preList))) ||
                    FAILED(s.preList->Close()) ||
                    FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.postAlloc))) ||
                    FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.postAlloc.Get(), nullptr,
                                                  IID_PPV_ARGS(&s.postList))) ||
                    FAILED(s.postList->Close()))
                {
                    ReleaseStage2Resources();
                    return false;
                }
            }
            srAllocInW = width;
            srAllocInH = height;
            srAllocOutW = ow;
            srAllocOutH = oh;
            srAllocFmt = nrWorkFormat;
            srAllocContentW = contentW;
            srAllocContentH = contentH;
        }

        if (needGuideScale && !srSlots[0].alignedMv)
        {
            for (auto& s : srSlots)
            {
                s.alignedMv = CreateTex2D(dev.Get(), ow, oh, DXGI_FORMAT_R16G16_FLOAT,
                                          D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                          D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                s.alignedDepth = CreateTex2D(dev.Get(), ow, oh, DXGI_FORMAT_R32_FLOAT,
                                             D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                if (!s.alignedMv || !s.alignedDepth)
                {
                    ReleaseStage2Resources();
                    return false;
                }
            }
        }

        if (needSplit && !srSlots[0].srSplitTex)
        {
            for (auto& s : srSlots)
            {
                s.srSplitTex = CreateTex2D(dev.Get(), contentW, contentH, nrWorkFormat,
                                           D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                if (!s.srSplitTex)
                    return false;
            }
        }
        return true;
    }

    ovl::UpscalerKind DesiredUpscaler() const
    {
        const auto kind = static_cast<ovl::UpscalerKind>(std::clamp(panelCfg.upscalerMode, 0, 3));
        if (!reNativeFeed || kind == ovl::UpscalerKind::Off)
            return kind;
        const RECT content = ContentRect();
        const LONG contentWidth = content.right - content.left;
        const LONG contentHeight = content.bottom - content.top;
        const bool nativeAa = kind == ovl::UpscalerKind::XeSS && panelCfg.xessQuality == 7;
        if (contentWidth < LONG(width) || contentHeight < LONG(height) ||
            (!nativeAa && contentWidth == LONG(width) && contentHeight == LONG(height)))
            return ovl::UpscalerKind::Off;
        return kind;
    }

    void EnsureActiveUpscaler(ovl::UpscalerKind wantKind)
    {
        if (wantKind == activeUpscalerKind && (wantKind == ovl::UpscalerKind::Off || upscalerInitAttempted))
            return;

        ShutdownUpscaler();
        activeUpscalerKind = wantKind;
        if (wantKind == ovl::UpscalerKind::Off)
        {
            srStatusText = (outWidth != width || outHeight != height) ? "双线性缩放" : "关闭 (1:1 零额外开销)";
            return;
        }

        upscalerInitAttempted = true;
        auto cand = ovl::CreateUpscaler(wantKind);
        if (!cand)
        {
            srStatusText = "超分模块不可用";
            return;
        }
        ovl::UpscalerInitContext uctx {};
        uctx.adapter = selectedAdapter.Get();
        uctx.device = dev.Get();
        uctx.queue = presentQueue.Get();
        uctx.exeDir = exeDir;
        uctx.log = LogLine;
        if (cand->Initialize(uctx))
        {
            srStatusText = cand->StatusText();
            activeUpscaler = std::move(cand);
        }
        else
        {
            srStatusText = cand->StatusText();
            LogLine("WARN", "Stage2 upscaler [%s] init failed: %s (falling back to bilinear)",
                    ovl::UpscalerKindName(wantKind), srStatusText.c_str());
        }
    }

    bool RunStage2Upscale(const ovl::IntelNrOverlayIpc& snap, SharedImportSlot& impSlot, uint32_t slotIdx,
                          ID3D12Resource* nrColorIn, ID3D12Resource* nrRawIn, ID3D12Resource* targetBb,
                          ID3D12Resource*& outFgMv, ID3D12Resource*& outFgDepth,
                          uint32_t& outFgGuideW, uint32_t& outFgGuideH,
                          ovl::UpscalerKind upscaler, bool needGuideScale)
    {
        const RECT content = ContentRect();
        const uint32_t ow = uint32_t(content.right - content.left);
        const uint32_t oh = uint32_t(content.bottom - content.top);
        const bool letterbox = ow != outWidth || oh != outHeight;
        const bool alignGuides = needGuideScale && letterbox;
        const bool splitCompare = (snap.flags & ovl::OVL_FLAG_SPLIT_COMPARE) != 0 && ow >= 64;

        if (!EnsureStage2Pipelines() || !EnsureStage2Slots(splitCompare, alignGuides))
            return false;

        EnsureActiveUpscaler(upscaler);

        auto& s = srSlots[slotIdx];
        const UINT inc = dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto makeSrv = [&](UINT idx, ID3D12Resource* r, DXGI_FORMAT f)
        {
            auto h = s.heap->GetCPUDescriptorHandleForHeapStart();
            h.ptr += SIZE_T(idx) * inc;
            D3D12_SHADER_RESOURCE_VIEW_DESC d {};
            d.Format = f;
            d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            d.Texture2D.MipLevels = 1;
            dev->CreateShaderResourceView(r, &d, h);
        };
        auto makeUav = [&](UINT idx, ID3D12Resource* r, DXGI_FORMAT f)
        {
            auto h = s.heap->GetCPUDescriptorHandleForHeapStart();
            h.ptr += SIZE_T(idx) * inc;
            D3D12_UNORDERED_ACCESS_VIEW_DESC d {};
            d.Format = f;
            d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            dev->CreateUnorderedAccessView(r, nullptr, &d, h);
        };

        if (FAILED(s.preAlloc->Reset()) || FAILED(s.preList->Reset(s.preAlloc.Get(), nullptr)))
            return false;

        ID3D12Resource* colorIn = nrColorIn;
        ID3D12Resource* rawIn = nrRawIn;
        const bool readReColorDirectly = reNativeFeed && !colorIn && directUavWork && !splitCompare &&
                                        upscaler != ovl::UpscalerKind::IntelVsr;
        if (readReColorDirectly)
        {
            colorIn = impSlot.color.Get();
            nrb::input_barrier(s.preList.Get(), colorIn, D3D12_RESOURCE_STATE_COMMON,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        else if (!colorIn)
        {
            if (directUavWork)
            {
                nrb::input_barrier(s.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_COMMON,
                                   D3D12_RESOURCE_STATE_COPY_SOURCE);
                nrb::input_barrier(s.preList.Get(), s.srInTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_COPY_DEST);
                s.preList->CopyResource(s.srInTex.Get(), impSlot.color.Get());
                nrb::input_barrier(s.preList.Get(), s.srInTex.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                nrb::input_barrier(s.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                                   D3D12_RESOURCE_STATE_COMMON);
            }
            else
            {
                nrb::input_barrier(s.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_COMMON,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                nrb::input_barrier(s.preList.Get(), s.srInTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                makeSrv(11u, impSlot.color.Get(), format);
                makeUav(12u, s.srInTex.Get(), nrWorkFormat);
                ID3D12DescriptorHeap* heaps[] = { s.heap.Get() };
                s.preList->SetDescriptorHeaps(1, heaps);
                s.preList->SetComputeRootSignature(convRoot.Get());
                auto g = s.heap->GetGPUDescriptorHandleForHeapStart();
                g.ptr += 11ull * inc;
                s.preList->SetComputeRootDescriptorTable(0, g);
                g.ptr += inc;
                s.preList->SetComputeRootDescriptorTable(1, g);
                const uint32_t cc[4] = { width, height, 0u, 0u };
                s.preList->SetComputeRoot32BitConstants(2, 4, cc, 0);
                s.preList->SetPipelineState(convCsPso.Get());
                s.preList->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
                nrb::input_barrier(s.preList.Get(), s.srInTex.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                                   D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                nrb::input_barrier(s.preList.Get(), impSlot.color.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                   D3D12_RESOURCE_STATE_COMMON);
            }
            colorIn = s.srInTex.Get();
            rawIn = s.srInTex.Get();
        }
        if (!rawIn)
            rawIn = colorIn;

        const bool isHdrPq = (snap.flags & ovl::OVL_FLAG_HDR_PQ) != 0;
        const bool isHdrScRgb = (snap.flags & ovl::OVL_FLAG_HDR_SCRGB) != 0;
        const bool depthInv = (snap.flags & ovl::OVL_FLAG_DEPTH_INVERTED) != 0;
        const bool hasMv = (snap.flags & ovl::OVL_FLAG_HAS_MV) != 0;
        const bool hasDepth = (snap.flags & ovl::OVL_FLAG_HAS_DEPTH) != 0;

        nrb::input_barrier(s.preList.Get(), s.srOutTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                           D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        bool srOk = false;
        if (activeUpscaler)
        {
            const ovl::UpscalerOptions srOpts = panelCfg.BuildUpscalerOptions();
            const bool cfgOk = activeUpscaler->EnsureConfigured(width, height, ow, oh, nrWorkFormat, isHdrPq,
                                                                isHdrScRgb, depthInv, srOpts);
            srStatusText = activeUpscaler->StatusText();
            if (cfgOk)
            {
                ovl::UpscaleParams up {};
                up.cmdList = s.preList.Get();
                up.queue = presentQueue.Get();
                up.colorIn = colorIn;
                up.mvIn = impSlot.presMv.Get();
                up.depthIn = impSlot.presDepth.Get();
                up.colorOut = s.srOutTex.Get();
                up.colorFormat = nrWorkFormat;
                up.inW = width;
                up.inH = height;
                up.outW = ow;
                up.outH = oh;
                up.mvScaleX = snap.mvScaleX;
                up.mvScaleY = snap.mvScaleY;
                if (snap.flags & ovl::OVL_FLAG_RE_NATIVE)
                {
                    up.jitterX = snap.jitterX;
                    up.jitterY = snap.jitterY;
                }
                up.frameTimeMs = snap.frameTimeMs;
                up.opts = srOpts;
                up.hasMv = hasMv;
                up.hasDepth = hasDepth;
                up.depthInverted = depthInv;
                up.hdrPq = isHdrPq;
                up.hdrScRgb = isHdrScRgb;
                up.resetHistory = (snap.flags & ovl::OVL_FLAG_RESET_HISTORY) != 0;
                up.frameId = snap.frameSeq;
                up.slotIndex = slotIdx;

                if (activeUpscaler->RequiresQueueExecution())
                {
                    // Cross-API upscaler (Intel VSR): execute prep list first, then run VPE on presentQueue
                    if (SUCCEEDED(s.preList->Close()))
                    {
                        ID3D12CommandList* prepCmd = s.preList.Get();
                        presentQueue->ExecuteCommandLists(1, &prepCmd);
                        srOk = activeUpscaler->Execute(up);
                        srStatusText = activeUpscaler->StatusText();
                    }
                    // Reopen preList ONLY if VSR failed and we need bilinear fallback
                    if (!srOk)
                    {
                        if (FAILED(s.preAlloc->Reset()) || FAILED(s.preList->Reset(s.preAlloc.Get(), nullptr)))
                            return false;
                    }
                }
                else
                {
                    srOk = activeUpscaler->Execute(up);
                    srStatusText = activeUpscaler->StatusText();
                }
            }
        }
        else if (activeUpscalerKind == ovl::UpscalerKind::Off)
        {
            srStatusText = (ow != width || oh != height) ? "双线性缩放" : "关闭 (1:1)";
        }

        srActiveNow = srOk;

        // Fallback / Bilinear scale if no active upscaler ran
        if (!srOk)
        {
            makeSrv(0u, colorIn, nrWorkFormat);
            makeSrv(1u, colorIn, nrWorkFormat);
            makeUav(2u, s.srOutTex.Get(), nrWorkFormat);
            ID3D12DescriptorHeap* heaps[] = { s.heap.Get() };
            s.preList->SetDescriptorHeaps(1, heaps);
            s.preList->SetComputeRootSignature(s2ScaleRoot.Get());
            auto g = s.heap->GetGPUDescriptorHandleForHeapStart();
            s.preList->SetComputeRootDescriptorTable(0, g);
            g.ptr += 2ull * inc;
            s.preList->SetComputeRootDescriptorTable(1, g);
            const uint32_t c[8] = { width, height, ow, oh, 0u, 0u, 0u, 0u };
            s.preList->SetComputeRoot32BitConstants(2, 8, c, 0);
            s.preList->SetPipelineState(s2ScalePso.Get());
            s.preList->Dispatch((ow + 7) / 8, (oh + 7) / 8, 1);
        }

        if (readReColorDirectly)
            nrb::input_barrier(s.preList.Get(), colorIn, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_COMMON);

        // Execute preList if it wasn't already executed for RequiresQueueExecution()
        if (!srOk || !activeUpscaler || !activeUpscaler->RequiresQueueExecution())
        {
            if (FAILED(s.preList->Close()))
                return false;
            ID3D12CommandList* preCmd = s.preList.Get();
            presentQueue->ExecuteCommandLists(1, &preCmd);
        }

        // Align XeFG guides only when the output includes black bars.
        if (FAILED(s.postAlloc->Reset()) || FAILED(s.postList->Reset(s.postAlloc.Get(), nullptr)))
            return false;

        nrb::input_barrier(s.postList.Get(), s.srOutTex.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                           D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

        if (alignGuides)
        {
            nrb::input_barrier(s.postList.Get(), s.alignedMv.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            nrb::input_barrier(s.postList.Get(), s.alignedDepth.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            makeSrv(6u, impSlot.presMv.Get(), DXGI_FORMAT_R16G16_FLOAT);
            makeSrv(7u, impSlot.presDepth.Get(), DXGI_FORMAT_R32_FLOAT);
            makeUav(8u, s.alignedMv.Get(), DXGI_FORMAT_R16G16_FLOAT);
            makeUav(9u, s.alignedDepth.Get(), DXGI_FORMAT_R32_FLOAT);
            ID3D12DescriptorHeap* heaps[] = { s.heap.Get() };
            s.postList->SetDescriptorHeaps(1, heaps);
            s.postList->SetComputeRootSignature(s2AlignRoot.Get());
            auto g = s.heap->GetGPUDescriptorHandleForHeapStart();
            g.ptr += 6ull * inc;
            s.postList->SetComputeRootDescriptorTable(0, g);
            g.ptr += 2ull * inc;
            s.postList->SetComputeRootDescriptorTable(1, g);
            const uint32_t ac[] = { width, height, outWidth, outHeight, hasMv ? 1u : 0u, hasDepth ? 1u : 0u,
                                    uint32_t(content.left), uint32_t(content.top), ow, oh };
            s.postList->SetComputeRoot32BitConstants(2, ARRAYSIZE(ac), ac, 0);
            s.postList->SetPipelineState(s2AlignPso.Get());
            s.postList->Dispatch((outWidth + 7) / 8, (outHeight + 7) / 8, 1);
            nrb::input_barrier(s.postList.Get(), s.alignedMv.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            nrb::input_barrier(s.postList.Get(), s.alignedDepth.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            outFgMv = s.alignedMv.Get();
            outFgDepth = s.alignedDepth.Get();
            outFgGuideW = outWidth;
            outFgGuideH = outHeight;
        }
        else
        {
            outFgMv = impSlot.presMv.Get();
            outFgDepth = impSlot.presDepth.Get();
            outFgGuideW = width;
            outFgGuideH = height;
        }

        ID3D12Resource* finalOut = s.srOutTex.Get();
        if (splitCompare && s.srSplitTex)
        {
            nrb::input_barrier(s.postList.Get(), s.srSplitTex.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            makeSrv(3u, rawIn, nrWorkFormat);
            makeSrv(4u, s.srOutTex.Get(), nrWorkFormat);
            makeUav(5u, s.srSplitTex.Get(), nrWorkFormat);
            ID3D12DescriptorHeap* heaps[] = { s.heap.Get() };
            s.postList->SetDescriptorHeaps(1, heaps);
            s.postList->SetComputeRootSignature(s2ScaleRoot.Get());
            auto g = s.heap->GetGPUDescriptorHandleForHeapStart();
            g.ptr += 3ull * inc;
            s.postList->SetComputeRootDescriptorTable(0, g);
            g.ptr += 2ull * inc;
            s.postList->SetComputeRootDescriptorTable(1, g);
            const uint32_t sc[8] = { width, height, ow, oh, 1u, 0u, 0u, 0u };
            s.postList->SetComputeRoot32BitConstants(2, 8, sc, 0);
            s.postList->SetPipelineState(s2ScalePso.Get());
            s.postList->Dispatch((ow + 7) / 8, (oh + 7) / 8, 1);
            nrb::input_barrier(s.postList.Get(), s.srSplitTex.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            finalOut = s.srSplitTex.Get();
        }

        if (directUavWork && !letterbox)
        {
            nrb::input_barrier(s.postList.Get(), finalOut, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_COPY_SOURCE);
            nrb::input_barrier(s.postList.Get(), targetBb, D3D12_RESOURCE_STATE_PRESENT,
                               D3D12_RESOURCE_STATE_COPY_DEST);
            s.postList->CopyResource(targetBb, finalOut);
            nrb::input_barrier(s.postList.Get(), targetBb, D3D12_RESOURCE_STATE_COPY_DEST,
                               D3D12_RESOURCE_STATE_PRESENT);
            nrb::input_barrier(s.postList.Get(), finalOut, D3D12_RESOURCE_STATE_COPY_SOURCE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        else
        {
            makeSrv(10u, finalOut, nrWorkFormat);
            D3D12_RENDER_TARGET_VIEW_DESC rtvDesc {};
            rtvDesc.Format = format;
            rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            const auto rtvH = rtvHeap->GetCPUDescriptorHandleForHeapStart();
            dev->CreateRenderTargetView(targetBb, &rtvDesc, rtvH);

            nrb::input_barrier(s.postList.Get(), finalOut, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
            nrb::input_barrier(s.postList.Get(), targetBb, D3D12_RESOURCE_STATE_PRESENT,
                               D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (letterbox)
            {
                constexpr float black[] = {0, 0, 0, 1};
                s.postList->ClearRenderTargetView(rtvH, black, 0, nullptr);
            }
            const D3D12_VIEWPORT vp { float(content.left), float(content.top), float(ow), float(oh), 0.0f, 1.0f };
            const D3D12_RECT sc = content;
            s.postList->OMSetRenderTargets(1, &rtvH, FALSE, nullptr);
            s.postList->RSSetViewports(1, &vp);
            s.postList->RSSetScissorRects(1, &sc);
            s.postList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D12DescriptorHeap* heaps[] = { s.heap.Get() };
            s.postList->SetDescriptorHeaps(1, heaps);
            s.postList->SetGraphicsRootSignature(blitRoot.Get());
            auto g = s.heap->GetGPUDescriptorHandleForHeapStart();
            g.ptr += 10ull * inc;
            s.postList->SetGraphicsRootDescriptorTable(0, g);
            s.postList->SetPipelineState(blitPso.Get());
            s.postList->DrawInstanced(3, 1, 0, 0);
            nrb::input_barrier(s.postList.Get(), targetBb, D3D12_RESOURCE_STATE_RENDER_TARGET,
                               D3D12_RESOURCE_STATE_PRESENT);
            nrb::input_barrier(s.postList.Get(), finalOut, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
                               D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }

        if (FAILED(s.postList->Close()))
            return false;
        ID3D12CommandList* postCmd = s.postList.Get();
        presentQueue->ExecuteCommandLists(1, &postCmd);
        return true;
    }

    static void CopyToBackBuffer(ID3D12GraphicsCommandList* list, ID3D12Resource* color, ID3D12Resource* backBuffer)
    {
        nrb::input_barrier(list, color, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        nrb::input_barrier(list, backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyResource(backBuffer, color);
        nrb::input_barrier(list, backBuffer, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
        nrb::input_barrier(list, color, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    }

    static void CopyGuide(ID3D12GraphicsCommandList* list, ID3D12Resource* source, D3D12_RESOURCE_STATES sourceState,
                          ID3D12Resource* target)
    {
        constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        nrb::input_barrier(list, source, sourceState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        nrb::input_barrier(list, target, read, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyResource(target, source);
        nrb::input_barrier(list, target, D3D12_RESOURCE_STATE_COPY_DEST, read);
        nrb::input_barrier(list, source, D3D12_RESOURCE_STATE_COPY_SOURCE, sourceState);
    }

    bool ClearGuide(ID3D12GraphicsCommandList* list, ID3D12Resource* texture, UINT index, float value)
    {
        constexpr auto type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        const auto inc = dev->GetDescriptorHandleIncrementSize(type);
        if (!guideGpuHeap)
        {
            D3D12_DESCRIPTOR_HEAP_DESC desc {type, ovl::kOverlaySlots * 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            if (FAILED(dev->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&guideCpuHeap))))
                return false;
            desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(dev->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&guideGpuHeap))))
                return false;
            auto cpu = guideCpuHeap->GetCPUDescriptorHandleForHeapStart();
            auto gpuCpu = guideGpuHeap->GetCPUDescriptorHandleForHeapStart();
            for (auto& slot : sharedSlots)
            {
                for (auto* resource : {slot.presMv.Get(), slot.presDepth.Get()})
                {
                    D3D12_UNORDERED_ACCESS_VIEW_DESC view {};
                    view.Format = resource->GetDesc().Format;
                    view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                    dev->CreateUnorderedAccessView(resource, nullptr, &view, cpu);
                    dev->CopyDescriptorsSimple(1, gpuCpu, cpu, type);
                    cpu.ptr += inc;
                    gpuCpu.ptr += inc;
                }
            }
        }
        auto cpu = guideCpuHeap->GetCPUDescriptorHandleForHeapStart();
        auto gpu = guideGpuHeap->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += SIZE_T(inc) * index;
        gpu.ptr += UINT64(inc) * index;
        ID3D12DescriptorHeap* heaps[] = {guideGpuHeap.Get()};
        list->SetDescriptorHeaps(1, heaps);
        constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        nrb::input_barrier(list, texture, read, uav);
        const float clear[4] = {value, 0, 0, 0};
        list->ClearUnorderedAccessViewFloat(gpu, cpu, texture, clear, 0, nullptr);
        nrb::input_barrier(list, texture, uav, read);
        return true;
    }

    bool RecordGuidance(ovl::IntelNrOverlayIpc& snap, SharedImportSlot& slot, optihost::Frame& guidance,
                        bool menuRepaint, bool& flowRecorded)
    {
        auto* list = slot.cmdList.Get();
        const bool sourceHasMv = slot.mv && (snap.flags & ovl::OVL_FLAG_HAS_MV);
        const bool realDepth = slot.depth && (snap.flags & ovl::OVL_FLAG_HAS_DEPTH) &&
                               !(snap.flags & ovl::OVL_FLAG_FLAT_DEPTH);
        const int mode = (snap.flags & ovl::OVL_FLAG_RE_NATIVE) ? 2 : panelCfg.opticalFlowMode;
        const bool missingReShadeMv = mode == 2 && !reNativeFeed && !externalCapture && !sourceHasMv;
        const bool wantAmd = mode == 1 || (mode == 0 && !sourceHasMv) || missingReShadeMv;
        bool useAmd = false;
        if (!wantAmd)
        {
            amdFlow.reset();
            amdFlowAttempted = false;
            amdFrameSeq = 0;
        }
        else if (!menuRepaint)
        {
            if (!amdFlowAttempted)
            {
                amdFlowAttempted = true;
                amdFlow = optihost::CreateAsyncGuidanceModule(ovl::kOverlaySlots);
                const optihost::ModuleContext ctx {selectedAdapter.Get(), dev.Get(), presentQueue.Get(),
                                                   dev->GetAdapterLuid(), width, height, CaptureLog};
                if (!amdFlow->Initialize(ctx))
                    amdFlow.reset();
            }
            if (amdFlow)
            {
                guidance.frameId = snap.frameSeq;
                guidance.color = slot.color.Get();
                guidance.colorFormat = format;
                guidance.width = width;
                guidance.height = height;
                guidance.reset = (snap.flags & ovl::OVL_FLAG_RESET_HISTORY) != 0;
                guidance.hdrPq = (snap.flags & ovl::OVL_FLAG_HDR_PQ) != 0;
                guidance.hdrScRgb = (snap.flags & ovl::OVL_FLAG_HDR_SCRGB) != 0;
                guidance.depth = realDepth ? slot.depth.Get() : nullptr;
                guidance.depthInverted = (snap.flags & ovl::OVL_FLAG_DEPTH_INVERTED) != 0;
                flowRecorded = amdFlow->Record(list, guidance);
                if (flowRecorded)
                {
                    useAmd = true;
                    amdFrameSeq = snap.frameSeq;
                    CopyGuide(list, guidance.motionVectors, guidance.motionState, slot.presMv.Get());
                    if (!realDepth)
                    {
                        CopyGuide(list, guidance.depth, guidance.depthState, slot.presDepth.Get());
                        slot.flatDepth = false;
                    }
                    if (guidance.reset)
                        snap.flags |= ovl::OVL_FLAG_RESET_HISTORY;
                }
            }
        }
        else
        {
            useAmd = amdFrameSeq == uint64_t(snap.frameSeq);
        }

        const bool useSource = !wantAmd && mode != 3 && sourceHasMv;
        snap.flags &= ~ovl::OVL_FLAG_HAS_MV;
        if (useAmd)
        {
            slot.zeroMv = false;
            snap.flags &= ~(ovl::OVL_FLAG_FLIP_MV_X | ovl::OVL_FLAG_FLIP_MV_Y);
            snap.mvScaleX = snap.mvScaleY = 1.0f;
            snap.flags |= ovl::OVL_FLAG_HAS_MV;
        }
        else if (!wantAmd && mode != 3 && slot.mv)
        {
            // Keep the addon's zero-vector placeholder when only ReShade is selected.
            CopyGuide(list, slot.mv.Get(), D3D12_RESOURCE_STATE_COMMON, slot.presMv.Get());
            slot.zeroMv = false;
            if (useSource)
                snap.flags |= ovl::OVL_FLAG_HAS_MV;
        }
        else if (!slot.zeroMv)
        {
            if (!ClearGuide(list, slot.presMv.Get(), snap.slotIndex * 2, 0.0f))
                return false;
            slot.zeroMv = true;
        }

        if (slot.depth && (realDepth || !useAmd))
        {
            CopyGuide(list, slot.depth.Get(), D3D12_RESOURCE_STATE_COMMON, slot.presDepth.Get());
            slot.flatDepth = false;
        }
        else if (!realDepth)
        {
            if (!useAmd && !slot.flatDepth)
            {
                if (!ClearGuide(list, slot.presDepth.Get(), snap.slotIndex * 2 + 1, 0.5f))
                    return false;
                slot.flatDepth = true;
            }
            snap.flags |= ovl::OVL_FLAG_HAS_DEPTH | ovl::OVL_FLAG_FLAT_DEPTH;
        }
        const int source = useAmd ? 1 : (useSource ? 0 : 2);
        if (source != lastGuideSource)
            snap.flags |= ovl::OVL_FLAG_RESET_HISTORY;
        lastGuideSource = source;
        return true;
    }

    bool DrawPresentation(const ovl::IntelNrOverlayIpc& snap, uint32_t rawFlags, SharedImportSlot& impSlot,
                          ID3D12Resource* targetBb, bool nrOk, bool fgOk, bool fallbackCopy, bool& closeMenuLater,
                          bool redraw = false, bool canScreenshot = true, bool clearRedraw = false)
    {
        const uint32_t dispW = outWidth ? outWidth : width;
        const uint32_t dispH = outHeight ? outHeight : height;
        const bool wantFg = !redraw && (snap.flags & ovl::OVL_FLAG_ENABLE_FG) != 0;
        bool wantPanelDraw = false;
        if (panelOpen)
        {
            if (!EnsureImGuiDx12(format))
                return CheckHr("DrawPresentation/EnsureImGuiDx12", E_FAIL);
            ImGui_ImplDX12_NewFrame();
            ImGui_ImplWin32_NewFrame();
            // Keep layout and mouse coordinates in client pixels when DXGI stretches a smaller backbuffer.
            ImGuiIO& ui = ImGui::GetIO();
            const auto backbuffer = targetBb->GetDesc();
            ui.DisplayFramebufferScale = ImVec2(
                ui.DisplaySize.x > 0.0f ? float(backbuffer.Width) / ui.DisplaySize.x : 1.0f,
                ui.DisplaySize.y > 0.0f ? float(backbuffer.Height) / ui.DisplaySize.y : 1.0f);
            ImGui::NewFrame();

            ovl::PanelTelemetry tel {};
            tel.externalCapture = externalCapture;
            tel.obsCapture = bool(obs);
            const bool shotToast = screenshotToastUntil > GetTickCount64();
            tel.screenshotStatus = shotToast ? (screenshotStatus == ScreenshotWriter::Status::Saved ?
                                                 "PNG 已保存" : "截图保存失败") : nullptr;
            tel.width = width;
            tel.height = height;
            tel.outWidth = dispW;
            tel.outHeight = dispH;
            tel.rawFlags = rawFlags;
            tel.amdOpticalFlow = lastGuideSource == 1;
            tel.sourceOpticalFlow = lastGuideSource == 0;
            tel.maxFgInterp = maxFgInterp;
            tel.lastNrRc = lastNrRc;
            tel.lastFgResult = lastFgResult;
            tel.nrActive = nrOk;
            tel.srActive = srActiveNow;
            tel.srName = ovl::UpscalerKindName(activeUpscalerKind);
            tel.srStatus = srStatusText.c_str();
            tel.srProviders = activeUpscaler ? &activeUpscaler->Providers() : nullptr;
            tel.fgActive = fgOk;
            tel.xellReady = (llCtx != nullptr);
            tel.baseFps = curBaseFps;
            tel.outFps = curOutFps;
            tel.baseMs = curBaseMs;
            tel.outMs = curOutMs;
            tel.pipeMs = pipeMs;
            tel.refreshHz = refreshHz;
            // The panel temporarily pauses FG. Keep the last effective gameplay multiplier.
            tel.gameplayFgMult = panelCfg.enableFg ? gameplayFgMult : 1u;
            tel.suggestedGameFps = SuggestedGameFps(tel.gameplayFgMult);
            tel.nrMeanDiff = lastNrMeanDiff;
            tel.nrMaxDiff = lastNrMaxDiff;

            const auto layout = std::tuple(panelCfg.scaleToMonitor, panelCfg.detachedWindow, panelCfg.keepAspect,
                                           panelCfg.upscalerMode);
            const int previousRecording = recordHotkey;
            const auto uiRes = ovl::DrawUnifiedPanel(panelCfg, tel, savedToastUntil, recordHotkey);
            if (externalCapture && layout != std::tuple(panelCfg.scaleToMonitor, panelCfg.detachedWindow,
                                                         panelCfg.keepAspect, panelCfg.upscalerMode))
                captureReconfigure = true;
            ImGui::Render();
            if (uiRes.hotkeysChanged)
                SaveHotkeys();
            else if (previousRecording != recordHotkey)
            {
                if (recordHotkey >= 0 && panelPreservesGameFocus)
                {
                    panelPreservesGameFocus = false;
                    const LONG_PTR ex = GetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE);
                    SetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE, ex & ~WS_EX_NOACTIVATE);
                    FocusWindow(overlayHwnd);
                }
                UpdateHotkeyFocus();
            }
            if (uiRes.changed)
                panelDirty = true;
            if (uiRes.saveClicked)
                panelCfg.SaveIni(exeDir / L"intel_nr_overlay.ini");
            screenshotRequested |= uiRes.screenshot;
            if (uiRes.openScreenshots)
            {
                const auto directory = exeDir / L"screenshots";
                std::error_code ec;
                std::filesystem::create_directories(directory, ec);
                if (!ec)
                    ShellExecuteW(overlayHwnd, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            closeMenuLater = uiRes.closeRequested;
            wantPanelDraw = true;
        }

        const bool screenshotToast = screenshotToastUntil > GetTickCount64();
        const bool wantHud = ((snap.flags & ovl::OVL_FLAG_ENABLE_HUD) != 0 || screenshotToast) &&
                             hudPso && dispW >= 400 && dispH >= 100;
        const bool drawHud = (wantHud || wantPanelDraw || pointer.Active()) && rtvHeap;
        const bool takeScreenshot = canScreenshot && screenshotRequested &&
                                    screenshotWriter.CurrentStatus() != ScreenshotWriter::Status::Busy;
        if (drawHud || fallbackCopy || externalCapture || redraw || takeScreenshot)
        {
            if (!CheckHr("DrawPresentation/Reset HUD allocator", impSlot.hudAlloc->Reset()) ||
                !CheckHr("DrawPresentation/Reset HUD list", impSlot.hudList->Reset(impSlot.hudAlloc.Get(), nullptr)))
                return false;
            if (fallbackCopy)
                CopyToBackBuffer(impSlot.hudList.Get(), impSlot.color.Get(), targetBb);
            bool cacheRecorded = false;
            if (redraw)
            {
                if (!clearRedraw && !captureCache.CopyTo(impSlot.hudList.Get(), targetBb))
                {
                    impSlot.hudList->Close();
                    return CheckHr("DrawPresentation/Copy completed cache", E_FAIL);
                }
            }
            else if (externalCapture || panelOpen || pointer.Active())
            {
                cacheRecorded = captureCache.Store(dev.Get(), impSlot.hudList.Get(), targetBb);
                if (!cacheRecorded)
                {
                    impSlot.hudList->Close();
                    return CheckHr("DrawPresentation/Store completed cache", E_FAIL);
                }
            }
            ScreenshotWriter::Job screenshotJob;
            bool screenshotRecorded = false;
            if (takeScreenshot)
            {
                screenshotRequested = false;
                screenshotStatus = ScreenshotWriter::Status::Busy;
                screenshotToastUntil = 0;
                auto* raw = panelCfg.screenshotAB ? sharedSlots[snap.slotIndex % ovl::kOverlaySlots].color.Get() : nullptr;
                screenshotRecorded = screenshotWriter.Record(dev.Get(), impSlot.hudList.Get(), targetBb, raw,
                                                               exeDir / L"screenshots", screenshotJob);
            }
            if (drawHud || clearRedraw)
            {
                D3D12_RENDER_TARGET_VIEW_DESC hudRtvDesc {};
                hudRtvDesc.Format = format;
                hudRtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                auto hudRtvH = rtvHeap->GetCPUDescriptorHandleForHeapStart();
                hudRtvH.ptr += dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
                dev->CreateRenderTargetView(targetBb, &hudRtvDesc, hudRtvH);

                nrb::input_barrier(impSlot.hudList.Get(), targetBb, D3D12_RESOURCE_STATE_PRESENT,
                                   D3D12_RESOURCE_STATE_RENDER_TARGET);
                if (clearRedraw)
                {
                    constexpr float background[] = {0.025f, 0.03f, 0.04f, 1.0f};
                    impSlot.hudList->ClearRenderTargetView(hudRtvH, background, 0, nullptr);
                }

                if (wantHud)
                {
                    const uint32_t hudX = 12u, hudY = 12u, hudW = 376u, hudH = 66u;
                    uint32_t hudConsts[28] { hudX, hudY, hudW, hudH };
                    char lineBuf[3][33] {};
                    if (fgEnabledState && wantFg)
                        std::snprintf(lineBuf[0], 33, "FPS %5.1f  BASE %5.1f  %uX", curOutFps, curBaseFps,
                                      appliedFgInterp + 1);
                    else
                        std::snprintf(lineBuf[0], 33, "FPS %5.1f  BASE %5.1f  OFF", curOutFps, curBaseFps);
                    std::snprintf(lineBuf[1], 33, "FG  %5.2fMS  BASE %5.2fMS", curOutMs, curBaseMs);
                    const bool stabOn = (snap.flags & ovl::OVL_FLAG_ENABLE_STABILIZER) != 0;
                    const bool splitOn = (snap.flags & ovl::OVL_FLAG_SPLIT_COMPARE) != 0;
                    const char* srTag = srActiveNow
                                            ? (activeUpscalerKind == ovl::UpscalerKind::IntelVsr
                                                   ? "VSR"
                                                   : (activeUpscalerKind == ovl::UpscalerKind::XeSS ? "XESS" : "FSR4"))
                                            : ((dispW != width || dispH != height) ? "SCL" : nullptr);
                    if (srTag)
                        std::snprintf(lineBuf[2], 33, "NR %s  SR %-4s%s", nrOk ? "ON " : "OFF", srTag,
                                      splitOn ? " SPLIT" : "");
                    else if (stabOn)
                        std::snprintf(lineBuf[2], 33, "NR %s  STAB %.2f%s", nrOk ? "ON " : "OFF",
                                      std::clamp(snap.stabAlpha > 0.0f ? snap.stabAlpha : 0.80f, 0.0f, 0.95f),
                                      splitOn ? " SPLIT" : "");
                    else
                        std::snprintf(lineBuf[2], 33, "NR %s  STAB OFF%s", nrOk ? "ON " : "OFF", splitOn ? "  SPLIT" : "");
                    if (screenshotToast)
                    {
                        if (!(snap.flags & ovl::OVL_FLAG_ENABLE_HUD))
                            lineBuf[0][0] = lineBuf[1][0] = '\0';
                        std::snprintf(lineBuf[2], 33, "%s", screenshotStatus == ScreenshotWriter::Status::Saved ?
                                                               "PNG SAVED" : "PNG SAVE FAILED");
                    }

                    for (uint32_t l = 0; l < 3u; ++l)
                    {
                        const size_t len = std::strlen(lineBuf[l]);
                        for (size_t c = 0; c < len && c < 32u; ++c)
                        {
                            const uint32_t ch = static_cast<uint8_t>(lineBuf[l][c]);
                            hudConsts[4u + l * 8u + (c >> 2)] |= (ch << ((c & 3u) * 8u));
                        }
                    }

                    const D3D12_VIEWPORT hvp { float(hudX), float(hudY), float(hudW), float(hudH), 0.0f, 1.0f };
                    const D3D12_RECT hsc { LONG(hudX), LONG(hudY), LONG(hudX + hudW), LONG(hudY + hudH) };
                    impSlot.hudList->OMSetRenderTargets(1, &hudRtvH, FALSE, nullptr);
                    impSlot.hudList->RSSetViewports(1, &hvp);
                    impSlot.hudList->RSSetScissorRects(1, &hsc);
                    impSlot.hudList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                    impSlot.hudList->SetGraphicsRootSignature(hudRoot.Get());
                    impSlot.hudList->SetGraphicsRoot32BitConstants(0, 28, hudConsts, 0);
                    impSlot.hudList->SetPipelineState(hudPso.Get());
                    impSlot.hudList->DrawInstanced(3, 1, 0, 0);
                }

                PresenterCursor::DrawError cursorError;
                bool firstCursorDraw = false;
                if (pointer.Active() && !pointer.Draw(dev.Get(), impSlot.hudList.Get(), targetBb, format, hudRtvH,
                    UINT(&impSlot - sharedSlots), GetSystemD3DCompile(), cursorError, firstCursorDraw))
                {
                    pointer.Stop();
                    cursorFault = true;
                    LogLine("ERR", "Mapped cursor suspended gen=%u fmt=%u: %s HRESULT=0x%08X", openGen,
                            unsigned(format), cursorError.step ? cursorError.step : "Draw", unsigned(cursorError.hr));
                }
                if (firstCursorDraw)
                    LogLine("INFO", "Mapped cursor draw recorded gen=%u format=%u", openGen, unsigned(format));
                if (wantPanelDraw)
                {
                    const D3D12_VIEWPORT fvp { 0.0f, 0.0f, float(dispW), float(dispH), 0.0f, 1.0f };
                    const D3D12_RECT fsc { 0, 0, LONG(dispW), LONG(dispH) };
                    impSlot.hudList->OMSetRenderTargets(1, &hudRtvH, FALSE, nullptr);
                    impSlot.hudList->RSSetViewports(1, &fvp);
                    impSlot.hudList->RSSetScissorRects(1, &fsc);
                    ID3D12DescriptorHeap* heaps[] = { imguiSrvHeap.Get() };
                    impSlot.hudList->SetDescriptorHeaps(1, heaps);
                    ImDrawData* panel = ImGui::GetDrawData();
                    ImGui_ImplDX12_RenderDrawData(panel, impSlot.hudList.Get());
                    if (firstPanelDraw && panel->CmdListsCount > 0)
                    {
                        firstPanelDraw = false;
                        LogLine("INFO", "Panel draw recorded client=%.0fx%.0f framebuffer=%.0fx%.0f",
                                panel->DisplaySize.x, panel->DisplaySize.y,
                                panel->DisplaySize.x * panel->FramebufferScale.x,
                                panel->DisplaySize.y * panel->FramebufferScale.y);
                    }
                }

                nrb::input_barrier(impSlot.hudList.Get(), targetBb, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                   D3D12_RESOURCE_STATE_PRESENT);
            }
            if (!CheckHr("DrawPresentation/Close HUD list", impSlot.hudList->Close()))
                return false;
            ID3D12CommandList* hudCmd = impSlot.hudList.Get();
            presentQueue->ExecuteCommandLists(1, &hudCmd);
            if (screenshotRecorded)
                screenshotWriter.Submit(presentQueue.Get(), std::move(screenshotJob));
            if (cacheRecorded)
                cachedFrameValue = presSyncVal + 1;
        }

        return true;
    }

    bool ProcessFrame(const ovl::IntelNrOverlayIpc& rawSnap, bool isMenuRepaint = false)
    {
        SeedPanelConfig(rawSnap);
        ovl::IntelNrOverlayIpc snap = rawSnap;
        panelCfg.ApplyToSnapshot(snap, panelOpen);

        const uint64_t seq = static_cast<uint64_t>(snap.frameSeq);
        const uint32_t slotIdx = snap.slotIndex % ovl::kOverlaySlots;
        const bool depthInv = (snap.flags & ovl::OVL_FLAG_DEPTH_INVERTED) != 0;
        const bool wantFg = (snap.flags & ovl::OVL_FLAG_ENABLE_FG) != 0 && !(externalCapture && isMenuRepaint);

        if (!EnsureGeneration(snap.resourceGen, snap.width, snap.height, static_cast<DXGI_FORMAT>(snap.dxgiFormat),
                              depthInv, wantFg))
            return CheckHr("ProcessFrame/EnsureGeneration", E_FAIL);

        if (!wantFg && !StopFrameGeneration())
            return false;
        if (wantFg && fgCtx && !fgEnabledState &&
            !CheckHr("XeFG/drain before enabling", WaitFenceCpu(presSyncFence.Get(), presSyncVal)))
            return false;

        auto& impSlot = sharedSlots[slotIdx];
        const UINT bbIdx = swapChain->GetCurrentBackBufferIndex();
        ComPtr<ID3D12Resource> targetBb;
        if (!CheckHr("ProcessFrame/GetBuffer", swapChain->GetBuffer(bbIdx, IID_PPV_ARGS(&targetBb))))
            return false;
        if (!targetBb)
            return CheckHr("ProcessFrame/null backbuffer", E_POINTER);

        const float limit = isMenuRepaint ? 0.0f : BaseFpsLimit();
        const bool xeLlPaces = ApplyXeLl(WantXeLlActive(wantFg, limit), limit);
        const uint32_t presId = ((wantFg && fgCtx) || xeLlPaces || (appliedXeLl && llCtx))
            ? (++fgFrameCounter) : 0u;
        if (xeLlPaces && !isMenuRepaint)
            xell.SleepFrame(llCtx, presId);
        if (!isMenuRepaint && limit > 0)
            lastPacedSubmit = Clock::now();
        if (panelOpen && !externalCapture)
            UpdateDisplayRefresh();
        if (llCtx && xell.AddMarkerData && presId > 0)
        {
            xell.AddMarkerData(llCtx, presId, XELL_SIMULATION_START);
            xell.AddMarkerData(llCtx, presId, XELL_SIMULATION_END);
            xell.AddMarkerData(llCtx, presId, XELL_RENDERSUBMIT_START);
        }

        // Ensure this slot's command allocators are no longer in flight on presentQueue before Reset()
        if (impSlot.lastPresVal &&
            !CheckHr("ProcessFrame/retire slot", WaitFenceCpu(presSyncFence.Get(), impSlot.lastPresVal)))
            return false;

        const auto pipeStart = Clock::now();
        // Wait on gameQueue finishing sharedColor/sharedMv/sharedDepth
        if (!CheckHr("ProcessFrame/Wait(producer fence)", presentQueue->Wait(sharedGameDoneFence.Get(), seq)))
            return false;

        if (!CheckHr("ProcessFrame/Reset guide allocator", impSlot.cmdAlloc->Reset()) ||
            !CheckHr("ProcessFrame/Reset guide list", impSlot.cmdList->Reset(impSlot.cmdAlloc.Get(), nullptr)))
            return false;

        optihost::Frame guidance {};
        bool flowRecorded = false;
        if (!RecordGuidance(snap, impSlot, guidance, isMenuRepaint, flowRecorded))
        {
            impSlot.cmdList->Close();
            return CheckHr("ProcessFrame/RecordGuidance", E_FAIL);
        }

        const uint32_t dispW = outWidth ? outWidth : width;
        const uint32_t dispH = outHeight ? outHeight : height;
        const auto upscaler = DesiredUpscaler();
        const bool scaled = dispW != width || dispH != height;
        const bool needStage2 = scaled || upscaler != ovl::UpscalerKind::Off;

        const bool wantNr = (snap.flags & ovl::OVL_FLAG_ENABLE_NR) != 0;
        if (!wantNr && !needStage2)
            CopyToBackBuffer(impSlot.cmdList.Get(), impSlot.color.Get(), targetBb.Get());

        if (!CheckHr("ProcessFrame/Close guide list", impSlot.cmdList->Close()))
            return false;

        ID3D12CommandList* guideCmd = impSlot.cmdList.Get();
        presentQueue->ExecuteCommandLists(1, &guideCmd);
        if (flowRecorded)
        {
            if (!CheckHr("ProcessFrame/Signal optical flow", presentQueue->Signal(presSyncFence.Get(), ++presSyncVal)))
                return false;
            if (!amdFlow->Complete(guidance, presSyncFence.Get(), presSyncVal))
                return CheckHr("ProcessFrame/Complete optical flow", E_FAIL);
        }

        bool fallbackCopy = false;
        bool nrOk = false;
        ID3D12Resource* fgMvRes = impSlot.presMv.Get();
        ID3D12Resource* fgDepthRes = impSlot.presDepth.Get();
        uint32_t fgGuideW = width, fgGuideH = height;
        bool stage2UsedNrSlot = false;
        size_t stage2NrSlotIdx = 0;

        if (!needStage2)
        {
            // Cleanly release Stage 2 upscaler if user switched back to Off/1:1
            if (activeUpscaler || activeUpscalerKind != ovl::UpscalerKind::Off)
                ShutdownUpscaler();
            srActiveNow = false;

            if (wantNr)
            {
                nrOk = RunNr(snap, impSlot, targetBb.Get(), seq);
                fallbackCopy = !nrOk;
            }
        }
        else
        {
            // Decoupled 3-stage pipeline: Stage 1 (NR at inW x inH) -> Stage 2 (Upscaler inW x inH -> dispW x dispH) -> Stage 3 (XeFG at dispW x dispH)
            ID3D12Resource* nrColorOut = nullptr;
            ID3D12Resource* nrRawOut = nullptr;
            if (wantNr)
            {
                nrOk = RunNr(snap, impSlot, nullptr, seq, &nrColorOut, &nrRawOut, &stage2NrSlotIdx);
                stage2UsedNrSlot = nrOk;
            }
            if (!RunStage2Upscale(snap, impSlot, slotIdx, nrOk ? nrColorOut : nullptr, nrOk ? nrRawOut : nullptr,
                                  targetBb.Get(), fgMvRes, fgDepthRes, fgGuideW, fgGuideH, upscaler,
                                  wantFg && fgCtx && scaled))
            {
                fallbackCopy = dispW == width && dispH == height;
                if (externalCapture && !fallbackCopy)
                    return CheckHr("ProcessFrame/RunStage2Upscale", E_FAIL);
            }
        }
        nrActiveNow = nrOk;
        if (llCtx && xell.AddMarkerData && presId > 0)
            xell.AddMarkerData(llCtx, presId, XELL_RENDERSUBMIT_END);

        // Ensure NR/SR wait before XeFG Present
        bool fgOk = false;
        if (wantFg && fgCtx)
        {
            const uint32_t targetInterp = std::clamp(snap.fgInterpCount, 1u, std::max(1u, maxFgInterp));
            if (xefg.SetNumInterpolatedFrames && appliedFgInterp != targetInterp)
            {
                if (xefg.SetNumInterpolatedFrames(fgCtx, targetInterp) == XEFG_SWAPCHAIN_RESULT_SUCCESS)
                    appliedFgInterp = targetInterp;
            }

            xefg_swapchain_frame_constant_data_t fc {};
            const DirectX::XMMATRIX idMat = DirectX::XMMatrixIdentity();
            std::memcpy(fc.viewMatrix, idMat.r, sizeof(fc.viewMatrix));
            const float zNear = depthInv ? 1000.0f : 0.1f;
            const float zFar = depthInv ? 0.1f : 1000.0f;
            const DirectX::XMMATRIX projMat =
                DirectX::XMMatrixPerspectiveFovLH(1.0471976f, float(dispW) / float(dispH), zNear, zFar);
            std::memcpy(fc.projectionMatrix, projMat.r, sizeof(fc.projectionMatrix));
            fc.motionVectorScaleX = (std::isfinite(snap.mvScaleX) && snap.mvScaleX != 0.0f) ? snap.mvScaleX : 1.0f;
            fc.motionVectorScaleY = (std::isfinite(snap.mvScaleY) && snap.mvScaleY != 0.0f) ? snap.mvScaleY : 1.0f;
            if (snap.flags & ovl::OVL_FLAG_RE_NATIVE)
            {
                fc.jitterOffsetX = snap.jitterX;
                fc.jitterOffsetY = snap.jitterY;
            }
            fc.resetHistory = (!fgEnabledState || (snap.flags & ovl::OVL_FLAG_RESET_HISTORY)) ? 1u : 0u;
            fc.frameRenderTime = snap.frameTimeMs > 0.0f ? snap.frameTimeMs : 16.6667f;

            xefg_swapchain_d3d12_resource_data_t mvData {};
            mvData.type = XEFG_SWAPCHAIN_RES_MOTION_VECTOR;
            mvData.validity = XEFG_SWAPCHAIN_RV_UNTIL_NEXT_PRESENT;
            mvData.resourceSize = {fgGuideW, fgGuideH};
            mvData.pResource = fgMvRes;
            mvData.incomingState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

            xefg_swapchain_d3d12_resource_data_t depthData {};
            depthData.type = XEFG_SWAPCHAIN_RES_DEPTH;
            depthData.validity = XEFG_SWAPCHAIN_RV_UNTIL_NEXT_PRESENT;
            depthData.resourceSize = mvData.resourceSize;
            depthData.pResource = fgDepthRes;
            depthData.incomingState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

            const auto rMv = xefg.TagFrameResource(fgCtx, nullptr, presId, &mvData);
            const auto rDepth = xefg.TagFrameResource(fgCtx, nullptr, presId, &depthData);
            const auto rConst = xefg.TagFrameConstants(fgCtx, presId, &fc);
            const auto rId = xefg.SetPresentId(fgCtx, presId);

            if (rMv == XEFG_SWAPCHAIN_RESULT_SUCCESS && rDepth == XEFG_SWAPCHAIN_RESULT_SUCCESS &&
                rConst == XEFG_SWAPCHAIN_RESULT_SUCCESS && rId == XEFG_SWAPCHAIN_RESULT_SUCCESS)
            {
                if (presId >= 3 && !fgEnabledState)
                {
                    const auto rEn = xefg.SetEnabled(fgCtx, 1);
                    lastFgResult = static_cast<int32_t>(rEn);
                    if (rEn == XEFG_SWAPCHAIN_RESULT_SUCCESS)
                    {
                        fgEnabledState = true;
                        fgEnableErrCount = 0;
                        LogLine("INFO", "XeFG SetEnabled(1) succeeded (%ux%u, %uX, guides=%ux%u)",
                                dispW, dispH, appliedFgInterp + 1, fgGuideW, fgGuideH);
                    }
                    else
                    {
                        ++fgEnableErrCount;
                        if (fgEnableErrCount == 1 || (fgEnableErrCount % 120) == 0)
                            LogLine("ERR", "XeFG SetEnabled(1) failed res=%d (count=%u)", int(rEn), fgEnableErrCount);
                    }
                }
                fgOk = fgEnabledState;
            }
            else
            {
                lastFgResult = static_cast<int32_t>(rConst != 0 ? rConst : (rMv != 0 ? rMv : rDepth));
            }
        }
        panelDirty = false;
        bool closeMenuLater = false;
        if (!DrawPresentation(snap, rawSnap.flags, impSlot, targetBb.Get(), nrOk, fgOk, fallbackCopy,
                              closeMenuLater, false, !isMenuRepaint || externalCapture))
            return CheckHr("ProcessFrame/DrawPresentation", E_FAIL);
        if (wgc && FAILED(wgc->MarkConsumed(presentQueue.Get(), impSlot.captureSlot)))
            return false;

        if (llCtx && xell.AddMarkerData && presId > 0)
            xell.AddMarkerData(llCtx, presId, XELL_PRESENT_START);
        const UINT presentFlags = swapChainAllowTearing && !fgEnabledState ? DXGI_PRESENT_ALLOW_TEARING : 0;
        const HRESULT hrPres = swapChain->Present(0, presentFlags);
        const auto pipeEnd = Clock::now();
        if (llCtx && xell.AddMarkerData && presId > 0)
            xell.AddMarkerData(llCtx, presId, XELL_PRESENT_END);
        if (closeMenuLater)
            SetPanelOpen(false);
        if (presSyncFence)
        {
            if (!CheckHr("ProcessFrame/Signal presentation fence", presentQueue->Signal(presSyncFence.Get(), ++presSyncVal)))
                return false;
            impSlot.lastPresVal = presSyncVal;
            if (stage2UsedNrSlot)
                nrSlots[stage2NrSlotIdx].stage2PresVal = presSyncVal;
        }
        if (FAILED(hrPres))
        {
            LogLine("ERR", "swapChain->Present failed hr=0x%08X", unsigned(hrPres));
            SetStatus("Present failed");
            return false;
        }

        uint32_t presMult = 1u;
        if (fgOk && xefg.GetLastPresentStatus)
        {
            xefg_swapchain_present_status_t pst {};
            if (xefg.GetLastPresentStatus(fgCtx, &pst) == XEFG_SWAPCHAIN_RESULT_SUCCESS)
            {
                lastFgResult = static_cast<int32_t>(pst.frameGenResult);
                fgOk = pst.isFrameGenEnabled != 0 && pst.frameGenResult >= 0;
                if (fgOk)
                {
                    presMult = std::max<uint32_t>(1, pst.framesPresented);
                    totalFg += presMult;
                }
            }
        }
        fgActiveNow = fgOk;
        lastPresMult = presMult;

        if (!isMenuRepaint)
        {
            if (!panelOpen && !closeMenuLater)
            {
                gameplayFgMult = fgOk ? std::clamp(appliedFgInterp + 1, 2u, 4u) : 1u;
                if (pipeWarmup < 8)
                    ++pipeWarmup;
                else
                {
                    const float ms = std::chrono::duration<float, std::milli>(pipeEnd - pipeStart).count();
                    pipeMs = pipeMs > 0 ? pipeMs + 0.12f * (ms - pipeMs) : ms;
                }
            }
            const auto nowTp = std::chrono::steady_clock::now();
            if (!haveFpsWindow)
            {
                fpsWindowStart = nowTp;
                haveFpsWindow = true;
                fpsWinBaseFrames = 0;
                fpsWinOutFrames = 0;
            }
            ++fpsWinBaseFrames;
            fpsWinOutFrames += presMult;
            const double winMs = std::chrono::duration<double, std::milli>(nowTp - fpsWindowStart).count();
            if (winMs >= 250.0)
            {
                curBaseFps = static_cast<float>(double(fpsWinBaseFrames) * 1000.0 / winMs);
                curOutFps = static_cast<float>(double(fpsWinOutFrames) * 1000.0 / winMs);
                curBaseMs = curBaseFps > 0.01f ? (1000.0f / curBaseFps) : 0.0f;
                curOutMs = curOutFps > 0.01f ? (1000.0f / curOutFps) : 0.0f;
                fpsWindowStart = nowTp;
                fpsWinBaseFrames = 0;
                fpsWinOutFrames = 0;
            }
            else if (curBaseFps <= 0.01f && snap.frameTimeMs > 0.1f)
            {
                curBaseMs = snap.frameTimeMs;
                curBaseFps = 1000.0f / snap.frameTimeMs;
                curOutFps = curBaseFps * float(presMult);
                curOutMs = curBaseMs / float(presMult);
            }

            // Release shared slot back to game
            if (sharedPresenterDoneFence)
            {
                sharedAck = PresenterAck(sharedAck, seq, reNativeFeed, limit > 0 || fgEnabledState);
                presentQueue->Signal(sharedPresenterDoneFence.Get(), sharedAck);
            }

            ++totalPresented;
            if (reNativeFeed && (rawSnap.flags & ovl::OVL_FLAG_RESET_HISTORY))
                ++reResetCount;
            if (reDiagnosticStart == Clock::time_point{})
                reDiagnosticStart = nowTp;
            if (nowTp - reDiagnosticStart >= std::chrono::seconds(5))
            {
                const char* guide = lastGuideSource == 1 ? "AMD" : (lastGuideSource == 0 ? "SRC" : "ZERO");
                const char* sr = srActiveNow ? ovl::UpscalerKindName(activeUpscalerKind) : "OFF";
                if (reNativeFeed)
                {
                    const HWND foreground = GetForegroundWindow();
                    LogLine("INFO", "RE stats baseFps=%.1f outFps=%.1f visible=%d gameFocused=%d fgMatch=%d "
                            "nr=%d sr=%s fg=%d xell=%d tearing=%d resetCount=%u guide=%s",
                            curBaseFps, curOutFps, overlayVisible, GameHasFocus(foreground), foreground == overlayHwnd,
                            nrOk, sr, fgOk, appliedXeLl, presentFlags != 0, reResetCount, guide);
                }
                else
                    LogLine("INFO", "Stats baseFps=%.1f outFps=%.1f nr=%d sr=%s fg=%d guide=%s",
                            curBaseFps, curOutFps, nrOk, sr, fgOk, guide);
                reResetCount = 0;
                reDiagnosticStart = nowTp;
            }
        }
        hasPresented = true;
        std::snprintf(statusText, sizeof(statusText), "NR:%s(%s) | SR:%s | XeFG:%s(%uX) | %ux%u->%ux%u | frame %lld",
                      nrOk ? "ON" : (wantNr ? "WAIT" : "OFF"), snap.nrModel ? "Small" : "Full",
                      srActiveNow ? ovl::UpscalerKindName(activeUpscalerKind) : "OFF",
                      fgOk ? "ON" : (wantFg ? "WARMUP" : "OFF"), appliedFgInterp + 1, width, height, dispW, dispH,
                      totalPresented);
        return true;
    }

    bool StartWgc()
    {
        ReleaseSharedImports();
        if (obs)
            LogLine("CAP", "Switching portable OBS to WGC");
        obs.reset();
        wgc = std::make_unique<WindowCapture>();
        captureReset = true;
        if (!wgc->Start(gameHwnd, selectedAdapter.Get(), CaptureLog))
        {
            LogLine("ERR", "WGC initialization failed");
            return false;
        }
        LogLine("CAP", "WGC window capture initialized");
        return true;
    }

    bool StartCapture(bool preferObs)
    {
        if (!captureTracker.Initialize(gameHwnd))
            return CheckHr("StartCapture/track target HWND", HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE));
        if (preferObs)
        {
            LogLine("CAP", "Starting portable OBS");
            obs = optihost::CreateCaptureSource();
            const optihost::ModuleContext ctx {selectedAdapter.Get(), dev.Get(), presentQueue.Get(),
                                               dev->GetAdapterLuid(), 0, 0, CaptureLog};
            if (obs->Initialize(ctx, gameHwnd, true))
                return true;
            LogLine("CAP", "Portable OBS initialization failed; switching to WGC");
        }
        return StartWgc();
    }

    HRESULT CaptureContent(ovl::IntelNrOverlayIpc& snap)
    {
        const auto state = captureTracker.Update();
        if (state == optihost::SourceState::Closed)
            return E_ABORT;
        if (state == optihost::SourceState::Suspended)
            return S_FALSE;
        captureReset |= captureTracker.TakeReset();
        const UINT64 seq = captureSeq + 1;
        const UINT slotIdx = UINT(captureSeq % ovl::kOverlaySlots);
        auto& slot = sharedSlots[slotIdx];
        const UINT64 completed = presSyncFence->GetCompletedValue();
        if (completed == UINT64_MAX)
        {
            CheckHr("CaptureContent/presentation fence", DXGI_ERROR_DEVICE_REMOVED);
            return DXGI_ERROR_DEVICE_REMOVED;
        }
        if (slot.lastPresVal && completed < slot.lastPresVal)
            return S_FALSE;

        WindowCapture::Frame windowFrame;
        optihost::CapturedFrame obsFrame;
        UINT w, h;
        DXGI_FORMAT fmt;
        if (obs)
        {
            if (!obs->Acquire(obsFrame))
            {
                if (optihost::CaptureNeedsFallback(obs.get()) && !StartWgc())
                    return E_FAIL;
                return S_FALSE;
            }
            w = obsFrame.frame.width;
            h = obsFrame.frame.height;
            fmt = obsFrame.frame.colorFormat;
        }
        else
        {
            const HRESULT hr = wgc->Latest(windowFrame);
            if (hr != S_OK)
                return hr;
            w = windowFrame.crop.right - windowFrame.crop.left;
            h = windowFrame.crop.bottom - windowFrame.crop.top;
            fmt = WindowCapture::Format;
        }

        const bool newGeneration = !openGen || width != w || height != h || format != fmt;
        const UINT gen = newGeneration ? openGen + 1 : openGen;
        if (!EnsureGeneration(gen, w, h, fmt, panelCfg.depthInverted, panelCfg.enableFg && !panelOpen))
        {
            CheckHr("CaptureContent/EnsureGeneration", E_FAIL);
            return E_FAIL;
        }
        if (obs)
        {
            // The upload list has its own allocator. ProcessFrame can record
            // its usual guide and presentation lists without resetting it.
            if (!CheckHr("CaptureContent/Reset OBS allocator", slot.captureAlloc->Reset()) ||
                !CheckHr("CaptureContent/Reset OBS list", slot.captureList->Reset(slot.captureAlloc.Get(), nullptr)))
                return E_FAIL;
            auto* src = obsFrame.frame.color;
            auto* list = slot.captureList.Get();
            nrb::input_barrier(list, src, obsFrame.frame.colorState, D3D12_RESOURCE_STATE_COPY_SOURCE);
            nrb::input_barrier(list, slot.color.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyResource(slot.color.Get(), src);
            nrb::input_barrier(list, slot.color.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
            nrb::input_barrier(list, src, D3D12_RESOURCE_STATE_COPY_SOURCE, obsFrame.frame.colorState);
            if (!CheckHr("CaptureContent/Close OBS list", list->Close()) ||
                !CheckHr("CaptureContent/Wait OBS producer", presentQueue->Wait(obsFrame.readyFence, obsFrame.readyValue)))
                return E_FAIL;
            ID3D12CommandList* commands[] = {list};
            presentQueue->ExecuteCommandLists(1, commands);
            if (!CheckHr("CaptureContent/Signal OBS consumer", presentQueue->Signal(obsFrame.consumerFence, obsFrame.consumerValue)) ||
                !CheckHr("CaptureContent/Signal OBS upload", presentQueue->Signal(sharedGameDoneFence.Get(), seq)))
                return E_FAIL;
        }
        else
        {
            const auto mode = static_cast<optihost::DuplicateMode>(panelCfg.captureDuplicates);
            const HRESULT hr = wgc->Submit(windowFrame, slot.captureSlot, seq, mode);
            if (hr != S_OK)
                return hr;
        }

        lastCaptureSubmit = Clock::now();
        snap.resourceGen = gen;
        snap.frameSeq = ++captureSeq;
        snap.slotIndex = slotIdx;
        snap.width = w;
        snap.height = h;
        snap.dxgiFormat = fmt;
        if (captureReset || captureIdle || newGeneration || (obs && obsFrame.frame.reset))
            snap.flags |= ovl::OVL_FLAG_RESET_HISTORY;
        captureIdle = false;
        captureReset = false;
        snap.frameTimeMs = obs ? obsFrame.frame.frameTimeMs :
            (lastContent == Clock::time_point{} ? 1000.0f / refreshHz :
             std::chrono::duration<float, std::milli>(lastCaptureSubmit - lastContent).count());
        return S_OK;
    }

    void UpdateScreenshotStatus()
    {
        const auto status = screenshotWriter.CurrentStatus();
        if (status != screenshotStatus && status != ScreenshotWriter::Status::Busy)
        {
            screenshotStatus = status;
            screenshotToastUntil = GetTickCount64() + 2000;
            SetStatus(status == ScreenshotWriter::Status::Saved ? "PNG saved" : "PNG save failed");
            LogLine("SHOT", "%s", statusText);
            panelDirty = true;
        }
    }

    bool RedrawIdle(const ovl::IntelNrOverlayIpc& lastSnap)
    {
        if (!swapChain || lastSnap.resourceGen != openGen)
            return true;
        const auto now = Clock::now();
        if (externalCapture && captureReconfigure)
        {
            captureReconfigure = false;
            captureReset = true;
            lastRedraw = now;
            return ProcessFrame(lastSnap, true);
        }
        const bool idle = now - lastContent >= std::chrono::milliseconds(500);
        const bool ui = panelOpen || panelDirty || (externalCapture && screenshotRequested);
        const bool cursorMoved = pointer.NeedsRedraw();
        const bool clearRedraw = !externalCapture && ui && !cachedFrameValue;
        const UINT64 completed = presSyncFence->GetCompletedValue();
        if (completed == UINT64_MAX)
            return CheckHr("RedrawIdle/presentation fence", DXGI_ERROR_DEVICE_REMOVED);
        if ((!cachedFrameValue && !clearRedraw) || completed < cachedFrameValue ||
            (!idle && !ui && (!cursorMoved || fgEnabledState)) ||
            (!panelDirty && now - lastRedraw < std::chrono::milliseconds(ui || cursorMoved ? 16 : 33)))
            return true;
        if (idle || ui)
        {
            if (!StopFrameGeneration())
                return false;
            if (!externalCapture)
            {
                const float baseFps = BaseFpsLimit();
                ApplyXeLl(WantXeLlActive(false, baseFps), baseFps);
            }
            if (externalCapture && !captureIdle)
            {
                if (ApplyXeLl(false, 0))
                    return true;
                captureIdle = true;
            }
        }
        auto& slot = sharedSlots[(lastSnap.slotIndex + 1) % ovl::kOverlaySlots];
        if (slot.lastPresVal && completed < slot.lastPresVal)
            return true;
        ComPtr<ID3D12Resource> target;
        if (!CheckHr("RedrawIdle/GetBuffer", swapChain->GetBuffer(
                swapChain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&target))))
            return false;
        auto snap = lastSnap;
        // A redraw may apply UI changes without consuming a requested history reset.
        const bool reset = panelCfg.resetHistoryReq;
        panelCfg.ApplyToSnapshot(snap, panelOpen);
        panelCfg.resetHistoryReq = reset;
        panelDirty = false;
        const bool mayReadRaw = wgc && screenshotRequested && panelCfg.screenshotAB;
        bool closeMenuLater = false;
        if (!DrawPresentation(snap, lastSnap.flags, slot, target.Get(), nrActiveNow, false, false, closeMenuLater,
                              true, externalCapture, clearRedraw))
            return CheckHr("RedrawIdle/DrawPresentation", E_FAIL);
        if (closeMenuLater)
            SetPanelOpen(false);
        if (mayReadRaw && !screenshotRequested &&
            FAILED(wgc->MarkConsumed(presentQueue.Get(), sharedSlots[snap.slotIndex % ovl::kOverlaySlots].captureSlot)))
            return false;
        const UINT presentFlags = swapChainAllowTearing && !fgEnabledState ? DXGI_PRESENT_ALLOW_TEARING : 0;
        const HRESULT hr = swapChain->Present(0, presentFlags);
        if (!CheckHr("RedrawIdle/Signal presentation fence", presentQueue->Signal(presSyncFence.Get(), ++presSyncVal)))
            return false;
        slot.lastPresVal = presSyncVal;
        lastRedraw = now;
        return CheckHr("RedrawIdle/Present", hr);
    }

    void UpdateOverlayWindow(const ovl::IntelNrOverlayIpc* ipc)
    {
        if (!overlayHwnd || !ipc)
            return;

        const bool wantOverlay = panelSeeded ? (panelCfg.enableOverlay || panelOpen)
                                             : ((ipc->flags & ovl::OVL_FLAG_ENABLE_OVERLAY) != 0);
        const bool menuOpen =
            ipc->reshadeMenuTick > 0 && (GetTickCount64() - static_cast<ULONGLONG>(ipc->reshadeMenuTick)) < 350;
        HWND gameRoot = gameHwnd ? GetAncestor(gameHwnd, GA_ROOT) : nullptr;
        bool inMenu = false;
        if (gameHwnd)
        {
            const DWORD tid = GetWindowThreadProcessId(gameHwnd, nullptr);
            GUITHREADINFO gti {};
            gti.cbSize = sizeof(gti);
            if (tid && GetGUIThreadInfo(tid, &gti))
                inMenu = (gti.flags & (GUI_INMENUMODE | GUI_POPUPMENUMODE | GUI_SYSTEMMENUMODE)) != 0;
        }
        HWND fg = GetForegroundWindow();
        const bool gameFocused = fg == overlayHwnd || GameHasFocus(fg);
        const bool panelOpening = panelOpen && GetTickCount64() < panelFocusDeadline;
        const bool validGameWin = gameHwnd && IsWindow(gameHwnd) && IsWindowVisible(gameHwnd) && !IsIconic(gameHwnd) &&
                                  (!gameRoot || !IsIconic(gameRoot));

        const bool show = hasPresented && wantOverlay && (nativeWindow
            ? gameHwnd && IsWindow(gameHwnd)
            : ((panelOpen && (panelOpening || gameFocused)) ||
               (validGameWin && gameFocused && !menuOpen && !inMenu)));
        if (!externalCapture && nativeWindow)
        {
            const bool keepAbove = show && gameFocused && !IsIconic(overlayHwnd);
            const bool currentlyTopmost = (GetWindowLongPtrW(overlayHwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            bool gameAbove = false;
            if (keepAbove && currentlyTopmost && gameRoot &&
                (GetWindowLongPtrW(gameRoot, GWL_EXSTYLE) & WS_EX_TOPMOST))
            {
                for (HWND higher = GetWindow(overlayHwnd, GW_HWNDPREV); higher; higher = GetWindow(higher, GW_HWNDPREV))
                {
                    if (higher == gameRoot)
                    {
                        gameAbove = true;
                        break;
                    }
                }
            }
            if (keepAbove != currentlyTopmost || gameAbove)
                SetWindowPos(overlayHwnd, keepAbove ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        if (!show)
        {
            pointer.Stop();
            if (overlayVisible)
            {
                ShowWindow(overlayHwnd, SW_HIDE);
                overlayVisible = false;
                LogLine("INFO", "Overlay window hidden (want=%d menu=%d focus=%d valid=%d)", wantOverlay ? 1 : 0,
                        menuOpen ? 1 : 0, gameFocused ? 1 : 0, validGameWin ? 1 : 0);
            }
            return;
        }

        const RECT target = !nativeWindow && !validGameWin && haveLastRect ? lastWinRect : PresentationRect();
        if (nativeWindow && IsIconic(overlayHwnd))
        {
            pointer.Stop();
            return;
        }
        const LONG cw = target.right - target.left;
        const LONG ch = target.bottom - target.top;
        if (cw < 320 || ch < 240)
        {
            pointer.Stop();
            return;
        }

        const bool rectChanged = !haveLastRect || std::memcmp(&target, &lastWinRect, sizeof(RECT)) != 0;
        if (rectChanged || !overlayVisible)
        {
            const bool wasVisible = overlayVisible;
            UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW;
            if (nativeWindow)
            {
                if (!overlayVisible)
                    SetWindowPos(overlayHwnd, nullptr, 0, 0, 0, 0,
                                 SWP_SHOWWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
            }
            else
                SetWindowPos(overlayHwnd, HWND_TOPMOST, target.left, target.top, cw, ch, flags);
            lastWinRect = target;
            haveLastRect = true;
            overlayVisible = true;
            if (!wasVisible)
                LogLine("INFO", "Overlay window shown (%ldx%ld at %ld,%ld hwnd=%p scaleMon=%d)", cw, ch, target.left,
                        target.top, static_cast<void*>(gameHwnd), panelCfg.scaleToMonitor ? 1 : 0);
        }
        if (cursorMapWasEnabled != panelCfg.mouseMapEnabled)
        {
            cursorFault = false;
            cursorMapWasEnabled = panelCfg.mouseMapEnabled;
        }
        if (!validGameWin || menuOpen || inMenu || !GameHasFocus(GetForegroundWindow()))
            pointer.Stop();
        else
            UpdateMouseMapping(target);
    }

    void UpdateMouseMapping(const RECT& target)
    {
        if (!overlayVisible || panelOpen || movingWindow || cursorFault || !panelCfg.mouseMapEnabled ||
            (!panelCfg.detachedWindow && !panelCfg.scaleToMonitor) || (nativeWindow && !nativeMouseEngaged) ||
            !width || !height || !outWidth || !outHeight)
        {
            pointer.Stop();
            return;
        }
        auto dest = ContentRect();
        OffsetRect(&dest, target.left, target.top);
        pointer.Update(true, SourceClientRect(), dest, {target.left, target.top}, panelCfg.scaleCursor);
    }

    bool EngageNativeMouse(POINT client)
    {
        if (!nativeWindow || panelOpen || movingWindow || cursorFault || !panelCfg.mouseMapEnabled ||
            !gameHwnd || !IsWindow(gameHwnd) || IsIconic(gameHwnd))
            return false;
        const auto content = ContentRect();
        const auto source = SourceClientRect();
        if (IsRectEmpty(&content) || IsRectEmpty(&source) || !PtInRect(&content, client))
            return false;
        const auto project = [](LONG p, LONG dstBegin, LONG dstEnd, LONG srcBegin, LONG srcEnd)
        {
            return srcBegin + MulDiv(p - dstBegin, srcEnd - srcBegin - 1, std::max(1L, dstEnd - dstBegin - 1));
        };
        SetCursorPos(project(client.x, content.left, content.right, source.left, source.right),
                     project(client.y, content.top, content.bottom, source.top, source.bottom));
        const HWND root = GetAncestor(gameHwnd, GA_ROOT);
        FocusWindow(root ? root : gameHwnd);
        nativeMouseEngaged = true;
        const bool focused = GameHasFocus(GetForegroundWindow());
        if (focused)
            UpdateMouseMapping(ClientScreenRect(overlayHwnd));
        LogLine("INFO", "Independent client click: gameFocus=%d mouseMapping=%d", int(focused), int(pointer.Active()));
        return true;
    }

    HWND HotkeyForeground() const
    {
        if (!panelSeeded)
            return nullptr;
        const HWND fg = GetForegroundWindow();
        return fg == overlayHwnd || GameHasFocus(fg) ? fg : nullptr;
    }

    HWND UpdateHotkeyFocus()
    {
        const HWND fg = HotkeyForeground();
        hotkeys.Update(fg, recordHotkey >= 0, panelCfg.hotkeyBlockGame, panelOpen);
        return fg;
    }

    void SaveHotkeys()
    {
        hotkeys.SetBindings(panelCfg.hotkeys, externalCapture);
        UpdateHotkeyFocus();
        RefreshHotkeyTitle();
        if (!panelCfg.SaveHotkeys((exeDir / L"intel_nr_overlay.ini").c_str()))
            LogLine("ERR", "Could not save shortcut bindings to intel_nr_overlay.ini");
        panelDirty = true;
    }

    void HandleHotkey(ovl::HotkeyAction action)
    {
        using ovl::HotkeyAction;
        if (!HotkeyForeground() || recordHotkey >= 0)
            return;
        if (action == HotkeyAction::Count)
        {
            SetPanelOpen(false); // Reserved Escape in an open panel.
            return;
        }
        if (!ovl::HotkeyAvailable(size_t(action), externalCapture))
            return;
        switch (action)
        {
        case HotkeyAction::TogglePanel:
            SetPanelOpen(!panelOpen);
            break;
        case HotkeyAction::ToggleFullscreen:
            panelCfg.detachedWindow = true;
            panelCfg.scaleToMonitor = !panelCfg.scaleToMonitor;
            captureReconfigure = panelDirty = true;
            break;
        case HotkeyAction::Screenshot:
            screenshotRequested |= hasPresented;
            break;
        case HotkeyAction::ToggleOverlay:
            panelCfg.enableOverlay = !panelCfg.enableOverlay;
            panelDirty = true;
            break;
        case HotkeyAction::ToggleNr:
            panelCfg.enableNr = !panelCfg.enableNr;
            captureReconfigure = externalCapture;
            panelDirty = true;
            break;
        case HotkeyAction::ToggleSplit:
            panelCfg.splitCompare = !panelCfg.splitCompare;
            captureReconfigure = externalCapture;
            panelDirty = true;
            break;
        case HotkeyAction::StopCapture:
            stopCaptureRequested = true;
            break;
        default:
            break;
        }
    }

    bool HandleOverlayKey(UINT vk, LPARAM keyFlags)
    {
        const bool repeat = (keyFlags & (1LL << 30)) != 0;
        vk = ovl::HotkeyVirtualKey(vk, (keyFlags & (1LL << 24)) != 0);
        if (recordHotkey >= 0)
        {
            if (repeat || ovl::ModifierForKey(vk) || vk == VK_LWIN || vk == VK_RWIN)
                return true;
            if (vk == VK_ESCAPE)
            {
                recordHotkey = -1;
                UpdateHotkeyFocus();
                panelDirty = true;
                return true;
            }
            UINT mods = 0;
            if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
            if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
            if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
            const ovl::KeyBinding key = vk == VK_BACK || vk == VK_DELETE ? ovl::KeyBinding{} : ovl::KeyBinding{vk, mods};
            if (!(GetKeyState(VK_LWIN) & 0x8000) && !(GetKeyState(VK_RWIN) & 0x8000) &&
                ovl::ValidHotkey(key))
            {
                panelCfg.hotkeys[size_t(recordHotkey)] = key;
                recordHotkey = -1;
                SaveHotkeys();
            }
            return true;
        }
        if (panelOpen && vk == VK_ESCAPE)
        {
            if (!repeat)
                SetPanelOpen(false);
            return true;
        }
        if (!hotkeys.Failure() || GetForegroundWindow() != overlayHwnd ||
            (GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000))
            return false;
        const ovl::KeyBinding key {vk, ovl::CurrentHotkeyModifiers()};
        for (size_t i = 0; i < panelCfg.hotkeys.size(); ++i)
            if (key == panelCfg.hotkeys[i] && ovl::HotkeyAvailable(i, externalCapture))
            {
                if (!repeat)
                    HandleHotkey(ovl::HotkeyAction(i));
                return true;
            }
        return false;
    }

    void UpdateFallbackRegistrations(bool allow)
    {
        for (size_t i = 0; i < fallbackRegistrations.size(); ++i)
        {
            auto key = panelCfg.hotkeys[i];
            // Windows reserves F12. The polling path still supports it.
            if (!allow || key.vk == VK_F12 || !ovl::HotkeyAvailable(i, externalCapture))
                key = {};
            if (fallbackRegistrations[i] == key)
                continue;
            if (fallbackRegistrations[i].vk)
                UnregisterHotKey(overlayHwnd, int(i));
            fallbackRegistrations[i] = key;
            if (key.vk)
                RegisterHotKey(overlayHwnd, int(i), key.mods | MOD_NOREPEAT, key.vk);
        }
    }

    void PollHotkeyFallback(HWND foreground)
    {
        if (!hotkeyFailureLogged)
        {
            hotkeyFailureLogged = true;
            LogLine("WARN", "WH_KEYBOARD_LL unavailable (Win32=%lu); using shortcut fallback", hotkeys.Failure());
        }
        const bool inGame = foreground && foreground != overlayHwnd && recordHotkey < 0;
        UpdateFallbackRegistrations(inGame && panelCfg.hotkeyBlockGame);
        const UINT mods = inGame ? ovl::CurrentHotkeyModifiers() : 0;
        const bool winDown = (GetAsyncKeyState(VK_LWIN) & 0x8000) || (GetAsyncKeyState(VK_RWIN) & 0x8000);
        auto chosen = ovl::HotkeyAction::Count;
        for (size_t i = 0; i < panelCfg.hotkeys.size(); ++i)
        {
            const auto key = panelCfg.hotkeys[i];
            const bool down = key.vk && (GetAsyncKeyState(int(key.vk)) & 0x8000);
            const bool queued = std::exchange(fallbackQueued[i], false);
            if (inGame && !winDown && chosen == ovl::HotkeyAction::Count && ovl::HotkeyAvailable(i, externalCapture) &&
                !fallbackDown[i] && (queued || (down && mods == key.mods)))
                chosen = ovl::HotkeyAction(i);
            fallbackDown[i] = down;
        }
        if (chosen != ovl::HotkeyAction::Count)
            HandleHotkey(chosen);
        else if (inGame && panelOpen && (GetAsyncKeyState(VK_ESCAPE) & 0x8000))
            SetPanelOpen(false);
    }
};

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    auto* pres = reinterpret_cast<Presenter*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (pres)
    {
        switch (msg)
        {
        case ovl::WM_APP_HOTKEY:
            if (wParam <= size_t(ovl::HotkeyAction::Count))
                pres->HandleHotkey(ovl::HotkeyAction(wParam));
            return 0;
        case WM_HOTKEY:
            if (pres->hotkeys.Failure() && wParam < ovl::kHotkeyCount &&
                ovl::KeyBinding{HIWORD(lParam), LOWORD(lParam) & ovl::kHotkeyModifiers} == pres->fallbackRegistrations[wParam])
                pres->fallbackQueued[wParam] = true;
            return 0;
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (pres->HandleOverlayKey(UINT(wParam), lParam))
                return 0;
            break;
        case WM_SYSCOMMAND:
            if (pres->reNativeFeed && (wParam & 0xFFF0) == 0x1AF0)
            {
                pres->SetPanelOpen(true);
                return 0;
            }
            if (pres->panelOpen && (wParam & 0xFFF0) == SC_KEYMENU)
                return 0;
            break;
        case WM_ENTERSIZEMOVE:
            pres->movingWindow = true;
            pres->nativeMouseEngaged = false;
            pres->pointer.Stop();
            break;
        case WM_EXITSIZEMOVE:
            pres->movingWindow = false;
            pres->RememberDetachedWindow();
            break;
        case WM_MOVE:
        case WM_SIZE:
            pres->RememberDetachedWindow();
            if (msg == WM_SIZE && wParam == SIZE_MINIMIZED)
            {
                pres->nativeMouseEngaged = false;
                pres->pointer.Stop();
            }
            break;
        case WM_GETMINMAXINFO:
            if (pres->nativeWindow)
            {
                const auto limits = pres->DetachedOuterRect(320, 240);
                auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
                info->ptMinTrackSize = {limits.right - limits.left, limits.bottom - limits.top};
                return 0;
            }
            break;
        case WM_DPICHANGED:
            if (pres->nativeWindow && !pres->changingWindowStyle)
            {
                const auto& r = *reinterpret_cast<const RECT*>(lParam);
                SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                             SWP_NOACTIVATE | SWP_NOZORDER);
                pres->RememberDetachedWindow();
                return 0;
            }
            break;
        case WM_ACTIVATE:
            if (pres->panelOpen && LOWORD(wParam) != WA_INACTIVE)
                pres->panelFocusDeadline = GetTickCount64() + 300;
            if (LOWORD(wParam) == WA_INACTIVE && !pres->GameHasFocus(reinterpret_cast<HWND>(lParam)))
            {
                pres->nativeMouseEngaged = false;
                pres->pointer.Stop();
            }
            break;
        case WM_NCLBUTTONDOWN:
            pres->nativeMouseEngaged = false;
            pres->pointer.Stop();
            break;
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
            if (pres->EngageNativeMouse({GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)}))
                return 0;
            break;
        case WM_CLOSE:
            pres->pointer.Stop();
            PostQuitMessage(0);
            return 0;
        }
    }
    const bool native = pres && pres->nativeWindow;
    if (pres && pres->panelOpen)
    {
        if (msg == WM_MOUSEACTIVATE && pres->panelPreservesGameFocus)
            return MA_NOACTIVATE;
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam))
            return 1;
        if (!native && msg == WM_NCHITTEST)
            return HTCLIENT;
        if (!native && msg == WM_MOUSEACTIVATE)
            return MA_ACTIVATE;
    }
    switch (msg)
    {
    case WM_NCHITTEST:
        return native ? DefWindowProcW(hwnd, msg, wParam, lParam) : HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return native ? DefWindowProcW(hwnd, msg, wParam, lParam) : MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        if (pres)
            pres->pointer.Stop();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

HWND CreateOverlayWindow(HINSTANCE hInst)
{
    WNDCLASSEXW wc {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"IntelNR_XeFG_OverlayWnd";
    RegisterClassExW(&wc);

    const DWORD exStyle = WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    HWND hwnd = CreateWindowExW(exStyle, wc.lpszClassName, L"Intel NR + XeFG Overlay", WS_POPUP, 0, 0, 1280, 720,
                                nullptr, nullptr, hInst, nullptr);
    if (hwnd)
    {
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        SetWindowDisplayAffinity(hwnd, WDA_NONE);
    }
    return hwnd;
}

bool ParseArgs(uint32_t& outPid, std::wstring& outIpcName, HWND& target, bool& preferObs)
{
    int argc = 0;
    auto argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv)
        return false;
    bool modeSpecified = false;
    const auto readNumber = [](const wchar_t* value, int base)
    {
        wchar_t* end = nullptr;
        const auto n = std::wcstoull(value, &end, base);
        return end != value && *end == L'\0' && *value != L'-' ? n : 0ull;
    };
    const bool parsed = [&]()
    {
        for (int i = 1; i < argc; ++i)
        {
            const std::wstring_view arg = argv[i];
            if ((arg == L"--pid" || arg == L"--ipc-pid") && i + 1 < argc)
            {
                const auto pid = readNumber(argv[++i], 10);
                if (!pid || pid > UINT32_MAX)
                    return false;
                outPid = uint32_t(pid);
            }
            else if (arg.starts_with(L"--ipc-pid=") || (i == 1 && !arg.starts_with(L"-")))
            {
                const auto pid = readNumber(arg.starts_with(L"--ipc-pid=") ? argv[i] + 10 : argv[i], 10);
                if (!pid || pid > UINT32_MAX)
                    return false;
                outPid = uint32_t(pid);
            }
            else if (arg == L"--ipc" && i + 1 < argc)
                outIpcName = argv[++i];
            else if (arg == L"--capture-hwnd" && i + 1 < argc)
            {
                const auto* value = argv[++i];
                target = reinterpret_cast<HWND>(readNumber(value, _wcsnicmp(value, L"0x", 2) == 0 ? 16 : 10));
                if (!target)
                    return false;
            }
            else if (arg == L"--capture-mode" && i + 1 < argc)
            {
                const std::wstring_view mode = argv[++i];
                if (mode != L"wgc" && mode != L"obs")
                    return false;
                modeSpecified = true;
                preferObs = mode == L"obs";
            }
            else if (outPid && outIpcName.empty() && !arg.starts_with(L"-"))
                outIpcName = arg;
            else
                return false;
        }
        return true;
    }();
    LocalFree(argv);
    if (!parsed)
        return false;
    if (target)
    {
        DWORD pid = 0;
        if (outPid || !outIpcName.empty() || !GetWindowThreadProcessId(target, &pid) ||
            GetAncestor(target, GA_ROOT) != target)
            return false;
        outPid = pid;
        return outPid != GetCurrentProcessId();
    }
    if (!outPid || modeSpecified)
        return false;
    if (outIpcName.empty())
        outIpcName = ovl::MakeIpcName(outPid);
    return true;
}
} // namespace

// The statically linked optical-flow module uses the presenter's system compiler.
extern "C" HRESULT WINAPI D3DCompile(LPCVOID source, SIZE_T size, LPCSTR name, const D3D_SHADER_MACRO* macros,
    ID3DInclude* include, LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2, ID3DBlob** code, ID3DBlob** errors)
{
    const auto compile = GetSystemD3DCompile();
    return compile ? compile(source, size, name, macros, include, entry, target, flags1, flags2, code, errors)
                   : E_NOINTERFACE;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR command, int)
{
    constexpr wchar_t guardArg[] = L"--cursor-guard ";
    if (command && std::wcsncmp(command, guardArg, ARRAYSIZE(guardArg) - 1) == 0)
        return PresenterCursor::Guard(std::wcstoul(command + ARRAYSIZE(guardArg) - 1, nullptr, 10));
    SetUnhandledExceptionFilter(LogUnhandledException);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Pre-load system DXGI and D3D12 before any delay-loaded call so ReShade's dxgi.dll beside the exe is never loaded.
    SetDllDirectoryW(L"");
    wchar_t sysDir[MAX_PATH] {};
    const UINT sysLen = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (sysLen > 0 && sysLen < MAX_PATH)
    {
        const std::wstring sysBase(sysDir);
        LoadLibraryExW((sysBase + L"\\dxgi.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        LoadLibraryExW((sysBase + L"\\d3d12.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    }

    wchar_t exePathBuf[MAX_PATH] {};
    GetModuleFileNameW(nullptr, exePathBuf, MAX_PATH);
    const auto exeDir = std::filesystem::path(exePathBuf).parent_path();
    OpenLog(exeDir);
    if (SetPriorityClass(GetCurrentProcess(), HIGH_PRIORITY_CLASS))
        LogLine("INFO", "Presenter process priority=HIGH");
    else
        LogLine("WARN", "SetPriorityClass(HIGH) failed Win32=%lu", GetLastError());

    uint32_t gamePid = 0;
    std::wstring ipcName;
    HWND captureTarget = nullptr;
    bool preferObs = false;
    if (!ParseArgs(gamePid, ipcName, captureTarget, preferObs))
    {
        LogLine("ERR", "Invalid command line args");
        CloseLog();
        return 1;
    }

    struct MutexGuard
    {
        HANDLE h = nullptr;
        ~MutexGuard() { if (h) CloseHandle(h); }
    } singleMtx, stopEvent, panelEvent, reloadEvent, pacingTimer;
    wchar_t mtxName[96] {};
    if (captureTarget)
        std::swprintf(mtxName, 96, L"Local\\IntelNR_Capture_Lock_%u_%llu", gamePid,
                      static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(captureTarget)));
    else
        std::swprintf(mtxName, 96, L"Local\\IntelNR_Ovl_Lock_%u", gamePid);
    singleMtx.h = CreateMutexW(nullptr, FALSE, mtxName);
    if (!singleMtx.h || GetLastError() == ERROR_ALREADY_EXISTS)
    {
        LogLine("INFO", "Another presenter already attached to gamePid=%u; exiting", gamePid);
        CloseLog();
        return 0;
    }

    LogLine("INFO", "Presenter started (pid=%lu) watching gamePid=%u", GetCurrentProcessId(), gamePid);

    HANDLE hGameProc = OpenProcess(SYNCHRONIZE, FALSE, gamePid);
    HANDLE hMap = captureTarget ? nullptr : OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, ipcName.c_str());
    if (!captureTarget && !hMap)
    {
        LogLine("ERR", "OpenFileMappingW failed err=%lu", GetLastError());
        if (hGameProc) CloseHandle(hGameProc);
        CloseLog();
        return 2;
    }
    ovl::IntelNrOverlayIpc localIpc {};
    localIpc.magic = ovl::kOverlayIpcMagic;
    localIpc.version = ovl::kOverlayIpcVersion;
    localIpc.gamePid = gamePid;
    localIpc.gameHwnd = reinterpret_cast<uintptr_t>(captureTarget);
    localIpc.flags = ovl::OVL_FLAG_ENABLE_OVERLAY | ovl::OVL_FLAG_ENABLE_NR | ovl::OVL_FLAG_ENABLE_FG;
    localIpc.fgInterpCount = 1;
    localIpc.mvScaleX = localIpc.mvScaleY = 1.0f;
    auto* ipc = captureTarget ? &localIpc : static_cast<ovl::IntelNrOverlayIpc*>(
        MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ovl::IntelNrOverlayIpc)));
    if (!ipc || ipc->magic != ovl::kOverlayIpcMagic)
    {
        LogLine("ERR", "Invalid IPC mapping");
        if (ipc) UnmapViewOfFile(ipc);
        CloseHandle(hMap);
        if (hGameProc) CloseHandle(hGameProc);
        CloseLog();
        return 3;
    }

    HANDLE hEvt = captureTarget ? nullptr : OpenEventW(SYNCHRONIZE, FALSE, ovl::MakeEventName(gamePid).c_str());
    if (!captureTarget && !hEvt)
    {
        LogLine("ERR", "OpenEventW failed err=%lu", GetLastError());
        UnmapViewOfFile(ipc);
        CloseHandle(hMap);
        if (hGameProc) CloseHandle(hGameProc);
        CloseLog();
        return 4;
    }

    Presenter pres {};
    const auto cleanupIpc = [&]()
    {
        if (hEvt) CloseHandle(hEvt);
        if (hMap)
        {
            UnmapViewOfFile(ipc);
            CloseHandle(hMap);
        }
        if (hGameProc) CloseHandle(hGameProc);
    };
    wchar_t eventName[96] {};
    if (captureTarget)
    {
        std::swprintf(eventName, 96, L"Local\\IntelNR_Capture_Stop_%lu", GetCurrentProcessId());
        stopEvent.h = CreateEventW(nullptr, TRUE, FALSE, eventName);
        if (!stopEvent.h)
        {
            cleanupIpc();
            CloseLog();
            return 4;
        }
    }
    std::swprintf(eventName, 96, L"Local\\IntelNR_Capture_Panel_%lu", GetCurrentProcessId());
    panelEvent.h = CreateEventW(nullptr, TRUE, FALSE, eventName);
    if (!panelEvent.h)
        LogLine("WARN", "Manager panel event unavailable Win32=%lu", GetLastError());
    std::swprintf(eventName, 96, L"Local\\IntelNR_Presenter_Reload_%lu", GetCurrentProcessId());
    reloadEvent.h = CreateEventW(nullptr, TRUE, FALSE, eventName);
    if (!reloadEvent.h)
        LogLine("WARN", "Manager reload event unavailable Win32=%lu", GetLastError());
    pres.exeDir = exeDir;
    pres.externalCapture = captureTarget != nullptr;
    pres.gamePid = gamePid;
    pres.gameHwnd = reinterpret_cast<HWND>(ipc->gameHwnd);
    pres.overlayHwnd = CreateOverlayWindow(hInstance);
    if (!pres.overlayHwnd)
    {
        LogLine("ERR", "CreateOverlayWindow failed");
        cleanupIpc();
        CloseLog();
        return 5;
    }
    SetWindowLongPtrW(pres.overlayHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&pres));
    pres.InitImGuiContext();

    const LUID luid { ipc->adapterLuidLow, ipc->adapterLuidHigh };
    if (!pres.InitDevice(captureTarget ? nullptr : &luid))
    {
        LogLine("ERR", "InitDevice failed");
        pres.ShutdownImGui();
        DestroyWindow(pres.overlayHwnd);
        cleanupIpc();
        CloseLog();
        return 6;
    }
    if (captureTarget)
    {
        CheckCaptureHotkeyIntegrity(gamePid);
        pres.SeedPanelConfig(localIpc);
        pres.SyncWindowStyle();
        pres.factory4->MakeWindowAssociation(pres.overlayHwnd, DXGI_MWA_NO_ALT_ENTER);
        if (!pres.StartCapture(preferObs))
        {
            pres.ShutdownImGui();
            DestroyWindow(pres.overlayHwnd);
            cleanupIpc();
            CloseLog();
            return 7;
        }
    }

    pres.hotkeys.SetBindings(pres.panelCfg.hotkeys, pres.externalCapture);
    pres.hotkeys.Start(pres.overlayHwnd);
    ipc->presenterPid = GetCurrentProcessId();
    ipc->maxFgInterp = 3;
    long long lastSeq = 0;
    ovl::IntelNrOverlayIpc lastSnap {};
    bool haveLastSnap = false;
    ULONGLONG retryFrameAt = 0;

    auto writeTelemetry = [&]()
    {
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&ipc->presenterFrames), pres.totalPresented);
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&ipc->nrFrames), pres.totalNr);
        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&ipc->fgFrames), pres.totalFg);
        ipc->nrActive = pres.nrActiveNow ? 1u : 0u;
        ipc->fgActive = pres.fgActiveNow ? 1u : 0u;
        ipc->lastNrRc = pres.lastNrRc;
        ipc->lastFgResult = pres.lastFgResult;
        ipc->maxFgInterp = pres.maxFgInterp;
        ipc->nrMeanDiff = pres.lastNrMeanDiff;
        ipc->nrMaxDiff = pres.lastNrMaxDiff;
        ipc->baseFps = pres.curBaseFps;
        ipc->outFps = pres.curOutFps;
        ipc->baseFrameMs = pres.curBaseMs;
        ipc->outFrameMs = pres.curOutMs;
        ipc->reserved1 = pres.panelSeeded ? (pres.panelCfg.syncBackpressure ? 2u : 1u) : 0u;
        ipc->reserved2 = pres.panelSeeded ? (1u + static_cast<uint32_t>(std::clamp(pres.panelCfg.opticalFlowMode, 0, 3))) : 0u;
        std::snprintf(ipc->statusText, sizeof(ipc->statusText), "%s", pres.statusText);
    };

    bool running = true;
    bool openPanelRequested = false;
    int exitCode = 0;
    while (running)
    {
        MSG msg {};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            if (msg.message == WM_QUIT)
                running = false;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running)
            break;

        if (ipc->shutdownRequested || (hGameProc && WaitForSingleObject(hGameProc, 0) == WAIT_OBJECT_0))
        {
            LogLine("INFO", "Exit signaled (shutdown=%d)", int(ipc->shutdownRequested));
            break;
        }
        if (captureTarget && (pres.stopCaptureRequested || !IsWindow(captureTarget) ||
            WaitForSingleObject(stopEvent.h, 0) == WAIT_OBJECT_0))
            break;

        InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&ipc->presenterAliveTick),
                              static_cast<LONG64>(GetTickCount64()));
        pres.gameHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(ipc->gameHwnd));

        const HWND fgWin = pres.UpdateHotkeyFocus();
        if (pres.hotkeys.Failure())
            pres.PollHotkeyFallback(fgWin);
        if (pres.stopCaptureRequested)
            break;
        if (reloadEvent.h && WaitForSingleObject(reloadEvent.h, 0) == WAIT_OBJECT_0)
        {
            ResetEvent(reloadEvent.h);
            if (!pres.panelSeeded)
                pres.reloadPending = true;
            else
            {
                auto next = pres.panelCfg;
                if (next.LoadIni(exeDir / L"intel_nr_overlay.ini"))
                {
                    const bool drain = pres.fgEnabledState &&
                        (!next.enableFg || next.fgMultiplier != pres.panelCfg.fgMultiplier ||
                         next.scaleToMonitor != pres.panelCfg.scaleToMonitor ||
                         next.detachedWindow != pres.panelCfg.detachedWindow ||
                         next.keepAspect != pres.panelCfg.keepAspect);
                    if (!drain || pres.StopFrameGeneration())
                    {
                        if (drain)
                            pres.ApplyXeLl(false, 0.0f);
                        pres.panelCfg = next;
                        pres.hotkeys.SetBindings(pres.panelCfg.hotkeys, pres.externalCapture);
                        pres.panelDirty = true;
                        pres.captureReconfigure = pres.externalCapture;
                        writeTelemetry();
                        LogLine("INFO", "Reloaded intel_nr_overlay.ini from Manager");
                    }
                }
            }
        }
        if (pres.panelSeeded)
            pres.SyncWindowStyle();
        if (panelEvent.h && WaitForSingleObject(panelEvent.h, 0) == WAIT_OBJECT_0)
        {
            ResetEvent(panelEvent.h);
            openPanelRequested = true;
        }
        if (openPanelRequested && pres.hasPresented)
        {
            pres.SetPanelOpen(true, true);
            openPanelRequested = false;
        }
        pres.UpdateScreenshotStatus();
        pres.UpdateOverlayWindow(ipc);
        if (captureTarget || pres.panelOpen || pres.panelCfg.baseFpsLimit == 1)
            pres.UpdateDisplayRefresh();
        const float baseFps = pres.BaseFpsLimit();
        const bool wantFg = !pres.panelOpen && (pres.panelSeeded ? pres.panelCfg.enableFg :
            (ipc->flags & ovl::OVL_FLAG_ENABLE_FG) != 0);
        // Leave XeLL configured until the frame path has drained and switched XeFG.
        const bool xeLlPaces = pres.fgCtx && wantFg != pres.fgEnabledState
            ? pres.appliedXeLlInterval != 0
            : pres.ApplyXeLl(pres.WantXeLlActive(wantFg, baseFps), baseFps);
        const auto timeLeft = [&] { return pres.SoftwarePacingRemaining(xeLlPaces, baseFps); };
        const auto waitForWork = [&](HANDLE sourceEvent)
        {
            HANDLE handles[6] {};
            DWORD count = 0, timeout = 16;
            if (stopEvent.h)
                handles[count++] = stopEvent.h;
            if (panelEvent.h)
                handles[count++] = panelEvent.h;
            if (reloadEvent.h)
                handles[count++] = reloadEvent.h;
            if (hGameProc)
                handles[count++] = hGameProc;
            const auto ns = timeLeft().count();
            if (ns > 0)
            {
                if (!pacingTimer.h)
                    pacingTimer.h = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                           TIMER_MODIFY_STATE | SYNCHRONIZE);
                LARGE_INTEGER due {};
                due.QuadPart = -std::max<int64_t>(1, (ns + 99) / 100);
                if (pacingTimer.h && SetWaitableTimerEx(pacingTimer.h, &due, 0, nullptr, nullptr, nullptr, 0))
                    handles[count++] = pacingTimer.h;
                else
                    timeout = DWORD(std::min<int64_t>(timeout, (ns + 999999) / 1000000));
            }
            else if (sourceEvent)
                handles[count++] = sourceEvent;
            MsgWaitForMultipleObjectsEx(count, handles, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        };

        if (captureTarget)
        {
            if (haveLastSnap && pres.captureReconfigure)
            {
                if (!pres.RedrawIdle(lastSnap))
                {
                    exitCode = 8;
                    break;
                }
            }
            bool contentPresented = false;
            if (timeLeft().count() <= 0)
            {
                auto snap = localIpc;
                const HRESULT captured = pres.CaptureContent(snap);
                if (captured == S_OK)
                {
                    if (!pres.ProcessFrame(snap))
                    {
                        exitCode = 8;
                        break;
                    }
                    pres.lastContent = pres.lastCaptureSubmit;
                    lastSnap = snap;
                    haveLastSnap = true;
                    contentPresented = true;
                }
                else if (FAILED(captured))
                {
                    if (captured == E_ABORT)
                        break;
                    LogLine("ERR", "Capture failed hr=0x%08X", unsigned(captured));
                    if (pres.obs && pres.StartWgc())
                        continue;
                    exitCode = 8;
                    break;
                }
            }
            if (!contentPresented && haveLastSnap && !pres.RedrawIdle(lastSnap))
            {
                exitCode = 8;
                break;
            }
            pres.UpdateOverlayWindow(ipc);

            waitForWork(pres.obs ? pres.obs->FrameEvent() : pres.wgc->FrameEvent());
            continue;
        }

        // Read IPC v3 snapshot tear-free via reserved0 publication counter (even = stable)
        const uint32_t pubBefore = static_cast<uint32_t>(
            InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&ipc->reserved0), 0, 0));
        const long long curSeq =
            static_cast<long long>(InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(&ipc->frameSeq), 0, 0));
        bool renderedSourceFrame = false;
        if (timeLeft().count() <= 0 && GetTickCount64() >= retryFrameAt &&
            (pubBefore & 1u) == 0 && curSeq > lastSeq &&
            ipc->resourceGen > 0 && ipc->width >= 320 && ipc->height >= 240)
        {
            ovl::IntelNrOverlayIpc snap {};
            std::memcpy(&snap, ipc, sizeof(snap));
            MemoryBarrier();
            const uint32_t pubAfter = static_cast<uint32_t>(
                InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&ipc->reserved0), 0, 0));
            if (pubAfter == pubBefore && snap.frameSeq == curSeq && snap.slotIndex < ovl::kOverlaySlots)
            {
                // RE motion vectors refer to the previous game frame, not the previous delivered snapshot.
                if ((snap.flags & ovl::OVL_FLAG_RE_NATIVE) && haveLastSnap &&
                    (snap.resourceGen != lastSnap.resourceGen || snap.frameSeq - lastSeq > 1))
                    snap.flags |= ovl::OVL_FLAG_RESET_HISTORY;
                renderedSourceFrame = pres.ProcessFrame(snap);
                if (renderedSourceFrame)
                {
                    lastSeq = snap.frameSeq;
                    lastSnap = snap;
                    haveLastSnap = true;
                    pres.lastContent = Presenter::Clock::now();
                    retryFrameAt = 0;
                }
                else if (FAILED(pres.dev->GetDeviceRemovedReason()))
                {
                    exitCode = 8;
                    break;
                }
                else
                    retryFrameAt = GetTickCount64() + 100;
                writeTelemetry();
            }
        }
        if (!renderedSourceFrame && haveLastSnap &&
            (pres.panelOpen || pres.panelDirty || (pres.pointer.Active() && pres.pointer.NeedsRedraw())))
        {
            if (!pres.RedrawIdle(lastSnap) && FAILED(pres.dev->GetDeviceRemovedReason()))
            {
                exitCode = 8;
                break;
            }
            writeTelemetry();
        }

        ipc->overlayVisible = pres.overlayVisible ? 1u : 0u;
        waitForWork(hEvt);
    }

    if (exitCode)
    {
        const HRESULT removed = pres.dev->GetDeviceRemovedReason();
        if (FAILED(removed))
        {
            LogLine("ERR", "Presenter DX12 device lost: reason=0x%08X", unsigned(removed));
            ipc->overlayVisible = 0;
            InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&ipc->presenterAliveTick), 0);
            ShowWindow(pres.overlayHwnd, SW_HIDE);
        }
    }
    pres.UpdateFallbackRegistrations(false);
    pres.hotkeys.Update(nullptr, false, false, false);
    pres.pointer.Stop();
    pres.StopStatusMirror();
    pres.ReleaseSharedImports();
    pres.obs.reset();
    pres.wgc.reset();
    pres.ShutdownImGui();
    pres.screenshotWriter.Join();
    pres.hotkeys.Stop();
    DestroyWindow(pres.overlayHwnd);
    cleanupIpc();
    LogLine("INFO", "Presenter exiting cleanly (presented=%lld nr=%lld fg=%lld)", pres.totalPresented, pres.totalNr,
            pres.totalFg);
    CloseLog();
    return exitCode;
}

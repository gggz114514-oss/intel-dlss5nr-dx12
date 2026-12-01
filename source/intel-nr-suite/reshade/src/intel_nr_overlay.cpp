#define ImTextureID ImU64
#include <imgui.h>
#include <reshade.hpp>

#include "ipc_protocol.h"
#include "cross_api_feeder.h"

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <mutex>
#include <string>

extern "C" __declspec(dllexport) const char* NAME = "Intel NR OptiHost Feeder";
extern "C" __declspec(dllexport) const char* DESCRIPTION =
    "Source-sized ReShade Color/MV/Depth feeder for the OptiHost OptiScaler pipeline.";

namespace
{
using Microsoft::WRL::ComPtr;
using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                      UINT, UINT, ID3DBlob**, ID3DBlob**);
using D3D12SerializeRsFn = HRESULT(WINAPI*)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**,
                                            ID3DBlob**);

constexpr const char* kCfgSection = "IntelNR_Overlay";

constexpr const char* kGuidePrepareHlsl = R"(
Texture2D<float4> g_mv : register(t0);
Texture2D<float4> g_depth : register(t1);
RWTexture2D<float2> g_outMv : register(u0);
RWTexture2D<float> g_outDepth : register(u1);
cbuffer Params : register(b0)
{
    uint width;
    uint height;
    uint hasMv;
    uint hasDepth;
    uint flatDepth;
    uint flipX;
    uint flipY;
    uint pad0;
};
[numthreads(8, 8, 1)]
void main(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= width || tid.y >= height) return;
    float2 mv = hasMv ? g_mv.Load(int3(tid.xy, 0)).xy : float2(0.0f, 0.0f);
    if (flipX) mv.x = -mv.x;
    if (flipY) mv.y = -mv.y;
    g_outMv[tid.xy] = mv;
    float d = (flatDepth || !hasDepth) ? 0.5f : g_depth.Load(int3(tid.xy, 0)).x;
    g_outDepth[tid.xy] = d;
}
)";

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

D3D12SerializeRsFn GetD3D12SerializeRootSig()
{
    static const auto fn = []() -> D3D12SerializeRsFn
    {
        HMODULE mod = GetModuleHandleW(L"d3d12.dll");
        if (!mod)
            mod = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return mod ? reinterpret_cast<D3D12SerializeRsFn>(GetProcAddress(mod, "D3D12SerializeRootSignature")) : nullptr;
    }();
    return fn;
}

DXGI_FORMAT NormalizeBackbufferFormat(DXGI_FORMAT fmt)
{
    switch (fmt)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default:
        return fmt;
    }
}

DXGI_FORMAT NormalizeDepthSrvFormat(DXGI_FORMAT fmt)
{
    switch (fmt)
    {
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT:
        return DXGI_FORMAT_R32_FLOAT;
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
        return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_D16_UNORM:
        return DXGI_FORMAT_R16_UNORM;
    case DXGI_FORMAT_R32G8X24_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
        return DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
    default:
        return fmt;
    }
}

bool IsSupportedColorFormat(DXGI_FORMAT fmt)
{
    switch (fmt)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R11G11B10_FLOAT:
        return true;
    default:
        return false;
    }
}

void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* res, D3D12_RESOURCE_STATES before,
             D3D12_RESOURCE_STATES after)
{
    if (!res || before == after)
        return;
    D3D12_RESOURCE_BARRIER b {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = { res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after };
    list->ResourceBarrier(1, &b);
}

bool WaitFenceCpu(ID3D12Fence* fence, UINT64 val, DWORD timeoutMs, HANDLE reusableEv = nullptr)
{
    if (!fence || val == 0)
        return true;
    if (fence->GetCompletedValue() >= val)
        return true;
    if (timeoutMs == 0)
        return false;
    HANDLE ev = reusableEv ? reusableEv : CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev)
        return false;
    if (reusableEv)
        ResetEvent(ev);
    const bool done = SUCCEEDED(fence->SetEventOnCompletion(val, ev)) &&
                      WaitForSingleObject(ev, timeoutMs) == WAIT_OBJECT_0;
    if (!reusableEv)
        CloseHandle(ev);
    return done;
}

struct ConfigState
{
    bool enableOverlay = true;
    bool enableNr = true;
    bool enableFg = true;
    bool splitCompare = false;
    bool enableStabilizer = true;
    bool enableHud = true;
    bool depthInverted = true;
    bool flipMvX = false;
    bool flipMvY = false;
    bool syncBackpressure = true;
    bool reFrameworkFeed = false;
    bool fallbackFeed = true;
    bool flatDepth = false;
    bool feedPreUi = false;
    bool feedMask = true;
    bool feedMv = true;
    bool nativePresenter = false;
    float mvScaleX = 1.0f;
    float mvScaleY = 1.0f;
    int nrModel = 0;         // 0=Full, 1=Small
    int nrInputHeight = 720; // 0=native, 360, 480, 540, 720
    int nrStyle = 0;
    float nrIntensity = 2.0f;
    float nrTone = 1.0f;
    float nrDisplayStrength = 1.0f;
    float nrExtrapolation = 1.0f;
    float nrShadowFloor = 0.50f;
    float stabAlpha = 0.80f;
    float stabThreshold = 0.25f;
    int fgMultiplier = 2;    // 2=2X, 3=3X, 4=4X
};

struct SlotRing
{
    ComPtr<ID3D12CommandAllocator> alloc;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12DescriptorHeap> heap;
    ComPtr<ID3D12Resource> sharedColor;
    ComPtr<ID3D12Resource> sharedMv;
    ComPtr<ID3D12Resource> sharedDepth;
    ComPtr<ID3D12Resource> sharedPreUi;
    ComPtr<ID3D12Resource> sharedMask;
    ComPtr<ID3D12Resource> reInputs[3];
    HANDLE hSharedColor = nullptr;
    HANDLE hSharedMv = nullptr;
    HANDLE hSharedDepth = nullptr;
    HANDLE hSharedPreUi = nullptr;
    HANDLE hSharedMask = nullptr;
    UINT64 submittedSeq = 0;

    void ResetHandles()
    {
        if (hSharedColor) { CloseHandle(hSharedColor); hSharedColor = nullptr; }
        if (hSharedMv) { CloseHandle(hSharedMv); hSharedMv = nullptr; }
        if (hSharedDepth) { CloseHandle(hSharedDepth); hSharedDepth = nullptr; }
        if (hSharedPreUi) { CloseHandle(hSharedPreUi); hSharedPreUi = nullptr; }
        if (hSharedMask) { CloseHandle(hSharedMask); hSharedMask = nullptr; }
        sharedColor.Reset();
        sharedMv.Reset();
        sharedDepth.Reset();
        sharedPreUi.Reset(); sharedMask.Reset();
        for (auto& input : reInputs) input.Reset();
        heap.Reset();
        list.Reset();
        alloc.Reset();
        submittedSeq = 0;
    }
};

struct AddonState
{
    HMODULE selfModule = nullptr;
    bool reNative = false;
    std::mutex mu;
    ConfigState cfg {};
    bool cfgLoaded = false;
    reshade::api::effect_runtime* activeRuntime = nullptr;

    reshade::api::effect_technique dlss5Tech { 0 };
    reshade::api::effect_technique vortTech { 0 };
    reshade::api::effect_texture_variable mvVar { 0 };
    reshade::api::effect_texture_variable depthVar { 0 };
    reshade::api::effect_texture_variable preUiVar { 0 }, maskVar { 0 };
    reshade::api::effect_uniform_variable depthAvailableVar { 0 };
    reshade::api::color_space colorSpace = reshade::api::color_space::srgb;
    bool sawDlss5Tech = false;
    std::atomic<bool> resetNext { false };
    bool endKeyDown = false;
    bool pgUpDown = false;
    bool pgDnDown = false;

    HANDLE hMapFile = nullptr;
    ovl::IntelNrOverlayIpc* ipc = nullptr;
    HANDLE hFrameEvent = nullptr;
    HANDLE waitEvent = nullptr;
    HANDLE hPresenterProcess = nullptr;
    DWORD presenterSpawnRetryTick = 0;

    ComPtr<ID3D12Device> dev;
    ComPtr<ID3D12RootSignature> guideRoot;
    ComPtr<ID3D12PipelineState> guidePso;
    ComPtr<ID3D12Fence> gameDoneFence;
    ComPtr<ID3D12Fence> presenterDoneFence;
    HANDLE hGameDoneFence = nullptr;
    HANDLE hPresenterDoneFence = nullptr;

    SlotRing slots[ovl::kOverlaySlots] {};
    uint32_t resourceGen = 0;
    uint32_t curWidth = 0;
    uint32_t curHeight = 0;
    DXGI_FORMAT curFormat = DXGI_FORMAT_UNKNOWN;
    uint64_t frameSeq = 0;
    std::chrono::steady_clock::time_point lastFrameTp {};
    bool haveFrameTp = false;

    void ReleaseSharedRing()
    {
        if (gameDoneFence && frameSeq > 0)
            WaitFenceCpu(gameDoneFence.Get(), frameSeq, 1000);
        for (auto& s : slots)
            s.ResetHandles();
        if (hGameDoneFence) { CloseHandle(hGameDoneFence); hGameDoneFence = nullptr; }
        if (hPresenterDoneFence) { CloseHandle(hPresenterDoneFence); hPresenterDoneFence = nullptr; }
        gameDoneFence.Reset();
        presenterDoneFence.Reset();
        curWidth = 0;
        curHeight = 0;
        curFormat = DXGI_FORMAT_UNKNOWN;
    }

    void ReleaseDevice()
    {
        ReleaseSharedRing();
        guidePso.Reset();
        guideRoot.Reset();
        dev.Reset();
    }

    void ShutdownAll()
    {
        std::lock_guard lock(mu);
        if (ipc)
            InterlockedExchange(reinterpret_cast<volatile long*>(&ipc->shutdownRequested), 1);
        if (hFrameEvent)
            SetEvent(hFrameEvent);
        if (hPresenterProcess)
        {
            WaitForSingleObject(hPresenterProcess, 1500);
            CloseHandle(hPresenterProcess);
            hPresenterProcess = nullptr;
        }
        ReleaseDevice();
        cross_feed::Shutdown();
        if (waitEvent) { CloseHandle(waitEvent); waitEvent = nullptr; }
        if (hFrameEvent) { CloseHandle(hFrameEvent); hFrameEvent = nullptr; }
        if (ipc) { UnmapViewOfFile(ipc); ipc = nullptr; }
        if (hMapFile) { CloseHandle(hMapFile); hMapFile = nullptr; }
    }
};

AddonState g_st;

void LogFeeder(reshade::log::level level, const char* message)
{
    if (g_st.reNative)
        OutputDebugStringA(message);
    else
        reshade::log::message(level, message);
}

void LoadConfig(reshade::api::effect_runtime* runtime)
{
    if (g_st.cfgLoaded)
        return;
    g_st.cfgLoaded = true;
    reshade::get_config_value(runtime, kCfgSection, "EnableOverlay", g_st.cfg.enableOverlay);
    reshade::get_config_value(runtime, kCfgSection, "EnableNR", g_st.cfg.enableNr);
    reshade::get_config_value(runtime, kCfgSection, "EnableFG", g_st.cfg.enableFg);
    reshade::get_config_value(runtime, kCfgSection, "SplitCompare", g_st.cfg.splitCompare);
    reshade::get_config_value(runtime, kCfgSection, "EnableStabilizer", g_st.cfg.enableStabilizer);
    reshade::get_config_value(runtime, kCfgSection, "EnableHud", g_st.cfg.enableHud);
    reshade::get_config_value(runtime, kCfgSection, "DepthInverted", g_st.cfg.depthInverted);
    reshade::get_config_value(runtime, kCfgSection, "FlipMvX", g_st.cfg.flipMvX);
    reshade::get_config_value(runtime, kCfgSection, "FlipMvY", g_st.cfg.flipMvY);
    reshade::get_config_value(runtime, kCfgSection, "SyncBackpressure", g_st.cfg.syncBackpressure);
    reshade::get_config_value(runtime, kCfgSection, "FallbackFeed", g_st.cfg.fallbackFeed);
    reshade::get_config_value(runtime, kCfgSection, "FlatDepth", g_st.cfg.flatDepth);
    reshade::get_config_value(runtime, kCfgSection, "FeedPreUi", g_st.cfg.feedPreUi);
    reshade::get_config_value(runtime, kCfgSection, "FeedMask", g_st.cfg.feedMask);
    reshade::get_config_value(runtime, kCfgSection, "FeedMv", g_st.cfg.feedMv);
    reshade::get_config_value(runtime, kCfgSection, "NativePresenter", g_st.cfg.nativePresenter);
    reshade::get_config_value(runtime, kCfgSection, "ReFrameworkFeed", g_st.cfg.reFrameworkFeed);
    reshade::get_config_value(runtime, kCfgSection, "MvScaleX", g_st.cfg.mvScaleX);
    reshade::get_config_value(runtime, kCfgSection, "MvScaleY", g_st.cfg.mvScaleY);
    reshade::get_config_value(runtime, kCfgSection, "NrModel", g_st.cfg.nrModel);
    reshade::get_config_value(runtime, kCfgSection, "NrInputHeight", g_st.cfg.nrInputHeight);
    reshade::get_config_value(runtime, kCfgSection, "NrStyle", g_st.cfg.nrStyle);
    reshade::get_config_value(runtime, kCfgSection, "NrIntensity", g_st.cfg.nrIntensity);
    reshade::get_config_value(runtime, kCfgSection, "NrTone", g_st.cfg.nrTone);
    reshade::get_config_value(runtime, kCfgSection, "NrDisplayStrength", g_st.cfg.nrDisplayStrength);
    reshade::get_config_value(runtime, kCfgSection, "NrExtrapolation", g_st.cfg.nrExtrapolation);
    reshade::get_config_value(runtime, kCfgSection, "NrShadowFloor", g_st.cfg.nrShadowFloor);
    reshade::get_config_value(runtime, kCfgSection, "StabAlpha", g_st.cfg.stabAlpha);
    reshade::get_config_value(runtime, kCfgSection, "StabThreshold", g_st.cfg.stabThreshold);
    reshade::get_config_value(runtime, kCfgSection, "FgMultiplier", g_st.cfg.fgMultiplier);
    g_st.cfg.fgMultiplier = std::clamp(g_st.cfg.fgMultiplier, 2, 4);
}

void SaveConfig(reshade::api::effect_runtime* runtime)
{
    reshade::set_config_value(runtime, kCfgSection, "EnableOverlay", g_st.cfg.enableOverlay);
    reshade::set_config_value(runtime, kCfgSection, "EnableNR", g_st.cfg.enableNr);
    reshade::set_config_value(runtime, kCfgSection, "EnableFG", g_st.cfg.enableFg);
    reshade::set_config_value(runtime, kCfgSection, "SplitCompare", g_st.cfg.splitCompare);
    reshade::set_config_value(runtime, kCfgSection, "EnableStabilizer", g_st.cfg.enableStabilizer);
    reshade::set_config_value(runtime, kCfgSection, "EnableHud", g_st.cfg.enableHud);
    reshade::set_config_value(runtime, kCfgSection, "DepthInverted", g_st.cfg.depthInverted);
    reshade::set_config_value(runtime, kCfgSection, "FlipMvX", g_st.cfg.flipMvX);
    reshade::set_config_value(runtime, kCfgSection, "FlipMvY", g_st.cfg.flipMvY);
    reshade::set_config_value(runtime, kCfgSection, "SyncBackpressure", g_st.cfg.syncBackpressure);
    reshade::set_config_value(runtime, kCfgSection, "FallbackFeed", g_st.cfg.fallbackFeed);
    reshade::set_config_value(runtime, kCfgSection, "MvScaleX", g_st.cfg.mvScaleX);
    reshade::set_config_value(runtime, kCfgSection, "MvScaleY", g_st.cfg.mvScaleY);
    reshade::set_config_value(runtime, kCfgSection, "NrModel", g_st.cfg.nrModel);
    reshade::set_config_value(runtime, kCfgSection, "NrInputHeight", g_st.cfg.nrInputHeight);
    reshade::set_config_value(runtime, kCfgSection, "NrStyle", g_st.cfg.nrStyle);
    reshade::set_config_value(runtime, kCfgSection, "NrIntensity", g_st.cfg.nrIntensity);
    reshade::set_config_value(runtime, kCfgSection, "NrTone", g_st.cfg.nrTone);
    reshade::set_config_value(runtime, kCfgSection, "NrDisplayStrength", g_st.cfg.nrDisplayStrength);
    reshade::set_config_value(runtime, kCfgSection, "NrExtrapolation", g_st.cfg.nrExtrapolation);
    reshade::set_config_value(runtime, kCfgSection, "NrShadowFloor", g_st.cfg.nrShadowFloor);
    reshade::set_config_value(runtime, kCfgSection, "StabAlpha", g_st.cfg.stabAlpha);
    reshade::set_config_value(runtime, kCfgSection, "StabThreshold", g_st.cfg.stabThreshold);
    reshade::set_config_value(runtime, kCfgSection, "FgMultiplier", g_st.cfg.fgMultiplier);
}

bool EnsureIpcAndEvent(reshade::api::device* dev, HWND hwnd)
{
    const DWORD pid = GetCurrentProcessId();
    if (!g_st.hMapFile)
    {
        const auto mapName = ovl::MakeIpcName(pid);
        g_st.hMapFile = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                           sizeof(ovl::IntelNrOverlayIpc), mapName.c_str());
        if (!g_st.hMapFile)
            return false;
        g_st.ipc = static_cast<ovl::IntelNrOverlayIpc*>(
            MapViewOfFile(g_st.hMapFile, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ovl::IntelNrOverlayIpc)));
        if (!g_st.ipc)
            return false;
        std::memset(g_st.ipc, 0, sizeof(ovl::IntelNrOverlayIpc));
        g_st.ipc->magic = ovl::kOverlayIpcMagic;
        g_st.ipc->version = ovl::kOverlayIpcVersion;
        g_st.ipc->gamePid = pid;
        std::snprintf(g_st.ipc->statusText, sizeof(g_st.ipc->statusText), "Waiting for %s...",
                      g_st.cfg.nativePresenter ? "Intel NR Presenter" : "OptiHost");
    }
    if (!g_st.hFrameEvent)
    {
        const auto evtName = ovl::MakeEventName(pid);
        g_st.hFrameEvent = CreateEventW(nullptr, FALSE, FALSE, evtName.c_str());
        if (!g_st.hFrameEvent)
            return false;
    }
    if (dev)
    {
        LUID luid {};
        if (!dev->get_property(reshade::api::device_properties::adapter_luid, &luid))
            return false;
        g_st.ipc->adapterLuidLow = luid.LowPart;
        g_st.ipc->adapterLuidHigh = luid.HighPart;
    }
    if (hwnd)
        g_st.ipc->gameHwnd = reinterpret_cast<uint64_t>(hwnd);
    return true;
}

void EnsurePresenterLaunched()
{
    if (g_st.hPresenterProcess)
    {
        if (WaitForSingleObject(g_st.hPresenterProcess, 0) == WAIT_TIMEOUT)
            return;
        CloseHandle(g_st.hPresenterProcess);
        g_st.hPresenterProcess = nullptr;
    }
    const DWORD now = GetTickCount();
    if (g_st.presenterSpawnRetryTick != 0 && (now - g_st.presenterSpawnRetryTick) < 3000)
        return;
    g_st.presenterSpawnRetryTick = now;

    wchar_t modPath[MAX_PATH] {};
    if (!g_st.selfModule || GetModuleFileNameW(g_st.selfModule, modPath, MAX_PATH) == 0)
        return;
    const auto dir = std::filesystem::path(modPath).parent_path() / L"Intel-NR-Suite";
    const auto nativePath = dir / L"intel_nr_presenter.exe";
    const auto optiPath = dir / L"OptiHost.exe";
    const bool useNative = g_st.cfg.nativePresenter || (!std::filesystem::exists(optiPath) && std::filesystem::exists(nativePath));
    std::filesystem::path exePath = useNative ? nativePath : optiPath;
    const char* exeLabel = useNative ? "intel_nr_presenter.exe" : "OptiHost.exe";
    if (!std::filesystem::exists(exePath))
    {
        LogFeeder(reshade::log::level::error,
                              useNative ? "intel_nr_presenter.exe not found in the installed Intel-NR-Suite directory."
                                        : "OptiHost.exe not found in the installed Intel-NR-Suite directory.");
        if (g_st.ipc)
            std::snprintf(g_st.ipc->statusText, sizeof(g_st.ipc->statusText), "%s missing", exeLabel);
        return;
    }

    const DWORD pid = GetCurrentProcessId();
    wchar_t cmdLine[512] {};
    std::swprintf(cmdLine, 512, L"\"%s\" --ipc-pid %u", exePath.c_str(), pid);

    STARTUPINFOW si {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi {};
    if (CreateProcessW(exePath.c_str(), cmdLine, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi))
    {
        CloseHandle(pi.hThread);
        g_st.hPresenterProcess = pi.hProcess;
        LogFeeder(reshade::log::level::info,
                              useNative ? "Launched intel_nr_presenter.exe (pure native NR+XeFG)."
                                        : "Launched OptiHost.exe.");
    }
    else
    {
        LogFeeder(reshade::log::level::error,
                              useNative ? "Failed to launch intel_nr_presenter.exe." : "Failed to launch OptiHost.exe.");
        if (g_st.ipc)
            std::snprintf(g_st.ipc->statusText, sizeof(g_st.ipc->statusText), "presenter launch failed");
    }
}

bool EnsureGuidePipeline(ID3D12Device* dev)
{
    if (g_st.dev.Get() == dev && g_st.guideRoot && g_st.guidePso)
        return true;

    g_st.ReleaseDevice();
    g_st.dev = dev;

    auto compileFn = GetSystemD3DCompile();
    auto serializeFn = GetD3D12SerializeRootSig();
    if (!compileFn || !serializeFn)
    {
        LogFeeder(reshade::log::level::error, "System32 d3dcompiler_47.dll / d3d12.dll unavailable.");
        return false;
    }

    ComPtr<ID3DBlob> csBlob, errBlob, rsBlob;
    if (FAILED(compileFn(kGuidePrepareHlsl, std::strlen(kGuidePrepareHlsl), "GuidePrepare.hlsl", nullptr, nullptr,
                         "main", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &csBlob, &errBlob)))
    {
        LogFeeder(reshade::log::level::error, "GuidePrepare.hlsl compile failed.");
        return false;
    }

    D3D12_DESCRIPTOR_RANGE ranges[2] {};
    ranges[0] = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0 };
    ranges[1] = { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 0 };
    D3D12_ROOT_PARAMETER rp[3] {};
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[0].DescriptorTable = { 1, &ranges[0] };
    rp[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rp[1].DescriptorTable = { 1, &ranges[1] };
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[2].Constants = { 0, 0, 8 };
    D3D12_ROOT_SIGNATURE_DESC rsd {};
    rsd.NumParameters = 3;
    rsd.pParameters = rp;

    if (FAILED(serializeFn(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &errBlob)) ||
        FAILED(dev->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                        IID_PPV_ARGS(&g_st.guideRoot))))
        return false;

    D3D12_COMPUTE_PIPELINE_STATE_DESC pd {};
    pd.pRootSignature = g_st.guideRoot.Get();
    pd.CS = { csBlob->GetBufferPointer(), csBlob->GetBufferSize() };
    if (FAILED(dev->CreateComputePipelineState(&pd, IID_PPV_ARGS(&g_st.guidePso))))
        return false;

    return true;
}

bool CreateSharedTexture(ID3D12Device* dev, uint32_t w, uint32_t h, DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags,
                         const std::wstring& name, ComPtr<ID3D12Resource>& outRes, HANDLE& outHandle)
{
    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Format = fmt;
    desc.Flags = flags | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;

    D3D12_HEAP_PROPERTIES hp {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    if (FAILED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_SHARED, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                            IID_PPV_ARGS(&outRes))))
        return false;

    if (FAILED(dev->CreateSharedHandle(outRes.Get(), nullptr, GENERIC_ALL, name.c_str(), &outHandle)))
        return false;

    return true;
}

bool EnsureSharedRing(ID3D12Device* dev, uint32_t w, uint32_t h, DXGI_FORMAT fmt)
{
    if (!EnsureGuidePipeline(dev))
        return false;

    if (g_st.curWidth == w && g_st.curHeight == h && g_st.curFormat == fmt && g_st.gameDoneFence &&
        g_st.presenterDoneFence && g_st.slots[0].sharedColor)
        return true;

    g_st.ReleaseSharedRing();
    const DWORD pid = GetCurrentProcessId();
    const uint32_t gen = ++g_st.resourceGen;

    if (FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&g_st.gameDoneFence))) ||
        FAILED(dev->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&g_st.presenterDoneFence))))
    {
        g_st.ReleaseSharedRing();
        return false;
    }

    if (FAILED(dev->CreateSharedHandle(g_st.gameDoneFence.Get(), nullptr, GENERIC_ALL,
                                       ovl::MakeFenceName(pid, gen, false).c_str(), &g_st.hGameDoneFence)) ||
        FAILED(dev->CreateSharedHandle(g_st.presenterDoneFence.Get(), nullptr, GENERIC_ALL,
                                       ovl::MakeFenceName(pid, gen, true).c_str(), &g_st.hPresenterDoneFence)))
    {
        g_st.ReleaseSharedRing();
        return false;
    }

    for (uint32_t i = 0; i < ovl::kOverlaySlots; ++i)
    {
        auto& s = g_st.slots[i];
        if (FAILED(dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.alloc))) ||
            FAILED(dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.alloc.Get(), nullptr,
                                          IID_PPV_ARGS(&s.list))) ||
            FAILED(s.list->Close()))
        {
            g_st.ReleaseSharedRing();
            return false;
        }
        D3D12_DESCRIPTOR_HEAP_DESC hd {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 4;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if (FAILED(dev->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.heap))))
        {
            g_st.ReleaseSharedRing();
            return false;
        }

        if (!CreateSharedTexture(dev, w, h, fmt, D3D12_RESOURCE_FLAG_NONE,
                                 ovl::MakeTexName(pid, gen, L"Color", i), s.sharedColor, s.hSharedColor) ||
            !CreateSharedTexture(dev, w, h, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                 ovl::MakeTexName(pid, gen, L"Mv", i), s.sharedMv, s.hSharedMv) ||
            !CreateSharedTexture(dev, w, h, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                 ovl::MakeTexName(pid, gen, L"Depth", i), s.sharedDepth, s.hSharedDepth) ||
            !CreateSharedTexture(dev, w, h, fmt, D3D12_RESOURCE_FLAG_NONE,
                                 ovl::MakeTexName(pid, gen, L"PreUi", i), s.sharedPreUi, s.hSharedPreUi) ||
            !CreateSharedTexture(dev, w, h, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_NONE,
                                 ovl::MakeTexName(pid, gen, L"Mask", i), s.sharedMask, s.hSharedMask))
        {
            g_st.ReleaseSharedRing();
            return false;
        }
    }

    g_st.curWidth = w;
    g_st.curHeight = h;
    g_st.curFormat = fmt;
    if (g_st.ipc)
    {
        InterlockedIncrement(reinterpret_cast<volatile long*>(&g_st.ipc->reserved0));
        g_st.ipc->width = w;
        g_st.ipc->height = h;
        g_st.ipc->dxgiFormat = static_cast<uint32_t>(fmt);
        g_st.ipc->resourceGen = gen;
        InterlockedExchange64(&g_st.ipc->frameSeq, 0);
        InterlockedIncrement(reinterpret_cast<volatile long*>(&g_st.ipc->reserved0));
    }
    return true;
}

void RefreshHandles(reshade::api::effect_runtime* runtime)
{
    g_st.dlss5Tech = runtime->find_technique("DLSS5_Feed.fx", "DLSS5_Feed");
    if (g_st.dlss5Tech == 0)
        g_st.dlss5Tech = runtime->find_technique(nullptr, "DLSS5_Feed");
    g_st.vortTech = runtime->find_technique("vort_Motion.fx", "vort_MotionEffects");
    if (g_st.vortTech == 0)
        g_st.vortTech = runtime->find_technique(nullptr, "vort_MotionEffects");
    g_st.mvVar = runtime->find_texture_variable(nullptr, "DLSS5_MV");
    g_st.depthVar = runtime->find_texture_variable(nullptr, "DLSS5_Depth");
    g_st.preUiVar = runtime->find_texture_variable(nullptr, "IntelNR_PreUiColor");
    g_st.maskVar = runtime->find_texture_variable(nullptr, "DLSS5_Mask");
    g_st.depthAvailableVar = runtime->find_uniform_variable(nullptr, "DLSS5_DepthAvailable");
}

bool BackpressureEnabled()
{
    const auto setting = g_st.ipc->reserved1;
    return setting == 0 ? g_st.cfg.syncBackpressure : setting == 2;
}

void CommitFrameMetadata(uint64_t nextSeq, uint32_t slotIdx, bool hasMv, bool hasDepth, bool hasPreUi, bool hasMask,
                         bool flipInBytes = true, float jitterX = 0.0f, float jitterY = 0.0f)
{
    const bool flatDepth = !hasDepth;
    const auto nowTp = std::chrono::steady_clock::now();
    float dtMs = 16.6667f;
    if (g_st.haveFrameTp)
        dtMs = std::clamp(std::chrono::duration<float, std::milli>(nowTp - g_st.lastFrameTp).count(), 1.0f, 100.0f);
    g_st.lastFrameTp = nowTp;
    g_st.haveFrameTp = true;

    uint32_t flags = ovl::OVL_FLAG_NONE;
    if (g_st.cfg.enableOverlay) flags |= ovl::OVL_FLAG_ENABLE_OVERLAY;
    if (g_st.cfg.enableNr) flags |= ovl::OVL_FLAG_ENABLE_NR;
    if (g_st.cfg.enableFg) flags |= ovl::OVL_FLAG_ENABLE_FG;
    if (g_st.cfg.depthInverted) flags |= ovl::OVL_FLAG_DEPTH_INVERTED;
    if (hasMv) flags |= ovl::OVL_FLAG_HAS_MV;
    if (hasDepth) flags |= ovl::OVL_FLAG_HAS_DEPTH;
    if (hasPreUi) flags |= ovl::OVL_FLAG_HAS_PRE_UI;
    if (hasMask) flags |= ovl::OVL_FLAG_HAS_UI_MASK;
    if (flatDepth) flags |= ovl::OVL_FLAG_FLAT_DEPTH;
    if (g_st.colorSpace == reshade::api::color_space::hdr10_pq) flags |= ovl::OVL_FLAG_HDR_PQ;
    else if (g_st.colorSpace == reshade::api::color_space::scrgb) flags |= ovl::OVL_FLAG_HDR_SCRGB;
    if (g_st.resetNext.exchange(false)) flags |= ovl::OVL_FLAG_RESET_HISTORY;
    if (g_st.cfg.flipMvX) flags |= ovl::OVL_FLAG_FLIP_MV_X;
    if (g_st.cfg.flipMvY) flags |= ovl::OVL_FLAG_FLIP_MV_Y;
    if (BackpressureEnabled()) flags |= ovl::OVL_FLAG_SYNC_BACKPRESSURE;
    if (g_st.cfg.splitCompare) flags |= ovl::OVL_FLAG_SPLIT_COMPARE;
    if (g_st.cfg.enableStabilizer) flags |= ovl::OVL_FLAG_ENABLE_STABILIZER;
    if (g_st.cfg.enableHud) flags |= ovl::OVL_FLAG_ENABLE_HUD;
    if (g_st.reNative || g_st.cfg.reFrameworkFeed) flags |= ovl::OVL_FLAG_RE_NATIVE;
    if (g_st.cfg.reFrameworkFeed) flags |= ovl::OVL_FLAG_RE_VIA_RESHADE;

    auto* ipc = g_st.ipc;
    InterlockedIncrement(reinterpret_cast<volatile long*>(&ipc->reserved0));
    ipc->slotIndex = slotIdx;
    ipc->flags = flags;
    ipc->frameTimeMs = dtMs;
    ipc->jitterX = jitterX;
    ipc->jitterY = jitterY;
    ipc->mvScaleX = g_st.cfg.mvScaleX * (!flipInBytes && g_st.cfg.flipMvX ? -1.0f : 1.0f);
    ipc->mvScaleY = g_st.cfg.mvScaleY * (!flipInBytes && g_st.cfg.flipMvY ? -1.0f : 1.0f);
    ipc->nrModel = g_st.cfg.nrModel ? 1u : 0u;
    ipc->nrInputHeight = static_cast<uint32_t>(std::max(0, g_st.cfg.nrInputHeight));
    ipc->nrStyle = static_cast<uint32_t>(std::clamp(g_st.cfg.nrStyle, 0, 2));
    ipc->nrIntensity = g_st.cfg.nrIntensity;
    ipc->nrTone = g_st.cfg.nrTone;
    ipc->nrDisplayStrength = g_st.cfg.nrDisplayStrength;
    ipc->nrExtrapolation = std::clamp(g_st.cfg.nrExtrapolation, 1.0f, 4.0f);
    ipc->nrShadowFloor = std::clamp(g_st.cfg.nrShadowFloor, 0.0f, 1.0f);
    ipc->stabAlpha = std::clamp(g_st.cfg.stabAlpha, 0.0f, 0.95f);
    ipc->stabThreshold = std::clamp(g_st.cfg.stabThreshold, 0.02f, 1.0f);
    ipc->fgInterpCount = static_cast<uint32_t>(std::clamp(g_st.cfg.fgMultiplier - 1, 1, 3));
    InterlockedExchange64(&ipc->frameSeq, static_cast<long long>(nextSeq));
    InterlockedIncrement(reinterpret_cast<volatile long*>(&ipc->reserved0));
    SetEvent(g_st.hFrameEvent);
}

reshade::api::resource GetTextureResource(reshade::api::effect_runtime* runtime,
                                        reshade::api::effect_texture_variable variable)
{
    reshade::api::resource_view view{0};
    if (variable != 0) runtime->get_texture_binding(variable, &view, nullptr);
    return view.handle ? runtime->get_device()->get_resource_from_view(view) : reshade::api::resource{0};
}
bool HasSourceDepth(reshade::api::effect_runtime* runtime)
{
    bool available = !g_st.cfg.flatDepth;
    if (available && g_st.depthAvailableVar != 0)
        runtime->get_uniform_value_bool(g_st.depthAvailableVar, &available, 1);
    return available;
}

void RecordGuides(ID3D12Device* d3dDev, SlotRing& slot, ID3D12Resource* mvRes, ID3D12Resource* depthRes,
                  uint32_t width, uint32_t height, bool nativeInputs = false)
{
    const UINT inc = d3dDev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    auto cpuH = [&](UINT i)
    {
        auto h = slot.heap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += SIZE_T(i) * inc;
        return h;
    };

    D3D12_SHADER_RESOURCE_VIEW_DESC mvSrvDesc {};
    mvSrvDesc.Format = mvRes ? mvRes->GetDesc().Format : DXGI_FORMAT_R16G16_FLOAT;
    mvSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    mvSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    mvSrvDesc.Texture2D.MipLevels = 1;
    d3dDev->CreateShaderResourceView(mvRes, &mvSrvDesc, cpuH(0));

    D3D12_SHADER_RESOURCE_VIEW_DESC depthSrvDesc {};
    depthSrvDesc.Format = depthRes ? NormalizeDepthSrvFormat(depthRes->GetDesc().Format) : DXGI_FORMAT_R32_FLOAT;
    depthSrvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    depthSrvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    depthSrvDesc.Texture2D.MipLevels = 1;
    d3dDev->CreateShaderResourceView(depthRes, &depthSrvDesc, cpuH(1));

    D3D12_UNORDERED_ACCESS_VIEW_DESC mvUavDesc {};
    mvUavDesc.Format = DXGI_FORMAT_R16G16_FLOAT;
    mvUavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    d3dDev->CreateUnorderedAccessView(slot.sharedMv.Get(), nullptr, &mvUavDesc, cpuH(2));

    D3D12_UNORDERED_ACCESS_VIEW_DESC depthUavDesc {};
    depthUavDesc.Format = DXGI_FORMAT_R32_FLOAT;
    depthUavDesc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    d3dDev->CreateUnorderedAccessView(slot.sharedDepth.Get(), nullptr, &depthUavDesc, cpuH(3));

    const bool hasMv = mvRes != nullptr;
    const bool hasDepth = depthRes != nullptr;
    const bool flatDepth = !hasDepth;

    if (hasMv && !nativeInputs)
        Barrier(slot.list.Get(), mvRes, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    if (hasDepth && !nativeInputs)
        Barrier(slot.list.Get(), depthRes, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    Barrier(slot.list.Get(), slot.sharedMv.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    Barrier(slot.list.Get(), slot.sharedDepth.Get(), D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

    ID3D12DescriptorHeap* heaps[] = { slot.heap.Get() };
    slot.list->SetDescriptorHeaps(1, heaps);
    slot.list->SetComputeRootSignature(g_st.guideRoot.Get());
    auto gpuBase = slot.heap->GetGPUDescriptorHandleForHeapStart();
    slot.list->SetComputeRootDescriptorTable(0, gpuBase);
    gpuBase.ptr += 2 * UINT64(inc);
    slot.list->SetComputeRootDescriptorTable(1, gpuBase);
    const uint32_t gConsts[8] = {
        width,
        height,
        hasMv ? 1u : 0u,
        hasDepth ? 1u : 0u,
        flatDepth ? 1u : 0u,
        g_st.cfg.flipMvX ? 1u : 0u,
        g_st.cfg.flipMvY ? 1u : 0u,
        0u,
    };
    slot.list->SetComputeRoot32BitConstants(2, 8, gConsts, 0);
    slot.list->SetPipelineState(g_st.guidePso.Get());
    slot.list->Dispatch((width + 7) / 8, (height + 7) / 8, 1);

    Barrier(slot.list.Get(), slot.sharedMv.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    Barrier(slot.list.Get(), slot.sharedDepth.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_COMMON);

    if (hasMv && !nativeInputs)
        Barrier(slot.list.Get(), mvRes, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    if (hasDepth && !nativeInputs)
        Barrier(slot.list.Get(), depthRes, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
}

void PublishFrame(reshade::api::effect_runtime* runtime, bool hasShaderGuides, bool wantMv)
{
    if (!runtime || !runtime->get_hwnd())
        return;

    auto* rDev = runtime->get_device();
    auto* rQueue = runtime->get_command_queue();
    if (!rDev || !rQueue)
        return;

    HWND hwnd = static_cast<HWND>(runtime->get_hwnd());
    if (rDev->get_api() != reshade::api::device_api::d3d12)
    {
        const auto api = rDev->get_api();
        if (api != reshade::api::device_api::d3d10 && api != reshade::api::device_api::d3d11 &&
            api != reshade::api::device_api::vulkan) return; // DX9 is intentionally routed through DXVK.
        std::lock_guard lock(g_st.mu);
        LoadConfig(runtime);
        g_st.activeRuntime = runtime;
        if (!EnsureIpcAndEvent(rDev, hwnd)) return;
        EnsurePresenterLaunched();
        cross_feed::Guides guides{};
        if (hasShaderGuides)
        {
            if (wantMv) guides.motion = GetTextureResource(runtime, g_st.mvVar);
            if (HasSourceDepth(runtime)) guides.depth = GetTextureResource(runtime, g_st.depthVar);
            if (g_st.cfg.feedPreUi) guides.preUi = GetTextureResource(runtime, g_st.preUiVar);
            if (g_st.cfg.feedMask) guides.mask = GetTextureResource(runtime, g_st.maskVar);
        }
        guides.flatDepth = !HasSourceDepth(runtime);
        cross_feed::Published published{};
        const uint64_t nextSeq = g_st.frameSeq + 1;
        if (!cross_feed::Publish(runtime, guides, g_st.ipc, g_st.resourceGen, nextSeq, published)) return;
        g_st.frameSeq = nextSeq;
        CommitFrameMetadata(nextSeq, published.slot, published.motion, published.depth, published.preUi, published.mask, false);
        return;
    }
    auto* d3dDev = reinterpret_cast<ID3D12Device*>(rDev->get_native());
    auto* d3dQueue = reinterpret_cast<ID3D12CommandQueue*>(rQueue->get_native());
    if (!d3dDev || !d3dQueue)
        return;

    const auto bbRes = runtime->get_current_back_buffer();
    if (bbRes.handle == 0)
        return;
    auto* backbuffer = reinterpret_cast<ID3D12Resource*>(bbRes.handle);
    const auto bbDesc = backbuffer->GetDesc();
    const DXGI_FORMAT normFmt = NormalizeBackbufferFormat(bbDesc.Format);
    if (bbDesc.Width < 320 || bbDesc.Height < 240 || !IsSupportedColorFormat(normFmt))
        return;

    std::lock_guard lock(g_st.mu);
    LoadConfig(runtime);
    g_st.activeRuntime = runtime;

    if (!EnsureIpcAndEvent(rDev, hwnd))
        return;
    EnsurePresenterLaunched();

    if (!EnsureSharedRing(d3dDev, static_cast<uint32_t>(bbDesc.Width), bbDesc.Height, normFmt))
        return;

    ID3D12Resource* mvRes = nullptr;
    ID3D12Resource* depthRes = nullptr;
    ID3D12Resource* preUiRes = nullptr;
    ID3D12Resource* maskRes = nullptr;
    if (hasShaderGuides)
    {
        if (wantMv && g_st.mvVar != 0)
        {
            reshade::api::resource_view mvSrv { 0 };
            runtime->get_texture_binding(g_st.mvVar, &mvSrv, nullptr);
            if (mvSrv.handle != 0)
                mvRes = reinterpret_cast<ID3D12Resource*>(rDev->get_resource_from_view(mvSrv).handle);
        }
        if (g_st.depthVar != 0 && HasSourceDepth(runtime))
        {
            reshade::api::resource_view dSrv { 0 };
            runtime->get_texture_binding(g_st.depthVar, &dSrv, nullptr);
            if (dSrv.handle != 0)
                depthRes = reinterpret_cast<ID3D12Resource*>(rDev->get_resource_from_view(dSrv).handle);
        }
        if (g_st.cfg.feedPreUi)
            preUiRes = reinterpret_cast<ID3D12Resource*>(GetTextureResource(runtime, g_st.preUiVar).handle);
        if (g_st.cfg.feedMask)
            maskRes = reinterpret_cast<ID3D12Resource*>(GetTextureResource(runtime, g_st.maskVar).handle);
    }
    const auto compatible = [&](ID3D12Resource* resource, DXGI_FORMAT format)
    {
        if (!resource) return false;
        const auto desc = resource->GetDesc();
        return desc.Width == bbDesc.Width && desc.Height == bbDesc.Height && desc.SampleDesc.Count == 1 &&
               NormalizeBackbufferFormat(desc.Format) == format;
    };
    if (!compatible(preUiRes, normFmt)) preUiRes = nullptr;
    if (!compatible(maskRes, DXGI_FORMAT_R8_UNORM)) maskRes = nullptr;

    const uint64_t nextSeq = g_st.frameSeq + 1;
    const uint32_t slotIdx = static_cast<uint32_t>((nextSeq - 1) % ovl::kOverlaySlots);
    auto& slot = g_st.slots[slotIdx];

    if (!g_st.waitEvent)
        g_st.waitEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    if (slot.submittedSeq > 0)
    {
        const DWORD waitMs = BackpressureEnabled() ? 100u : 0u;
        if (!WaitFenceCpu(g_st.presenterDoneFence.Get(), slot.submittedSeq, waitMs, g_st.waitEvent) ||
            !WaitFenceCpu(g_st.gameDoneFence.Get(), slot.submittedSeq, waitMs, g_st.waitEvent))
            return;
    }

    rQueue->flush_immediate_command_list();

    if (FAILED(slot.alloc->Reset()) || FAILED(slot.list->Reset(slot.alloc.Get(), nullptr)))
        return;

    RecordGuides(d3dDev, slot, mvRes, depthRes, static_cast<uint32_t>(bbDesc.Width), bbDesc.Height);

    // Copy ReShade backbuffer -> sharedColor[slot], returning both resources to their baseline states
    Barrier(slot.list.Get(), backbuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Barrier(slot.list.Get(), slot.sharedColor.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    slot.list->CopyResource(slot.sharedColor.Get(), backbuffer);
    Barrier(slot.list.Get(), slot.sharedColor.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    Barrier(slot.list.Get(), backbuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    const auto copyOptional = [&](ID3D12Resource* source, ID3D12Resource* output)
    {
        if (!source) return;
        Barrier(slot.list.Get(), source, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        Barrier(slot.list.Get(), output, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        slot.list->CopyResource(output, source);
        Barrier(slot.list.Get(), output, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        Barrier(slot.list.Get(), source, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
    };
    copyOptional(preUiRes, slot.sharedPreUi.Get());
    copyOptional(maskRes, slot.sharedMask.Get());

    if (FAILED(slot.list->Close()))
        return;

    ID3D12CommandList* cmd = slot.list.Get();
    d3dQueue->ExecuteCommandLists(1, &cmd);
    if (FAILED(d3dQueue->Signal(g_st.gameDoneFence.Get(), nextSeq))) return;
    g_st.frameSeq = nextSeq;
    slot.submittedSeq = nextSeq;

    CommitFrameMetadata(nextSeq, slotIdx, mvRes != nullptr, depthRes != nullptr, preUiRes != nullptr, maskRes != nullptr);
}

void OnInitSwapchain(reshade::api::swapchain* swapchain, bool)
{
    if (!swapchain || !swapchain->get_hwnd())
        return;
    std::lock_guard lock(g_st.mu);
    g_st.colorSpace = swapchain->get_color_space();
    g_st.resetNext.store(true);
}

void OnDestroyRuntime(reshade::api::effect_runtime* runtime)
{
    {
        std::lock_guard lock(g_st.mu);
        if (runtime != g_st.activeRuntime)
            return;
        g_st.activeRuntime = nullptr;
        if (g_st.cfg.nativePresenter)
        {
            // Runtime recreation can accompany a fullscreen or backbuffer transition.
            // Keep the Presenter and IPC alive while the new producer imports are prepared.
            g_st.ReleaseDevice();
            cross_feed::Shutdown();
            g_st.sawDlss5Tech = false;
            g_st.resetNext.store(true);
            return;
        }
    }
    g_st.ShutdownAll();
}

void OnReloadedEffects(reshade::api::effect_runtime* runtime)
{
    if (!runtime || !runtime->get_hwnd())
        return;
    std::lock_guard lock(g_st.mu);
    LoadConfig(runtime);
    RefreshHandles(runtime);
}

#ifdef _WIN64
void OnInitReRuntime(reshade::api::effect_runtime* runtime)
{
    if (!runtime || !runtime->get_hwnd() || runtime->get_device()->get_api() != reshade::api::device_api::d3d12)
        return;
    std::lock_guard lock(g_st.mu);
    LoadConfig(runtime);
    if (g_st.cfg.reFrameworkFeed)
        g_st.activeRuntime = runtime;
}
#endif

void OnRenderTechnique(reshade::api::effect_runtime* runtime, reshade::api::effect_technique technique,
                       reshade::api::command_list*, reshade::api::resource_view, reshade::api::resource_view)
{
    if (technique == 0 || !runtime || !runtime->get_hwnd())
        return;
    std::lock_guard lock(g_st.mu);
    if (g_st.dlss5Tech != 0 && technique == g_st.dlss5Tech)
        g_st.sawDlss5Tech = true;
}

void OnFinishEffects(reshade::api::effect_runtime* runtime, reshade::api::command_list*, reshade::api::resource_view,
                     reshade::api::resource_view)
{
    if (!runtime || !runtime->get_hwnd())
        return;
    bool hasGuides = false;
    bool fallback = false;
    bool wantMv = false;
    {
        std::lock_guard lock(g_st.mu);
        hasGuides = g_st.sawDlss5Tech;
        g_st.sawDlss5Tech = false;
        LoadConfig(runtime);
        if (g_st.cfg.reFrameworkFeed)
            return; // The RE callback supplies the original frame, not the ReShade backbuffer.
        fallback = g_st.cfg.fallbackFeed;
        const auto flowMode = g_st.ipc ? g_st.ipc->reserved2 : 0u;
        const bool vortActive = g_st.vortTech != 0 && runtime->get_technique_state(g_st.vortTech);
        if (flowMode == 2 || flowMode == 4)
        {
            if (vortActive)
                runtime->set_technique_state(g_st.vortTech, false);
        }
        else if (flowMode == 3)
        {
            if (g_st.vortTech != 0 && !vortActive)
                runtime->set_technique_state(g_st.vortTech, true);
            if (g_st.dlss5Tech != 0 && !runtime->get_technique_state(g_st.dlss5Tech))
                runtime->set_technique_state(g_st.dlss5Tech, true);
            // The techniques enabled here first produce guides in the next effect pass.
            wantMv = vortActive;
        }
        else
        {
            wantMv = g_st.cfg.feedMv && (g_st.vortTech == 0 || vortActive);
        }
    }
    if (hasGuides || fallback)
        PublishFrame(runtime, hasGuides, wantMv);
}

void OnDrawOverlay(reshade::api::effect_runtime* runtime)
{
    if (runtime && !runtime->get_hwnd())
    {
        ImGui::TextDisabled("Windowless composition swapchain (ignored)");
        return;
    }

    std::lock_guard lock(g_st.mu);
    LoadConfig(runtime);

    // Signal the presenter to auto-hide while the ReShade overlay is actively open
    if (g_st.ipc)
        InterlockedExchange64(&g_st.ipc->reshadeMenuTick, static_cast<long long>(GetTickCount64()));

    if (g_st.ipc)
    {
        const ULONGLONG nowTick = GetTickCount64();
        const ULONGLONG aliveTick = static_cast<ULONGLONG>(
            InterlockedCompareExchange64(&g_st.ipc->presenterAliveTick, 0, 0));
        const bool alive = g_st.ipc->presenterPid != 0 && aliveTick != 0 &&
                           (nowTick <= aliveTick || (nowTick - aliveTick) < 2000);
        ImGui::Text("%s: %s (PID %u) | Overlay: %s",
                    g_st.cfg.nativePresenter ? "Intel NR Presenter" : "OptiHost",
                    alive ? "Connected" : "Waiting/Disconnected", g_st.ipc->presenterPid,
                    g_st.ipc->overlayVisible ? "VISIBLE" : "HIDDEN");
        ImGui::Text("Status: %s", g_st.ipc->statusText);
        ImGui::TextDisabled("Fed: %llu | Presented: %lld | NR: %lld (rc=%d) | FG: %lld (res=%d, active=%u)",
                            static_cast<unsigned long long>(g_st.frameSeq),
                            static_cast<long long>(g_st.ipc->presenterFrames),
                            static_cast<long long>(g_st.ipc->nrFrames), g_st.ipc->lastNrRc,
                            static_cast<long long>(g_st.ipc->fgFrames), g_st.ipc->lastFgResult,
                            g_st.ipc->fgActive);
        ImGui::TextDisabled("NR Diff: mean=%.2f max=%.1f / 255", g_st.ipc->nrMeanDiff, g_st.ipc->nrMaxDiff);
        ImGui::TextDisabled("FPS: %.1f (Base %.1f) | FG: %.2f ms (Base %.2f ms)",
                            g_st.ipc->outFps, g_st.ipc->baseFps, g_st.ipc->outFrameMs, g_st.ipc->baseFrameMs);
    }
    else
    {
        ImGui::TextDisabled("IPC not initialized yet (waiting for a supported source frame).");
    }

    ImGui::Separator();
    if (g_st.cfg.reFrameworkFeed)
    {
        ImGui::TextDisabled("REFramework source: scene color, native motion vectors, depth and jitter.");
        return;
    }
    ImGui::TextColored(ImVec4(0.45f, 0.90f, 1.00f, 1.0f),
                       "Press [Insert] in-game to open the unified Intel NR + XeFG Control Panel.");
    ImGui::TextDisabled("[Insert] opens OptiScaler in OptiHost; [Home] opens ReShade.");
    ImGui::Spacing();
    bool changed = false;
    changed |= ImGui::Checkbox("Fallback Without DLSS5_Feed.fx", &g_st.cfg.fallbackFeed);
    if (changed)
        SaveConfig(runtime);
}
} // namespace

#ifdef _WIN64
#include "re_engine_feeder.inc"
#endif

BOOL APIENTRY DllMain(HMODULE hModule, DWORD fdwReason, LPVOID)
{
    switch (fdwReason)
    {
    case DLL_PROCESS_ATTACH:
    {
#ifdef _WIN64
        g_st.reNative = IsReEngineModule(hModule);
        if (g_st.reNative)
        {
            g_st.selfModule = hModule;
            return TRUE;
        }
#endif
        wchar_t hostPath[MAX_PATH] {};
        if (GetModuleFileNameW(nullptr, hostPath, MAX_PATH) > 0)
        {
            const wchar_t* fname = std::wcsrchr(hostPath, L'\\');
            fname = fname ? (fname + 1) : hostPath;
            if (_wcsicmp(fname, L"OptiHost.exe") == 0 || _wcsicmp(fname, L"intel_nr_presenter.exe") == 0)
                return FALSE;
        }
        g_st.selfModule = hModule;
        if (!reshade::register_addon(hModule))
            return FALSE;
        cross_feed::InstallVulkanWatch();
        reshade::register_event<reshade::addon_event::init_swapchain>(&OnInitSwapchain);
#ifdef _WIN64
        reshade::register_event<reshade::addon_event::init_effect_runtime>(&OnInitReRuntime);
#endif
        reshade::register_event<reshade::addon_event::reshade_reloaded_effects>(&OnReloadedEffects);
        reshade::register_event<reshade::addon_event::reshade_render_technique>(&OnRenderTechnique);
        reshade::register_event<reshade::addon_event::reshade_finish_effects>(&OnFinishEffects);
        reshade::register_event<reshade::addon_event::destroy_effect_runtime>(&OnDestroyRuntime);
        reshade::register_overlay(nullptr, &OnDrawOverlay);
        break;
    }
    case DLL_PROCESS_DETACH:
        if (g_st.reNative)
        {
            if (g_st.ipc)
                InterlockedExchange(reinterpret_cast<volatile long*>(&g_st.ipc->shutdownRequested), 1);
            if (g_st.hFrameEvent)
                SetEvent(g_st.hFrameEvent);
            break;
        }
        reshade::unregister_addon(hModule);
        g_st.ShutdownAll();
        cross_feed::UninstallVulkanWatch();
        break;
    }
    return TRUE;
}


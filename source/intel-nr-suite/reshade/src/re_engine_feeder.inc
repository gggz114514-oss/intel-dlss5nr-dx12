// PDPerfPlugin ABI used by REFramework pd-upscaler. The Presenter receives the
// original inputs. REFramework's required game output gets an ordinary D3D blit.
#include <cmath>
#include <d3d11.h>

namespace
{
struct PdInit
{
    int id, method, quality, displayWidth, displayHeight, format;
    bool hdr, depthInverted, yAxisInverted, jitteredMv, sharpening, autoExposure;
};

struct PdCoordinates { uint32_t x, y; };

struct PdFrame
{
    int id;
    void *color, *motion, *depth, *mask, *resolvedColor, *destination;
    float width, height, sharpness, jitterX, jitterY, mvScaleX, mvScaleY;
    bool reset;
    float nearPlane, farPlane, verticalFov;
    bool execute;
    void* commandList;
    PdCoordinates colorBase, depthBase, motionBase;
};
static_assert(sizeof(PdInit) == 32 && offsetof(PdFrame, commandList) == 104 && sizeof(PdFrame) == 136);

using PdLog = void (*)(char*, int);
PdLog reLog = nullptr;
ComPtr<ID3D12CommandQueue> reQueue;
bool reNeedsReset = true;
bool reUseReshade = false;
uint64_t reFrameCount = 0;
uint64_t reWaitCount = 0;
uint64_t reDropCount = 0;
uint64_t reSkipPreviewCount = 0;

using ReShadeReFrame = void (__stdcall *)(ID3D12CommandQueue*, const PdFrame*, bool, bool);

bool IsReEngineModule(HMODULE module)
{
    wchar_t path[MAX_PATH] {};
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    if (!length || length >= MAX_PATH)
        return false;
    const auto* leaf = std::wcsrchr(path, L'\\');
    return _wcsicmp(leaf ? leaf + 1 : path, L"PDPerfPlugin.dll") == 0;
}

void LogReFrame(const char* message)
{
    char line[224] {};
    const int size = std::snprintf(line, sizeof(line), "[Intel NR RE native] %s", message);
    if (reLog && size > 0)
        reLog(line, static_cast<int>(std::strlen(line)));
    else
        OutputDebugStringA(line);
}

void LogReFeedCounters()
{
    char line[160] {};
    std::snprintf(line, sizeof(line), "Feed stats frames=%llu waits=%llu drops=%llu skippedPreviews=%llu",
                  static_cast<unsigned long long>(reFrameCount), static_cast<unsigned long long>(reWaitCount),
                  static_cast<unsigned long long>(reDropCount), static_cast<unsigned long long>(reSkipPreviewCount));
    if (g_st.reNative)
        LogReFrame(line);
    else
        LogFeeder(reshade::log::level::info, line);
}

bool RePresenterIsRunning()
{
    return g_st.hPresenterProcess && WaitForSingleObject(g_st.hPresenterProcess, 0) == WAIT_TIMEOUT;
}

bool RePresenterHeartbeatIsFresh()
{
    if (!g_st.ipc || g_st.ipc->presenterFrames <= 0)
        return false;
    const ULONGLONG alive = static_cast<ULONGLONG>(
        InterlockedCompareExchange64(&g_st.ipc->presenterAliveTick, 0, 0));
    if (!alive)
        return false;
    const ULONGLONG now = GetTickCount64();
    return now <= alive || (now - alive) < 1500;
}

HWND FindReGameWindow()
{
    HWND window = nullptr;
    EnumWindows([](HWND candidate, LPARAM result) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(candidate, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(candidate) || GetWindow(candidate, GW_OWNER))
            return TRUE;
        *reinterpret_cast<HWND*>(result) = candidate;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&window));
    return window;
}

bool ValidReInput(const D3D12_RESOURCE_DESC& desc, uint32_t width, uint32_t height)
{
    return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.DepthOrArraySize == 1 &&
           desc.SampleDesc.Count == 1 && desc.Width >= width && desc.Height >= height;
}

#include "re_engine_preview.inc"

void PublishReFrame(ID3D12CommandQueue* queue, const PdFrame& frame, HWND window)
{
    if (!queue || frame.id != 1 || !frame.execute || !frame.color || !frame.motion || !frame.depth)
        return;
    if (reFrameCount && reFrameCount % 300 == 0)
        LogReFeedCounters();
    ++reFrameCount;
    if (!(frame.width >= 1 && frame.height >= 1 && frame.width <= D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
          frame.height <= D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) ||
        frame.colorBase.x || frame.colorBase.y || frame.motionBase.x || frame.motionBase.y ||
        frame.depthBase.x || frame.depthBase.y)
        return;

    auto* color = static_cast<ID3D12Resource*>(frame.color);
    auto* motion = static_cast<ID3D12Resource*>(frame.motion);
    auto* depth = static_cast<ID3D12Resource*>(frame.depth);
    const auto width = static_cast<uint32_t>(frame.width);
    const auto height = static_cast<uint32_t>(frame.height);
    const auto c = color->GetDesc(), m = motion->GetDesc(), d = depth->GetDesc();
    const DXGI_FORMAT format = NormalizeBackbufferFormat(c.Format);
    if (!ValidReInput(c, width, height) || !ValidReInput(m, width, height) || !ValidReInput(d, width, height) ||
        !IsSupportedColorFormat(format) || ((m.Flags | d.Flags) & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE))
    {
        static bool logged = false;
        if (!logged)
        {
            char line[170] {};
            std::snprintf(line, sizeof(line), "Unsupported inputs: render=%ux%u, color/motion/depth formats=%u/%u/%u.",
                          width, height, c.Format, m.Format, d.Format);
            LogReFrame(line);
            const auto logInput = [&](const char* name, const D3D12_RESOURCE_DESC& desc) {
                std::snprintf(line, sizeof(line), "%s: %llux%u dim=%u array=%u samples=%u flags=0x%X",
                              name, static_cast<unsigned long long>(desc.Width), desc.Height,
                              unsigned(desc.Dimension), unsigned(desc.DepthOrArraySize),
                              desc.SampleDesc.Count, unsigned(desc.Flags));
                LogReFrame(line);
            };
            logInput("Color", c);
            logInput("Motion", m);
            logInput("Depth", d);
            logged = true;
        }
        return;
    }

    ComPtr<ID3D12Device> device;
    if (FAILED(queue->GetDevice(IID_PPV_ARGS(&device))))
        return;
    if (!g_st.ipc)
    {
        if (!window)
            window = FindReGameWindow();
        if (!window || !EnsureIpcAndEvent(nullptr, window))
            return;
        const LUID luid = device->GetAdapterLuid();
        g_st.ipc->adapterLuidLow = luid.LowPart;
        g_st.ipc->adapterLuidHigh = luid.HighPart;
    }
    if (!g_st.hPresenterProcess)
        EnsurePresenterLaunched();
    if (!RePresenterIsRunning())
        return;
    const bool resize = width != g_st.curWidth || height != g_st.curHeight || format != g_st.curFormat;
    if (resize && g_st.gameDoneFence && !WaitFenceCpu(g_st.gameDoneFence.Get(), g_st.frameSeq, 0))
        return;
    if (!EnsureSharedRing(device.Get(), width, height, format))
    {
        static bool logged = false;
        if (!logged)
        {
            LogReFrame("Could not create D3D12 sharing resources.");
            logged = true;
        }
        return;
    }
    reNeedsReset |= resize || frame.reset;

    const uint64_t nextSeq = g_st.frameSeq + 1;
    const uint32_t index = static_cast<uint32_t>((nextSeq - 1) % ovl::kOverlaySlots);
    auto& slot = g_st.slots[index];
    const uint64_t prev2Seq = g_st.slots[(index + 1) % ovl::kOverlaySlots].submittedSeq;
    const bool useBackpressure = BackpressureEnabled() && RePresenterHeartbeatIsFresh();
    const uint64_t requiredPresSeq = useBackpressure ? std::max(slot.submittedSeq, prev2Seq) : slot.submittedSeq;
    if ((requiredPresSeq && g_st.presenterDoneFence->GetCompletedValue() < requiredPresSeq) ||
        (slot.submittedSeq && g_st.gameDoneFence->GetCompletedValue() < slot.submittedSeq))
    {
        const DWORD waitMs = useBackpressure ? 100u : 0u;
        if (useBackpressure)
        {
            if (!g_st.waitEvent)
                g_st.waitEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            ++reWaitCount;
        }
        if (!WaitFenceCpu(g_st.presenterDoneFence.Get(), requiredPresSeq, waitMs, g_st.waitEvent) ||
            !WaitFenceCpu(g_st.gameDoneFence.Get(), slot.submittedSeq, waitMs, g_st.waitEvent))
        {
            reNeedsReset = true;
            if (++reDropCount == 1)
                LogReFeedCounters();
            return;
        }
    }
    if (FAILED(slot.alloc->Reset()) || FAILED(slot.list->Reset(slot.alloc.Get(), nullptr)))
        return;

    // The rendering pass has finished and the inputs are used as SRVs by TemporalUpscaler.
    RecordGuides(device.Get(), slot, motion, depth, width, height, true);
    constexpr auto shaderRead = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
    constexpr auto copySource = D3D12_RESOURCE_STATE_COPY_SOURCE;
    constexpr auto copyDest = D3D12_RESOURCE_STATE_COPY_DEST;
    Barrier(slot.list.Get(), color, shaderRead, copySource);
    Barrier(slot.list.Get(), slot.sharedColor.Get(), D3D12_RESOURCE_STATE_COMMON, copyDest);
    const D3D12_TEXTURE_COPY_LOCATION src { color, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
    const D3D12_TEXTURE_COPY_LOCATION dst { slot.sharedColor.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX, {} };
    const D3D12_BOX region { 0, 0, 0, width, height, 1 };
    slot.list->CopyTextureRegion(&dst, 0, 0, 0, &src, &region);
    Barrier(slot.list.Get(), slot.sharedColor.Get(), copyDest, D3D12_RESOURCE_STATE_COMMON);
    Barrier(slot.list.Get(), color, copySource, shaderRead);
    if (FAILED(slot.list->Close()))
        return;

    slot.reInputs[0] = color;
    slot.reInputs[1] = motion;
    slot.reInputs[2] = depth;
    ID3D12CommandList* list = slot.list.Get();
    queue->ExecuteCommandLists(1, &list);
    if (FAILED(queue->Signal(g_st.gameDoneFence.Get(), nextSeq)))
        return;
    if (g_st.frameSeq == 0)
    {
        const char* message = "Published RE scene color, motion vectors, depth and jitter to Presenter.";
        if (g_st.reNative)
            LogReFrame(message);
        else
            LogFeeder(reshade::log::level::info, message);
    }
    g_st.frameSeq = slot.submittedSeq = nextSeq;
    g_st.cfg.mvScaleX = frame.mvScaleX;
    g_st.cfg.mvScaleY = frame.mvScaleY;
    g_st.resetNext.store(reNeedsReset);
    reNeedsReset = false;
    CommitFrameMetadata(nextSeq, index, true, true, false, false, false, frame.jitterX, frame.jitterY);
}
}

extern "C" __declspec(dllexport) void __stdcall IntelNrSubmitReShadeReFrame(
    ID3D12CommandQueue* queue, const PdFrame* frame, bool depthInverted, bool reset)
{
    if (g_st.reNative || !frame)
        return;
    std::lock_guard lock(g_st.mu);
    if (!g_st.cfg.reFrameworkFeed || !g_st.activeRuntime)
        return;
    g_st.cfg.depthInverted = depthInverted;
    reNeedsReset |= reset || g_st.resetNext.load();
    PublishReFrame(queue, *frame, static_cast<HWND>(g_st.activeRuntime->get_hwnd()));
}

extern "C" __declspec(dllexport) void __stdcall InitLogDelegate(PdLog log)
{
    reLog = log;
}

extern "C" __declspec(dllexport) bool __stdcall SetupDirectX(void* item, int api)
{
    if (!g_st.reNative || !item)
        return false;
    if (api == 1) // PDGraphicsAPI::D3D12
    {
        reQueue = static_cast<ID3D12CommandQueue*>(item);
        g_st.cfg.syncBackpressure = true;
        wchar_t path[MAX_PATH] {};
        const DWORD length = GetModuleFileNameW(g_st.selfModule, path, ARRAYSIZE(path));
        if (length && length < ARRAYSIZE(path))
        {
            const auto ini = std::filesystem::path(path).replace_filename(L"ReShade.ini");
            reUseReshade = GetPrivateProfileIntW(L"IntelNR_Overlay", L"ReFrameworkFeed", 0, ini.c_str()) != 0;
            g_st.cfg.syncBackpressure = GetPrivateProfileIntW(
                L"IntelNR_Overlay", L"SyncBackpressure", 1, ini.c_str()) != 0;
        }
        g_st.cfg.nativePresenter = true;
        g_st.cfg.enableFg = false;
        LogReFrame(reUseReshade ? "Forwarding the D3D12 scene inputs to the ReShade add-on."
                               : "Connected to REFramework's D3D12 queue. Temporal upscaling runs only in Presenter.");
        return true;
    }
    if (api == 0) // Keep the REFramework compatibility output in D3D11, without a Presenter feed.
    {
        reDevice11 = static_cast<ID3D11Device*>(item);
        LogReFrame("DirectX 11 active. The native Presenter feed requires DirectX 12.");
        return true;
    }
    return false;
}

extern "C" __declspec(dllexport) void* __stdcall InitUpscaler(PdInit* params)
{
    if (!params)
        return nullptr;
    auto* feature = GetReFeature(params->id);
    if (!feature || !InitRePreview(*feature, *params))
    {
        LogReFrame("Failed to create the game's D3D compatibility output.");
        return nullptr;
    }
    reNeedsReset = true;
    g_st.cfg.depthInverted = params->depthInverted;
    return reQueue ? static_cast<void*>(feature->output.Get()) : feature->output11.Get();
}

extern "C" __declspec(dllexport) void __stdcall EvaluateUpscaler(PdFrame* params)
{
    if (!params || !params->color)
        return;
    if (auto* feature = GetReFeature(params->id))
    {
        if (reUseReshade)
        {
            // Hold a reference only for the callback so ReShade can unload the add-on normally.
            HMODULE addon = nullptr;
            if (GetModuleHandleExW(0, L"intel_nr_overlay.addon64", &addon))
            {
                const auto submit = reinterpret_cast<ReShadeReFrame>(GetProcAddress(addon, "IntelNrSubmitReShadeReFrame"));
                if (submit)
                {
                    submit(reQueue.Get(), params, g_st.cfg.depthInverted, reNeedsReset);
                    reNeedsReset = false;
                }
                FreeLibrary(addon);
            }
        }
        else
            PublishReFrame(reQueue.Get(), *params, nullptr);
        PresentRePreview(*feature, *params);
    }
}

extern "C" __declspec(dllexport) bool __stdcall IsUpscaleMethodAvailable(int method) { return method == 2; }
extern "C" __declspec(dllexport) char* __stdcall GetUpscaleMethodName(int method)
{
    static char name[] = "Intel NR Presenter (native feed)";
    return method == 2 ? name : nullptr;
}
extern "C" __declspec(dllexport) int __stdcall GetRenderWidth(int id)
{
    auto* feature = GetReFeature(id);
    return feature ? feature->width : 0;
}
extern "C" __declspec(dllexport) int __stdcall GetRenderHeight(int id)
{
    auto* feature = GetReFeature(id);
    return feature ? feature->height : 0;
}
extern "C" __declspec(dllexport) float __stdcall GetOptimalSharpness(int) { return 0.0f; }
extern "C" __declspec(dllexport) float __stdcall GetOptimalMipmapBias(int id)
{
    const auto* f = GetReFeature(id);
    return f && f->width > 0 ? std::log2(float(f->width) / float(f->displayWidth)) : 0.0f;
}
extern "C" __declspec(dllexport) void __stdcall SetMotionScaleX(int, float) {}
extern "C" __declspec(dllexport) void __stdcall SetMotionScaleY(int, float) {}
extern "C" __declspec(dllexport) void __stdcall SetDebug(bool) {}
extern "C" __declspec(dllexport) void __stdcall ReleaseUpscaleFeature(int id)
{
    if (auto* f = GetReFeature(id))
        f->Reset();
}
extern "C" __declspec(dllexport) int __stdcall GetJitterPhaseCount(int id)
{
    const auto* f = GetReFeature(id);
    if (!f || f->width <= 0)
        return 8;
    const float scale = float(f->displayWidth) / float(f->width);
    return static_cast<int>(8 * scale * scale);
}
extern "C" __declspec(dllexport) int __stdcall GetJitterOffset(float* x, float* y, int frame, int phase)
{
    const int index = std::max(0, frame) % std::max(1, phase) + 1;
    if (x) *x = Halton(index, 2) - 0.5f;
    if (y) *y = Halton(index, 3) - 0.5f;
    return 0;
}

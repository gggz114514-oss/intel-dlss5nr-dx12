#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ovl
{
enum class UpscalerKind : int
{
    Off = 0,
    IntelVsr = 1,
    XeSS = 2,
    FsrXmx = 3,
};

inline const char* UpscalerKindName(UpscalerKind kind)
{
    switch (kind)
    {
    case UpscalerKind::IntelVsr: return "Intel VSR";
    case UpscalerKind::XeSS: return "XeSS 2";
    case UpscalerKind::FsrXmx: return "FSR4 XMX";
    default: return "Off";
    }
}

using UpscalerLogFn = void (*)(const char* level, const char* fmt, ...);

struct UpscalerProviderInfo
{
    std::string name;
    uint64_t id = 0;
};

struct UpscalerOptions
{
    // FSR4 XMX: 0 = Auto (pick newest 4.1.x / highest XMX), 1..N = enumerated provider index + 1
    int fsrProviderIndex = 0;
    // FSR4 XMX: 0 = Auto (ratio-driven preset), 1 = Force DRS (FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION / Preset 4)
    int fsrPresetMode = 0;
    // FSR4 XMX: 0 = Auto, 1 = NonLinear sRGB, 2 = NonLinear PQ, 3 = Linear HDR
    int fsrColorSpace = 0;
    float fsrSharpness = 0.0f;       // 0..1
    float fsrVelocityFactor = 1.0f;  // 0..1
    float fsrReactiveScale = 1.0f;   // 0..2
    float fsrShadingScale = 1.0f;    // 0..2

    // XeSS 2: 0 = Auto (from ratio), 1=UltraPerf(100)..7=NativeAA(106)
    int xessQuality = 0;
    // XeSS 2: 0 = Auto (DLL default), 1=KPSS(0), 2=SPLAT(1), 3=Model3(2), 4=Model4(3), 5=Model5(4), 6=Model6(5)
    int xessNetworkModel = 0;

    // Intel VSR: 0 = Auto/VSR AI (scaling=2), 1 = VPE Fast (scaling=1), 2 = VPE Basic (scaling=0)
    int vsrQuality = 0;
};

struct UpscalerInitContext
{
    IDXGIAdapter1* adapter = nullptr;
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    std::filesystem::path exeDir;
    UpscalerLogFn log = nullptr;
};

struct UpscaleParams
{
    // Pure-DX12 upscalers record directly into cmdList (which is already open on queue).
    // Cross-API upscalers (Intel VSR via D3D11 VPE) may execute directly on queue when
    // RequiresQueueExecution() returns true (in which case cmdList is closed before Execute).
    ID3D12GraphicsCommandList* cmdList = nullptr;
    ID3D12CommandQueue* queue = nullptr;

    ID3D12Resource* colorIn = nullptr;   // inW x inH, NON_PIXEL_SHADER_RESOURCE
    ID3D12Resource* mvIn = nullptr;      // inW x inH, NON_PIXEL_SHADER_RESOURCE (R16G16_FLOAT)
    ID3D12Resource* depthIn = nullptr;   // inW x inH, NON_PIXEL_SHADER_RESOURCE (R32_FLOAT)
    ID3D12Resource* colorOut = nullptr;  // outW x outH, UNORDERED_ACCESS

    DXGI_FORMAT colorFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    uint32_t inW = 0;
    uint32_t inH = 0;
    uint32_t outW = 0;
    uint32_t outH = 0;

    float mvScaleX = 1.0f;
    float mvScaleY = 1.0f;
    float jitterX = 0.0f;
    float jitterY = 0.0f;
    float frameTimeMs = 16.6667f;
    UpscalerOptions opts {};

    bool hasMv = false;
    bool hasDepth = false;
    bool depthInverted = true;
    bool hdrPq = false;
    bool hdrScRgb = false;
    bool resetHistory = false;
    uint64_t frameId = 0;
    uint32_t slotIndex = 0;
};

// Decoupled Stage-2 upscaler contract.
// Stage 1 (Intel NR) and Stage 3 (Native XeFG) only interact with this interface.
class INativeUpscaler
{
  public:
    virtual ~INativeUpscaler() = default;
    virtual UpscalerKind Kind() const = 0;
    virtual const char* Name() const = 0;
    virtual const char* StatusText() const = 0;

    // Optional dynamically enumerated providers/versions (e.g. FSR4 XMX FFX versions).
    virtual const std::vector<UpscalerProviderInfo>& Providers() const
    {
        static const std::vector<UpscalerProviderInfo> kEmpty;
        return kEmpty;
    }

    // True for cross-API upscalers (e.g. Intel VSR on D3D11 VPE) that execute their
    // own queue work + cross-API fence wait instead of recording into a caller cmdList.
    virtual bool RequiresQueueExecution() const { return false; }

    virtual bool Initialize(const UpscalerInitContext& ctx) = 0;
    virtual bool EnsureConfigured(uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH,
                                  DXGI_FORMAT colorFormat, bool hdrPq, bool hdrScRgb, bool depthInverted,
                                  const UpscalerOptions& opts) = 0;
    virtual bool Execute(const UpscaleParams& params) = 0;
    virtual void Shutdown() = 0;
};

std::unique_ptr<INativeUpscaler> CreateVsrUpscaler();
std::unique_ptr<INativeUpscaler> CreateXeSSUpscaler();
std::unique_ptr<INativeUpscaler> CreateFsrXmxUpscaler();

inline std::unique_ptr<INativeUpscaler> CreateUpscaler(UpscalerKind kind)
{
    switch (kind)
    {
    case UpscalerKind::IntelVsr: return CreateVsrUpscaler();
    case UpscalerKind::XeSS: return CreateXeSSUpscaler();
    case UpscalerKind::FsrXmx: return CreateFsrXmxUpscaler();
    default: return nullptr;
    }
}
} // namespace ovl

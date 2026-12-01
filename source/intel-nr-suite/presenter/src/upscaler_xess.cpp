#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "upscaler_interface.h"

#include <xess/xess.h>
#include <xess/xess_d3d12.h>
#include <xess/xess_debug.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace ovl
{
namespace
{
using Microsoft::WRL::ComPtr;
using PfnXeSSSelectNetworkModel = xess_result_t (*)(xess_context_handle_t, xess_network_model_t);

const char* QualityLabel(xess_quality_settings_t q)
{
    switch (q)
    {
    case XESS_QUALITY_SETTING_ULTRA_PERFORMANCE: return "UltraPerf";
    case XESS_QUALITY_SETTING_PERFORMANCE: return "Perf";
    case XESS_QUALITY_SETTING_BALANCED: return "Balanced";
    case XESS_QUALITY_SETTING_QUALITY: return "Quality";
    case XESS_QUALITY_SETTING_ULTRA_QUALITY: return "UltraQ";
    case XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS: return "UltraQ+";
    case XESS_QUALITY_SETTING_AA: return "NativeAA";
    default: return "Auto";
    }
}

class XeSSUpscaler final : public INativeUpscaler
{
    UpscalerInitContext ctx_ {};
    HMODULE dll_ = nullptr;
    xess_context_handle_t xessCtx_ = nullptr;
    ComPtr<ID3D12Fence> drainFence_;
    HANDLE drainEv_ = nullptr;
    uint64_t drainVal_ = 0;

    decltype(&xessGetVersion) fnGetVersion_ = nullptr;
    decltype(&xessD3D12CreateContext) fnCreateContext_ = nullptr;
    decltype(&xessD3D12Init) fnInit_ = nullptr;
    decltype(&xessD3D12Execute) fnExecute_ = nullptr;
    decltype(&xessDestroyContext) fnDestroy_ = nullptr;
    decltype(&xessSetVelocityScale) fnSetVelScale_ = nullptr;
    PfnXeSSSelectNetworkModel fnSelectModel_ = nullptr;

    uint32_t outW_ = 0, outH_ = 0;
    xess_quality_settings_t quality_ = XESS_QUALITY_SETTING_PERFORMANCE;
    uint32_t initFlags_ = 0;
    int appliedNetModel_ = -1;
    float velScaleX_ = 1.0f, velScaleY_ = 1.0f;
    bool configured_ = false;
    bool initialized_ = false;
    std::string status_ = "XeSS uninitialized";

    void DrainQueue()
    {
        if (!ctx_.queue || !drainFence_ || !drainEv_)
            return;
        const uint64_t v = ++drainVal_;
        if (SUCCEEDED(ctx_.queue->Signal(drainFence_.Get(), v)))
        {
            if (drainFence_->GetCompletedValue() < v)
            {
                ResetEvent(drainEv_);
                if (SUCCEEDED(drainFence_->SetEventOnCompletion(v, drainEv_)))
                    WaitForSingleObject(drainEv_, 2000);
            }
        }
    }

    static xess_quality_settings_t PickQuality(int userPreset, uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH)
    {
        switch (userPreset)
        {
        case 1: return XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
        case 2: return XESS_QUALITY_SETTING_PERFORMANCE;
        case 3: return XESS_QUALITY_SETTING_BALANCED;
        case 4: return XESS_QUALITY_SETTING_QUALITY;
        case 5: return XESS_QUALITY_SETTING_ULTRA_QUALITY;
        case 6: return XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS;
        case 7: return XESS_QUALITY_SETTING_AA;
        default: break;
        }
        if (inW == 0 || inH == 0)
            return XESS_QUALITY_SETTING_PERFORMANCE;
        const float scale = std::max(float(outW) / float(inW), float(outH) / float(inH));
        if (scale <= 1.05f) return XESS_QUALITY_SETTING_AA;
        if (scale <= 1.25f) return XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS;
        if (scale <= 1.38f) return XESS_QUALITY_SETTING_ULTRA_QUALITY;
        if (scale <= 1.55f) return XESS_QUALITY_SETTING_QUALITY;
        if (scale <= 1.78f) return XESS_QUALITY_SETTING_BALANCED;
        if (scale <= 2.15f) return XESS_QUALITY_SETTING_PERFORMANCE;
        return XESS_QUALITY_SETTING_ULTRA_PERFORMANCE;
    }

  public:
    ~XeSSUpscaler() override { Shutdown(); }
    UpscalerKind Kind() const override { return UpscalerKind::XeSS; }
    const char* Name() const override { return "XeSS 2"; }
    const char* StatusText() const override { return status_.c_str(); }

    bool Initialize(const UpscalerInitContext& ctx) override
    {
        Shutdown();
        ctx_ = ctx;
        if (!ctx_.device)
        {
            status_ = "XeSS invalid device";
            return false;
        }
        ctx_.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&drainFence_));
        drainEv_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        const auto dllPath = ctx_.exeDir / L"libxess.dll";
        dll_ = LoadLibraryExW(dllPath.c_str(), nullptr,
                              LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!dll_)
        {
            status_ = "libxess.dll missing";
            if (ctx_.log)
                ctx_.log("WARN", "UpscalerXeSS: libxess.dll not found in %ls", ctx_.exeDir.c_str());
            Shutdown();
            return false;
        }

        fnGetVersion_ = reinterpret_cast<decltype(&xessGetVersion)>(GetProcAddress(dll_, "xessGetVersion"));
        fnCreateContext_ =
            reinterpret_cast<decltype(&xessD3D12CreateContext)>(GetProcAddress(dll_, "xessD3D12CreateContext"));
        fnInit_ = reinterpret_cast<decltype(&xessD3D12Init)>(GetProcAddress(dll_, "xessD3D12Init"));
        fnExecute_ = reinterpret_cast<decltype(&xessD3D12Execute)>(GetProcAddress(dll_, "xessD3D12Execute"));
        fnDestroy_ = reinterpret_cast<decltype(&xessDestroyContext)>(GetProcAddress(dll_, "xessDestroyContext"));
        fnSetVelScale_ =
            reinterpret_cast<decltype(&xessSetVelocityScale)>(GetProcAddress(dll_, "xessSetVelocityScale"));
        fnSelectModel_ =
            reinterpret_cast<PfnXeSSSelectNetworkModel>(GetProcAddress(dll_, "xessSelectNetworkModel"));

        if (!fnCreateContext_ || !fnInit_ || !fnExecute_ || !fnDestroy_)
        {
            status_ = "libxess.dll exports missing";
            Shutdown();
            return false;
        }

        const auto rc = fnCreateContext_(ctx_.device, &xessCtx_);
        if (rc != XESS_RESULT_SUCCESS || !xessCtx_)
        {
            status_ = "xessD3D12CreateContext failed";
            if (ctx_.log)
                ctx_.log("ERR", "UpscalerXeSS: xessD3D12CreateContext failed rc=%d", int(rc));
            Shutdown();
            return false;
        }

        xess_version_t ver {};
        if (fnGetVersion_)
            fnGetVersion_(&ver);
        char buf[96] {};
        std::snprintf(buf, sizeof(buf), "XeSS %u.%u.%u ready", ver.major, ver.minor, ver.patch);
        status_ = buf;
        initialized_ = true;
        if (ctx_.log)
            ctx_.log("INFO", "UpscalerXeSS: %s (selectModel=%d)", buf, fnSelectModel_ ? 1 : 0);
        return true;
    }

    bool EnsureConfigured(uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH,
                          DXGI_FORMAT /*colorFormat*/, bool hdrPq, bool hdrScRgb, bool depthInverted,
                          const UpscalerOptions& opts) override
    {
        if (!initialized_ || !xessCtx_ || inW == 0 || inH == 0 || outW == 0 || outH == 0)
            return false;

        const auto q = PickQuality(opts.xessQuality, inW, inH, outW, outH);
        const int netModel = std::clamp(opts.xessNetworkModel, 0, 6);
        uint32_t flags = 0;
        if (depthInverted)
            flags |= XESS_INIT_FLAG_INVERTED_DEPTH;
        if (!hdrScRgb)
            flags |= XESS_INIT_FLAG_LDR_INPUT_COLOR;
        else
            flags |= XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE;
        (void)hdrPq;

        if (configured_ && outW_ == outW && outH_ == outH && quality_ == q && initFlags_ == flags &&
            appliedNetModel_ == netModel)
            return true;

        DrainQueue();

        // If switching back to Auto network model after overriding, recreate context for clean DLL default
        if (appliedNetModel_ > 0 && netModel == 0)
        {
            fnDestroy_(xessCtx_);
            xessCtx_ = nullptr;
            if (fnCreateContext_(ctx_.device, &xessCtx_) != XESS_RESULT_SUCCESS || !xessCtx_)
            {
                configured_ = false;
                status_ = "XeSS context recreate failed";
                return false;
            }
        }
        if (netModel > 0 && fnSelectModel_)
        {
            const auto mr = fnSelectModel_(xessCtx_, static_cast<xess_network_model_t>(netModel - 1));
            if (ctx_.log)
                ctx_.log("INFO", "UpscalerXeSS: xessSelectNetworkModel(%d) res=%d", netModel - 1, int(mr));
        }

        xess_d3d12_init_params_t p {};
        p.outputResolution = { outW, outH };
        p.qualitySetting = q;
        p.initFlags = flags;

        const auto rc = fnInit_(xessCtx_, &p);
        if (rc != XESS_RESULT_SUCCESS)
        {
            configured_ = false;
            char buf[96] {};
            std::snprintf(buf, sizeof(buf), "XeSS init failed (%d)", int(rc));
            status_ = buf;
            if (ctx_.log)
                ctx_.log("ERR", "UpscalerXeSS: xessD3D12Init(%ux%u q=%d flags=0x%x) failed rc=%d", outW, outH, int(q),
                         flags, int(rc));
            return false;
        }

        outW_ = outW;
        outH_ = outH;
        quality_ = q;
        initFlags_ = flags;
        appliedNetModel_ = netModel;
        velScaleX_ = 1.0f;
        velScaleY_ = 1.0f;
        configured_ = true;
        char buf[160] {};
        if (netModel > 0)
            std::snprintf(buf, sizeof(buf), "XeSS %s M%d %ux%u->%ux%u", QualityLabel(q), netModel - 1, inW, inH, outW, outH);
        else
            std::snprintf(buf, sizeof(buf), "XeSS %s %ux%u->%ux%u", QualityLabel(q), inW, inH, outW, outH);
        status_ = buf;
        if (ctx_.log)
            ctx_.log("INFO", "UpscalerXeSS: configured %s", buf);
        return true;
    }

    bool Execute(const UpscaleParams& params) override
    {
        if (!configured_ || !xessCtx_ || !params.cmdList || !params.colorIn || !params.mvIn || !params.depthIn ||
            !params.colorOut)
            return false;

        const float sx = (params.hasMv && std::isfinite(params.mvScaleX) && params.mvScaleX != 0.0f) ? params.mvScaleX : 1.0f;
        const float sy = (params.hasMv && std::isfinite(params.mvScaleY) && params.mvScaleY != 0.0f) ? params.mvScaleY : 1.0f;
        if (fnSetVelScale_ && (sx != velScaleX_ || sy != velScaleY_))
        {
            if (fnSetVelScale_(xessCtx_, sx, sy) == XESS_RESULT_SUCCESS)
            {
                velScaleX_ = sx;
                velScaleY_ = sy;
            }
        }

        xess_d3d12_execute_params_t ep {};
        ep.pColorTexture = params.colorIn;
        ep.pVelocityTexture = params.mvIn;
        ep.pDepthTexture = params.depthIn;
        ep.pOutputTexture = params.colorOut;
        ep.jitterOffsetX = params.jitterX;
        ep.jitterOffsetY = params.jitterY;
        ep.exposureScale = 1.0f;
        ep.resetHistory = (params.resetHistory || !params.hasMv) ? 1u : 0u;
        ep.inputWidth = params.inW;
        ep.inputHeight = params.inH;

        const auto rc = fnExecute_(xessCtx_, params.cmdList, &ep);
        if (rc != XESS_RESULT_SUCCESS)
        {
            char buf[96] {};
            std::snprintf(buf, sizeof(buf), "XeSS execute failed (%d)", int(rc));
            status_ = buf;
            return false;
        }
        return true;
    }

    void Shutdown() override
    {
        DrainQueue();
        configured_ = false;
        initialized_ = false;
        if (xessCtx_ && fnDestroy_)
            fnDestroy_(xessCtx_);
        xessCtx_ = nullptr;
        drainFence_.Reset();
        if (drainEv_)
        {
            CloseHandle(drainEv_);
            drainEv_ = nullptr;
        }
        if (dll_)
        {
            FreeLibrary(dll_);
            dll_ = nullptr;
        }
        fnGetVersion_ = nullptr;
        fnCreateContext_ = nullptr;
        fnInit_ = nullptr;
        fnExecute_ = nullptr;
        fnDestroy_ = nullptr;
        fnSetVelScale_ = nullptr;
        fnSelectModel_ = nullptr;
        outW_ = outH_ = 0;
        appliedNetModel_ = -1;
    }
};
} // namespace

std::unique_ptr<INativeUpscaler> CreateXeSSUpscaler()
{
    return std::make_unique<XeSSUpscaler>();
}
} // namespace ovl

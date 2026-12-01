#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "upscaler_interface.h"

#include <ffx_api/dx12/ffx_api_dx12.h>
#include <ffx_api/ffx_api.h>
#include <ffx_api/ffx_upscale.h>
#include <wrl/client.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ovl
{
namespace
{
using Microsoft::WRL::ComPtr;

// FFX SDK 2.x upscale version chain struct (matches OptiScaler FSR31Feature_Dx12.cpp)
constexpr uint64_t kFfxCreateContextDescTypeUpscaleVersion = 0x0001000Bu;
constexpr uint32_t kFfxUpscalerApiVersion412 = (4u << 22) | (1u << 12) | 2u; // 4.1.2
constexpr uint32_t kFfxUpscalerApiVersion403 = (4u << 22) | (0u << 12) | 3u; // 4.0.3

struct FfxCreateContextDescUpscaleVersionLocal
{
    ffxCreateContextDescHeader header;
    uint32_t version;
};

int ScoreFsrProviderName(const std::string& name)
{
    const bool isDlss = (name.find("DLSS") != std::string::npos || name.find("dlss") != std::string::npos);
    int maj = 0, min = 0, pat = 0;
    bool hasVer = false;
    const char* s = name.c_str();
    while (*s && !std::isdigit(static_cast<unsigned char>(*s)))
        ++s;
    if (*s && std::sscanf(s, "%d.%d.%d", &maj, &min, &pat) >= 2)
        hasVer = true;

    const bool hasX = (name.find('X') != std::string::npos || name.find('x') != std::string::npos);
    int score = 0;
    if (!isDlss && hasVer && maj >= 4 && hasX)
    {
        // Tier 1: Intel FSR4 XMX (4.1.2X > 4.0.2X > ...)
        score = 100000000 + maj * 1000000 + min * 10000 + pat * 100;
    }
    else if (isDlss && hasX)
    {
        // Tier 2: Intel DLSS-XMX combined models (manually selectable, fallback after FSR4 XMX)
        score = 50000000;
        if (name.find("DLSS-MX") != std::string::npos)
            score += 600;
        else if (name.find("DLSS-KX") != std::string::npos)
            score += 500;
        else if (name.find("DLSS-LX") != std::string::npos)
            score += 400;
        else if (name.find("DLSS-EFX") != std::string::npos)
            score += 300;
        else if (name.find("DLSS-EX") != std::string::npos)
            score += 200;
        else if (name.find("DLSS-FX") != std::string::npos)
            score += 100;
    }
    else if (!isDlss && hasVer && maj == 3)
    {
        // Tier 3: FSR 3.1.x analytical fallback (always safe on Intel)
        score = 10000000 + maj * 1000000 + min * 10000 + pat * 100;
    }
    else
    {
        // Tier 4: non-XMX 4.x (e.g. AMD RDNA4 FP8) — never auto-selected over Intel XMX
        score = maj * 1000000 + min * 10000 + pat * 100;
    }

    if (name.find("Hybrid") != std::string::npos)
        score -= 5;
    if (name.find("Lite") != std::string::npos)
        score -= 10;
    if (name.find("Skip") != std::string::npos || name.find("QSkip") != std::string::npos ||
        name.find("ASkip") != std::string::npos)
        score -= 20;
    return score;
}

class FsrXmxUpscaler final : public INativeUpscaler
{
    UpscalerInitContext ctx_ {};
    HMODULE dll_ = nullptr;
    ffxContext ffxCtx_ = nullptr;
    ComPtr<ID3D12Fence> drainFence_;
    HANDLE drainEv_ = nullptr;
    uint64_t drainVal_ = 0;

    PfnFfxCreateContext fnCreate_ = nullptr;
    PfnFfxDestroyContext fnDestroy_ = nullptr;
    PfnFfxConfigure fnConfigure_ = nullptr;
    PfnFfxDispatch fnDispatch_ = nullptr;
    PfnFfxQuery fnQuery_ = nullptr;

    std::vector<UpscalerProviderInfo> providers_;
    uint64_t activeVersionId_ = 0;
    std::string providerName_;

    uint32_t maxInW_ = 0, maxInH_ = 0, outW_ = 0, outH_ = 0;
    uint32_t ctxFlags_ = 0;
    int appliedProviderIdx_ = -1;
    int appliedColorSpace_ = -1;
    float appliedVelFactor_ = -1.0f;
    float appliedReactiveScale_ = -1.0f;
    float appliedShadingScale_ = -1.0f;
    bool initialized_ = false;
    bool configured_ = false;
    std::string status_ = "FSR4 XMX uninitialized";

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

    void DestroyContext()
    {
        DrainQueue();
        configured_ = false;
        if (ffxCtx_ && fnDestroy_)
            fnDestroy_(&ffxCtx_, nullptr);
        ffxCtx_ = nullptr;
        appliedVelFactor_ = -1.0f;
        appliedReactiveScale_ = -1.0f;
        appliedShadingScale_ = -1.0f;
    }

    void EnumerateProviders()
    {
        providers_.clear();
        if (!fnQuery_ || !ctx_.device)
            return;
        ffxQueryDescGetVersions q {};
        q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
        q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
        q.device = ctx_.device;
        uint64_t count = 0;
        q.outputCount = &count;
        if (fnQuery_(nullptr, &q.header) != FFX_API_RETURN_OK || count == 0 || count > 64)
            return;

        std::vector<uint64_t> ids(static_cast<size_t>(count), 0);
        std::vector<const char*> names(static_cast<size_t>(count), nullptr);
        q.versionIds = ids.data();
        q.versionNames = names.data();
        if (fnQuery_(nullptr, &q.header) != FFX_API_RETURN_OK)
            return;

        std::string logList;
        for (size_t i = 0; i < static_cast<size_t>(count); ++i)
        {
            UpscalerProviderInfo info {};
            info.id = ids[i];
            info.name = names[i] ? std::string(names[i]) : ("Provider #" + std::to_string(i));
            providers_.push_back(info);
            if (!logList.empty())
                logList += ", ";
            logList += "[" + std::to_string(i) + "]=" + info.name;
        }
        if (ctx_.log)
            ctx_.log("INFO", "UpscalerFsr: enumerated %zu providers: %s", providers_.size(), logList.c_str());
    }

    int PickBestAutoProvider() const
    {
        if (providers_.empty())
            return -1;
        int bestIdx = 0;
        int bestScore = ScoreFsrProviderName(providers_[0].name);
        for (int i = 1; i < static_cast<int>(providers_.size()); ++i)
        {
            const int sc = ScoreFsrProviderName(providers_[i].name);
            if (sc > bestScore)
            {
                bestScore = sc;
                bestIdx = i;
            }
        }
        return bestIdx;
    }

    void ApplyKeyValue(uint64_t key, float val, float& cached)
    {
        if (!fnConfigure_ || !ffxCtx_ || std::fabs(val - cached) < 0.0005f)
            return;
        ffxConfigureDescUpscaleKeyValue kv {};
        kv.header.type = FFX_API_CONFIGURE_DESC_TYPE_UPSCALE_KEYVALUE;
        kv.key = key;
        kv.ptr = &val;
        if (fnConfigure_(&ffxCtx_, &kv.header) == FFX_API_RETURN_OK)
            cached = val;
    }

  public:
    ~FsrXmxUpscaler() override { Shutdown(); }
    UpscalerKind Kind() const override { return UpscalerKind::FsrXmx; }
    const char* Name() const override { return "FSR4 XMX"; }
    const char* StatusText() const override { return status_.c_str(); }
    const std::vector<UpscalerProviderInfo>& Providers() const override { return providers_; }

    bool Initialize(const UpscalerInitContext& ctx) override
    {
        Shutdown();
        ctx_ = ctx;
        if (!ctx_.device)
        {
            status_ = "FSR4 invalid device";
            return false;
        }
        ctx_.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&drainFence_));
        drainEv_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        // Prevent FSR4 XMX DLL from popping blocking Win32 dialogs behind fullscreen overlay
        if (GetEnvironmentVariableW(L"FSR4_XMX_NO_DIALOG", nullptr, 0) == 0)
            SetEnvironmentVariableW(L"FSR4_XMX_NO_DIALOG", L"1");

        const auto dllPath = ctx_.exeDir / L"amd_fidelityfx_upscaler_dx12.dll";
        dll_ = LoadLibraryExW(dllPath.c_str(), nullptr,
                              LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!dll_)
        {
            status_ = "amd_fidelityfx_upscaler_dx12.dll missing";
            if (ctx_.log)
                ctx_.log("WARN", "UpscalerFsr: amd_fidelityfx_upscaler_dx12.dll not found in %ls",
                         ctx_.exeDir.c_str());
            Shutdown();
            return false;
        }

        fnCreate_ = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(dll_, "ffxCreateContext"));
        fnDestroy_ = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(dll_, "ffxDestroyContext"));
        fnConfigure_ = reinterpret_cast<PfnFfxConfigure>(GetProcAddress(dll_, "ffxConfigure"));
        fnDispatch_ = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(dll_, "ffxDispatch"));
        fnQuery_ = reinterpret_cast<PfnFfxQuery>(GetProcAddress(dll_, "ffxQuery"));

        if (!fnCreate_ || !fnDestroy_ || !fnDispatch_)
        {
            status_ = "FSR4 DLL exports missing";
            Shutdown();
            return false;
        }

        EnumerateProviders();
        initialized_ = true;
        if (!providers_.empty())
        {
            const int best = PickBestAutoProvider();
            status_ = "FSR ready (" + std::to_string(providers_.size()) + " versions, best=" +
                      providers_[best].name + ")";
        }
        else
        {
            status_ = "FSR4 XMX ready";
        }
        if (ctx_.log)
            ctx_.log("INFO", "UpscalerFsr: loaded amd_fidelityfx_upscaler_dx12.dll (%s)", status_.c_str());
        return true;
    }

    bool EnsureConfigured(uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH,
                          DXGI_FORMAT /*colorFormat*/, bool hdrPq, bool hdrScRgb, bool depthInverted,
                          const UpscalerOptions& opts) override
    {
        if (!initialized_ || !ctx_.device || inW == 0 || inH == 0 || outW == 0 || outH == 0)
            return false;

        const bool isAutoProvider = (opts.fsrProviderIndex <= 0 || opts.fsrProviderIndex > static_cast<int>(providers_.size()));
        int chosenIdx = -1;
        if (!providers_.empty())
            chosenIdx = isAutoProvider ? PickBestAutoProvider() : (opts.fsrProviderIndex - 1);
        const uint64_t wantVersionId = (chosenIdx >= 0) ? providers_[chosenIdx].id : 0ull;

        uint32_t flags = FFX_UPSCALE_ENABLE_AUTO_EXPOSURE;
        if (depthInverted)
            flags |= FFX_UPSCALE_ENABLE_DEPTH_INVERTED;
        if (opts.fsrPresetMode == 1)
            flags |= FFX_UPSCALE_ENABLE_DYNAMIC_RESOLUTION;

        // Color space flags
        const int cs = std::clamp(opts.fsrColorSpace, 0, 3);
        const bool useLinear = (cs == 3) || (cs == 0 && hdrScRgb);
        if (useLinear)
            flags |= FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE;
        else
            flags |= FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
        (void)hdrPq;

        if (configured_ && ffxCtx_ && maxInW_ == inW && maxInH_ == inH && outW_ == outW && outH_ == outH &&
            ctxFlags_ == flags && appliedProviderIdx_ == (isAutoProvider ? -2 : chosenIdx) &&
            appliedColorSpace_ == cs)
        {
            return true;
        }

        DestroyContext();

        // Build candidate provider attempt order: manual tries exact choice, Auto tries ranked providers
        std::vector<int> tryIndices;
        if (!providers_.empty())
        {
            if (!isAutoProvider)
            {
                tryIndices.push_back(chosenIdx);
            }
            else
            {
                tryIndices.resize(providers_.size());
                for (size_t i = 0; i < providers_.size(); ++i)
                    tryIndices[i] = static_cast<int>(i);
                std::stable_sort(tryIndices.begin(), tryIndices.end(), [this](int a, int b) {
                    return ScoreFsrProviderName(providers_[a].name) > ScoreFsrProviderName(providers_[b].name);
                });
            }
        }
        else
        {
            tryIndices.push_back(-1);
        }

        auto tryCreateOne = [&](uint64_t verId) -> ffxReturnCode_t
        {
            ffxOverrideVersion vidOverride {};
            vidOverride.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
            vidOverride.versionId = verId;

            ffxCreateBackendDX12Desc backendDesc {};
            backendDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
            backendDesc.header.pNext = (verId != 0) ? &vidOverride.header : nullptr;
            backendDesc.device = ctx_.device;

            FfxCreateContextDescUpscaleVersionLocal ctxVer {};
            ctxVer.header.type = kFfxCreateContextDescTypeUpscaleVersion;
            ctxVer.header.pNext = &backendDesc.header;

            ffxCreateContextDescUpscale upDesc {};
            upDesc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
            upDesc.flags = flags;
            upDesc.maxRenderSize = { inW, inH };
            upDesc.maxUpscaleSize = { outW, outH };

            const uint32_t apiVers[] = { kFfxUpscalerApiVersion412, kFfxUpscalerApiVersion403, 0u };
            ffxReturnCode_t rc = FFX_API_RETURN_ERROR;
            for (uint32_t av : apiVers)
            {
                if (av != 0u)
                {
                    ctxVer.version = av;
                    upDesc.header.pNext = &ctxVer.header;
                }
                else
                {
                    upDesc.header.pNext = &backendDesc.header;
                }
                rc = fnCreate_(&ffxCtx_, &upDesc.header, nullptr);
                if (rc == FFX_API_RETURN_OK && ffxCtx_)
                    return rc;
                ffxCtx_ = nullptr;
            }
            return rc;
        };

        ffxReturnCode_t lastRc = FFX_API_RETURN_ERROR;
        int succeededIdx = chosenIdx;
        uint64_t succeededVerId = wantVersionId;
        for (int idx : tryIndices)
        {
            const uint64_t vid = (idx >= 0) ? providers_[idx].id : 0ull;
            lastRc = tryCreateOne(vid);
            if (lastRc == FFX_API_RETURN_OK && ffxCtx_)
            {
                succeededIdx = idx;
                succeededVerId = vid;
                break;
            }
            if (ctx_.log && isAutoProvider && idx >= 0)
                ctx_.log("WARN", "UpscalerFsr: auto candidate [%s] failed rc=%u, trying next",
                         providers_[idx].name.c_str(), lastRc);
        }

        if (lastRc != FFX_API_RETURN_OK || !ffxCtx_)
        {
            char buf[160] {};
            std::snprintf(buf, sizeof(buf), "FSR init failed (%u) [%s]", lastRc,
                          chosenIdx >= 0 ? providers_[chosenIdx].name.c_str() : "default");
            status_ = buf;
            if (ctx_.log)
                ctx_.log("ERR", "UpscalerFsr: ffxCreateContext(%ux%u->%ux%u ver=0x%llx flags=0x%x) failed rc=%u",
                         inW, inH, outW, outH, static_cast<unsigned long long>(wantVersionId), flags, lastRc);
            return false;
        }

        providerName_.clear();
        if (fnQuery_)
        {
            ffxQueryGetProviderVersion ver {};
            ver.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
            if (fnQuery_(&ffxCtx_, &ver.header) == FFX_API_RETURN_OK && ver.versionName)
                providerName_ = ver.versionName;
        }
        if (providerName_.empty() && succeededIdx >= 0)
            providerName_ = providers_[succeededIdx].name;

        maxInW_ = inW;
        maxInH_ = inH;
        outW_ = outW;
        outH_ = outH;
        ctxFlags_ = flags;
        activeVersionId_ = succeededVerId;
        appliedProviderIdx_ = isAutoProvider ? -2 : succeededIdx;
        appliedColorSpace_ = cs;
        configured_ = true;

        char buf[192] {};
        std::snprintf(buf, sizeof(buf), "FSR %s %ux%u->%ux%u%s",
                      providerName_.empty() ? "XMX" : providerName_.c_str(), inW, inH, outW, outH,
                      opts.fsrPresetMode == 1 ? " [DRS/P4]" : "");
        status_ = buf;
        if (ctx_.log)
            ctx_.log("INFO", "UpscalerFsr: configured %s (id=0x%llx)", buf,
                     static_cast<unsigned long long>(succeededVerId));
        return true;
    }

    bool Execute(const UpscaleParams& params) override
    {
        if (!configured_ || !ffxCtx_ || !params.cmdList || !params.colorIn || !params.mvIn || !params.depthIn ||
            !params.colorOut)
            return false;

        ApplyKeyValue(FFX_API_CONFIGURE_UPSCALE_KEY_FVELOCITYFACTOR,
                      std::clamp(params.opts.fsrVelocityFactor, 0.0f, 1.0f), appliedVelFactor_);
        ApplyKeyValue(FFX_API_CONFIGURE_UPSCALE_KEY_FREACTIVENESSSCALE,
                      std::clamp(params.opts.fsrReactiveScale, 0.0f, 2.0f), appliedReactiveScale_);
        ApplyKeyValue(FFX_API_CONFIGURE_UPSCALE_KEY_FSHADINGCHANGESCALE,
                      std::clamp(params.opts.fsrShadingScale, 0.0f, 2.0f), appliedShadingScale_);

        ffxDispatchDescUpscale dd {};
        dd.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        dd.commandList = params.cmdList;
        dd.color = ffxApiGetResourceDX12(params.colorIn, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        dd.depth = ffxApiGetResourceDX12(params.depthIn, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        dd.motionVectors = ffxApiGetResourceDX12(params.mvIn, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        dd.output = ffxApiGetResourceDX12(params.colorOut, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        dd.jitterOffset = { params.jitterX, params.jitterY };
        const float sx = (params.hasMv && std::isfinite(params.mvScaleX) && params.mvScaleX != 0.0f) ? params.mvScaleX : 1.0f;
        const float sy = (params.hasMv && std::isfinite(params.mvScaleY) && params.mvScaleY != 0.0f) ? params.mvScaleY : 1.0f;
        dd.motionVectorScale = { sx, sy };
        dd.renderSize = { params.inW, params.inH };
        dd.upscaleSize = { params.outW, params.outH };
        dd.enableSharpening = params.opts.fsrSharpness > 0.01f;
        dd.sharpness = std::clamp(params.opts.fsrSharpness, 0.0f, 1.0f);
        dd.frameTimeDelta = std::clamp(params.frameTimeMs > 0.0f ? params.frameTimeMs : 16.6667f, 0.5f, 250.0f);
        dd.preExposure = 1.0f;
        dd.reset = params.resetHistory || !params.hasMv;
        dd.cameraNear = params.depthInverted ? 1000.0f : 0.1f;
        dd.cameraFar = params.depthInverted ? 0.1f : 1000.0f;
        dd.cameraFovAngleVertical = 1.0471976f;
        dd.viewSpaceToMetersFactor = 1.0f;

        const int cs = std::clamp(params.opts.fsrColorSpace, 0, 3);
        if (cs == 1)
            dd.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
        else if (cs == 2)
            dd.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_PQ;
        else if (cs == 0 && !params.hdrScRgb)
            dd.flags = params.hdrPq ? FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_PQ : FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;

        const auto rc = fnDispatch_(&ffxCtx_, &dd.header);
        if (rc != FFX_API_RETURN_OK)
        {
            char buf[96] {};
            std::snprintf(buf, sizeof(buf), "FSR4 dispatch failed (%u)", rc);
            status_ = buf;
            return false;
        }
        return true;
    }

    void Shutdown() override
    {
        DestroyContext();
        initialized_ = false;
        providers_.clear();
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
        fnCreate_ = nullptr;
        fnDestroy_ = nullptr;
        fnConfigure_ = nullptr;
        fnDispatch_ = nullptr;
        fnQuery_ = nullptr;
        maxInW_ = maxInH_ = outW_ = outH_ = 0;
        ctxFlags_ = 0;
        activeVersionId_ = 0;
        appliedProviderIdx_ = -1;
        appliedColorSpace_ = -1;
    }
};
} // namespace

std::unique_ptr<INativeUpscaler> CreateFsrXmxUpscaler()
{
    return std::make_unique<FsrXmxUpscaler>();
}
} // namespace ovl

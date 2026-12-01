#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "upscaler_interface.h"

#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstring>
#include <string>

namespace ovl
{
namespace
{
using Microsoft::WRL::ComPtr;

// Intel VPE extension GUID and function IDs (matches suite-candidate/reshade/src/intel_vsr.cpp)
constexpr GUID kIntelVpeGuid = { 0xedd1d4b9, 0x8659, 0x4cbc, { 0xa4, 0xd6, 0x98, 0x31, 0xa2, 0x16, 0x3a, 0xc3 } };
struct IntelVpeExt
{
    UINT function;
    void* param;
};

// Simple 1:1 format copy compute shader (handles RGBA <-> BGRA swizzle automatically via DXGI formats)
constexpr char kCopyHlsl[] = R"(
Texture2D<float4> g_src : register(t0);
RWTexture2D<float4> g_dst : register(u0);
cbuffer Params : register(b0) { uint w, h, p0, p1; };
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= w || id.y >= h) return;
    g_dst[id.xy] = g_src.Load(int3(id.xy, 0));
}
)";

void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* res, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    if (!res || from == to)
        return;
    D3D12_RESOURCE_BARRIER b {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = { res, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to };
    list->ResourceBarrier(1, &b);
}

struct SharedSurf
{
    ComPtr<ID3D11Texture2D> tex11;
    ComPtr<IDXGIKeyedMutex> mutex;
    ComPtr<ID3D12Resource> tex12;
    ComPtr<ID3D11VideoProcessorInputView> inView;
    ComPtr<ID3D11VideoProcessorOutputView> outView;
};

struct VsrSlot
{
    SharedSurf inputSurf;
    SharedSurf outputSurf;
    ComPtr<ID3D12Resource> inConvTex; // allocated only when vpeInFmt_ != colorFmt_
    ComPtr<ID3D12CommandAllocator> preAlloc;
    ComPtr<ID3D12GraphicsCommandList> preList;
    ComPtr<ID3D12CommandAllocator> postAlloc;
    ComPtr<ID3D12GraphicsCommandList> postList;
    ComPtr<ID3D12DescriptorHeap> copyHeap;
    uint64_t doneVal = 0;
};

class VsrUpscaler final : public INativeUpscaler
{
    static constexpr uint32_t kSlots = 2;

    UpscalerInitContext ctx_ {};
    HMODULE d3d11Mod_ = nullptr;
    ComPtr<ID3D11Device> dev11_;
    ComPtr<ID3D11Device5> dev11_5_;
    ComPtr<ID3D11DeviceContext> imm11_;
    ComPtr<ID3D11DeviceContext4> imm11_4_;
    ComPtr<ID3D11VideoDevice> vidDev_;
    ComPtr<ID3D11VideoContext> vidCtx_;
    ComPtr<ID3D11VideoContext1> vidCtx1_;
    ComPtr<ID3D11VideoProcessorEnumerator> vpeEnum_;
    ComPtr<ID3D11VideoProcessor> vpeProc_;

    ComPtr<ID3D12Fence> readyFence12_;
    ComPtr<ID3D11Fence> readyFence11_;
    ComPtr<ID3D11Fence> revFence11_;
    ComPtr<ID3D12Fence> revFence12_;
    ComPtr<ID3D12Fence> slotFence12_;
    HANDLE waitEv_ = nullptr;
    uint64_t fenceSeq_ = 0;

    ComPtr<ID3D12RootSignature> copyRoot_;
    ComPtr<ID3D12PipelineState> copyPso_;

    VsrSlot slots_[kSlots] {};
    uint32_t inW_ = 0, inH_ = 0, outW_ = 0, outH_ = 0;
    DXGI_FORMAT colorFmt_ = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT vpeInFmt_ = DXGI_FORMAT_UNKNOWN;
    DXGI_FORMAT vpeOutFmt_ = DXGI_FORMAT_UNKNOWN;
    int appliedVsrQuality_ = -1;
    bool hdrPq_ = false;
    bool hdrScRgb_ = false;
    bool configured_ = false;
    std::string status_ = "VSR uninitialized";

    bool WaitFence12(ID3D12Fence* fence, uint64_t val)
    {
        if (!fence || val == 0 || fence->GetCompletedValue() >= val)
            return true;
        ResetEvent(waitEv_);
        return SUCCEEDED(fence->SetEventOnCompletion(val, waitEv_)) &&
               WaitForSingleObject(waitEv_, 2000) == WAIT_OBJECT_0;
    }

    void Drain()
    {
        if (!slotFence12_)
            return;
        for (auto& s : slots_)
            WaitFence12(slotFence12_.Get(), s.doneVal);
    }

    bool CreateCopyPipeline()
    {
        if (copyRoot_ && copyPso_)
            return true;
        HMODULE compMod = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto compileFn = compMod ? reinterpret_cast<decltype(&D3DCompile)>(GetProcAddress(compMod, "D3DCompile")) : nullptr;
        if (!compileFn)
            return false;
        ComPtr<ID3DBlob> code, err, sig;
        if (FAILED(compileFn(kCopyHlsl, std::strlen(kCopyHlsl), "VsrFmtCopy", nullptr, nullptr, "main", "cs_5_0",
                             D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err)))
            return false;
        D3D12_DESCRIPTOR_RANGE ranges[2] = {
            { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 },
            { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 0 },
        };
        D3D12_ROOT_PARAMETER p[3] {};
        for (int i = 0; i < 2; ++i)
        {
            p[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p[i].DescriptorTable = { 1, &ranges[i] };
        }
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        p[2].Constants = { 0, 0, 4 };
        D3D12_ROOT_SIGNATURE_DESC rsd {};
        rsd.NumParameters = 3;
        rsd.pParameters = p;
        if (FAILED(D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
            FAILED(ctx_.device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
                                                    IID_PPV_ARGS(&copyRoot_))))
            return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso {};
        pso.pRootSignature = copyRoot_.Get();
        pso.CS = { code->GetBufferPointer(), code->GetBufferSize() };
        return SUCCEEDED(ctx_.device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&copyPso_)));
    }

    bool CreateSharedSurf(SharedSurf& out, uint32_t w, uint32_t h, DXGI_FORMAT fmt, bool isInput)
    {
        D3D11_TEXTURE2D_DESC d {};
        d.Width = w;
        d.Height = h;
        d.ArraySize = 1;
        d.MipLevels = 1;
        d.Format = fmt;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;

        if (FAILED(dev11_->CreateTexture2D(&d, nullptr, &out.tex11)))
            return false;
        ComPtr<IDXGIResource1> dxgiRes;
        HANDLE sh = nullptr;
        if (FAILED(out.tex11.As(&out.mutex)) || FAILED(out.tex11.As(&dxgiRes)) ||
            FAILED(dxgiRes->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                               nullptr, &sh)))
            return false;
        const HRESULT openHr = ctx_.device->OpenSharedHandle(sh, IID_PPV_ARGS(&out.tex12));
        CloseHandle(sh);
        if (FAILED(openHr))
            return false;

        if (isInput)
        {
            D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC vd {};
            vd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
            return SUCCEEDED(vidDev_->CreateVideoProcessorInputView(out.tex11.Get(), vpeEnum_.Get(), &vd, &out.inView));
        }
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC vd {};
        vd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        return SUCCEEDED(vidDev_->CreateVideoProcessorOutputView(out.tex11.Get(), vpeEnum_.Get(), &vd, &out.outView));
    }

    DXGI_FORMAT PickVpeFormat(DXGI_FORMAT pref, bool isInput)
    {
        const UINT reqBit = isInput ? D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT
                                    : D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT;
        DXGI_FORMAT cands[3] = {
            pref,
            hdrPq_ ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_FORMAT_R8G8B8A8_UNORM,
        };
        for (DXGI_FORMAT f : cands)
        {
            if (f == DXGI_FORMAT_UNKNOWN)
                continue;
            UINT sup = 0;
            if (SUCCEEDED(vpeEnum_->CheckVideoProcessorFormat(f, &sup)) && (sup & reqBit))
                return f;
        }
        return DXGI_FORMAT_UNKNOWN;
    }

  public:
    ~VsrUpscaler() override { Shutdown(); }
    UpscalerKind Kind() const override { return UpscalerKind::IntelVsr; }
    const char* Name() const override { return "Intel VSR"; }
    const char* StatusText() const override { return status_.c_str(); }
    bool RequiresQueueExecution() const override { return true; }

    bool Initialize(const UpscalerInitContext& ctx) override
    {
        Shutdown();
        ctx_ = ctx;
        if (!ctx_.adapter || !ctx_.device || !ctx_.queue)
        {
            status_ = "VSR invalid device";
            return false;
        }

        DXGI_ADAPTER_DESC1 desc {};
        if (FAILED(ctx_.adapter->GetDesc1(&desc)) || desc.VendorId != 0x8086)
        {
            status_ = "VSR requires Intel GPU";
            return false;
        }

        d3d11Mod_ = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        auto createFn = d3d11Mod_ ? reinterpret_cast<decltype(&D3D11CreateDevice)>(
                                        GetProcAddress(d3d11Mod_, "D3D11CreateDevice"))
                                  : nullptr;
        if (!createFn ||
            FAILED(createFn(ctx_.adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                            D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0,
                            D3D11_SDK_VERSION, &dev11_, nullptr, &imm11_)) ||
            FAILED(dev11_.As(&dev11_5_)) || FAILED(imm11_.As(&imm11_4_)) || FAILED(dev11_.As(&vidDev_)) ||
            FAILED(imm11_.As(&vidCtx_)))
        {
            status_ = "VSR D3D11 video device unavailable";
            if (ctx_.log)
                ctx_.log("ERR", "UpscalerVsr: D3D11CreateDevice(VIDEO_SUPPORT) failed");
            Shutdown();
            return false;
        }
        imm11_.As(&vidCtx1_);

        if (FAILED(ctx_.device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&readyFence12_))) ||
            FAILED(ctx_.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&slotFence12_))) ||
            FAILED(dev11_5_->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&revFence11_))))
        {
            status_ = "VSR shared fence creation failed";
            Shutdown();
            return false;
        }

        HANDLE hReady = nullptr, hRev = nullptr;
        if (FAILED(ctx_.device->CreateSharedHandle(readyFence12_.Get(), nullptr, GENERIC_ALL, nullptr, &hReady)))
        {
            Shutdown();
            return false;
        }
        const HRESULT hrOpenReady = dev11_5_->OpenSharedFence(hReady, IID_PPV_ARGS(&readyFence11_));
        CloseHandle(hReady);
        if (FAILED(hrOpenReady) || FAILED(revFence11_->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &hRev)))
        {
            Shutdown();
            return false;
        }
        const HRESULT hrOpenRev = ctx_.device->OpenSharedHandle(hRev, IID_PPV_ARGS(&revFence12_));
        CloseHandle(hRev);
        waitEv_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        if (FAILED(hrOpenRev) || !waitEv_ || !CreateCopyPipeline())
        {
            status_ = "VSR pipeline init failed";
            Shutdown();
            return false;
        }

        status_ = "Intel VSR ready";
        if (ctx_.log)
            ctx_.log("INFO", "UpscalerVsr: initialized D3D11 Intel VPE backend");
        return true;
    }

    bool EnsureConfigured(uint32_t inW, uint32_t inH, uint32_t outW, uint32_t outH,
                          DXGI_FORMAT colorFormat, bool hdrPq, bool hdrScRgb, bool /*depthInverted*/,
                          const UpscalerOptions& opts) override
    {
        if (!dev11_)
            return false;
        const int vsrQ = std::clamp(opts.vsrQuality, 0, 2);
        if (configured_ && inW_ == inW && inH_ == inH && outW_ == outW && outH_ == outH &&
            colorFmt_ == colorFormat && hdrPq_ == hdrPq && hdrScRgb_ == hdrScRgb && appliedVsrQuality_ == vsrQ)
            return true;

        Drain();
        configured_ = false;
        for (auto& s : slots_)
            s = {};
        vpeProc_.Reset();
        vpeEnum_.Reset();

        inW_ = inW;
        inH_ = inH;
        outW_ = outW;
        outH_ = outH;
        colorFmt_ = colorFormat;
        hdrPq_ = hdrPq;
        hdrScRgb_ = hdrScRgb;
        appliedVsrQuality_ = vsrQ;

        if (hdrScRgb_)
        {
            status_ = "VSR bypass (scRGB unsupported)";
            return false;
        }
        if (inW == 0 || inH == 0 || outW == 0 || outH == 0 || (inW >= outW && inH >= outH))
        {
            status_ = "VSR standby (need out > in)";
            return false;
        }

        D3D11_VIDEO_PROCESSOR_CONTENT_DESC cd {};
        cd.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        cd.InputFrameRate = { 60, 1 };
        cd.OutputFrameRate = { 60, 1 };
        cd.InputWidth = inW;
        cd.InputHeight = inH;
        cd.OutputWidth = outW;
        cd.OutputHeight = outH;
        cd.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

        if (FAILED(vidDev_->CreateVideoProcessorEnumerator(&cd, &vpeEnum_)) || !vpeEnum_)
        {
            status_ = "VSR enumerator failed";
            return false;
        }

        vpeInFmt_ = PickVpeFormat(colorFormat, true);
        vpeOutFmt_ = PickVpeFormat(colorFormat, false);
        if (vpeInFmt_ == DXGI_FORMAT_UNKNOWN || vpeOutFmt_ == DXGI_FORMAT_UNKNOWN ||
            FAILED(vidDev_->CreateVideoProcessor(vpeEnum_.Get(), 0, &vpeProc_)))
        {
            status_ = "VSR format unsupported";
            return false;
        }

        UINT version = 3, mode = 1;
        UINT scaling = (vsrQ == 1) ? 1u : (vsrQ == 2 ? 0u : 2u);
        IntelVpeExt ext { 0x01, &version };
        if (FAILED(vidCtx_->VideoProcessorSetOutputExtension(vpeProc_.Get(), &kIntelVpeGuid, sizeof(ext), &ext)))
        {
            status_ = "VSR Intel VPE ext(0x01) unsupported";
            return false;
        }
        ext = { 0x20, &mode };
        if (FAILED(vidCtx_->VideoProcessorSetOutputExtension(vpeProc_.Get(), &kIntelVpeGuid, sizeof(ext), &ext)))
        {
            status_ = "VSR Intel VPE ext(0x20) unsupported";
            return false;
        }
        ext = { 0x37, &scaling };
        if (FAILED(vidCtx_->VideoProcessorSetStreamExtension(vpeProc_.Get(), 0, &kIntelVpeGuid, sizeof(ext), &ext)))
        {
            status_ = "VSR Intel VPE ext(0x37) unsupported";
            return false;
        }

        const RECT srcRc { 0, 0, static_cast<LONG>(inW), static_cast<LONG>(inH) };
        const RECT dstRc { 0, 0, static_cast<LONG>(outW), static_cast<LONG>(outH) };
        vidCtx_->VideoProcessorSetStreamSourceRect(vpeProc_.Get(), 0, TRUE, &srcRc);
        vidCtx_->VideoProcessorSetStreamDestRect(vpeProc_.Get(), 0, TRUE, &dstRc);
        vidCtx_->VideoProcessorSetOutputTargetRect(vpeProc_.Get(), TRUE, &dstRc);
        vidCtx_->VideoProcessorSetStreamFrameFormat(vpeProc_.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        vidCtx_->VideoProcessorSetStreamAutoProcessingMode(vpeProc_.Get(), 0, FALSE);
        if (vidCtx1_)
        {
            const auto cs = hdrPq_ ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
            vidCtx1_->VideoProcessorSetStreamColorSpace1(vpeProc_.Get(), 0, cs);
            vidCtx1_->VideoProcessorSetOutputColorSpace1(vpeProc_.Get(), cs);
        }

        for (auto& s : slots_)
        {
            if (!CreateSharedSurf(s.inputSurf, inW, inH, vpeInFmt_, true) ||
                !CreateSharedSurf(s.outputSurf, outW, outH, vpeOutFmt_, false))
            {
                status_ = "VSR shared surface alloc failed";
                return false;
            }
            if (vpeInFmt_ != colorFormat)
            {
                D3D12_HEAP_PROPERTIES hp {};
                hp.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC rd {};
                rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                rd.Width = inW;
                rd.Height = inH;
                rd.DepthOrArraySize = 1;
                rd.MipLevels = 1;
                rd.Format = vpeInFmt_;
                rd.SampleDesc.Count = 1;
                rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                if (FAILED(ctx_.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                                D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                                IID_PPV_ARGS(&s.inConvTex))))
                {
                    status_ = "VSR inConvTex alloc failed";
                    return false;
                }
            }
            D3D12_DESCRIPTOR_HEAP_DESC hd {};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.NumDescriptors = 4; // [0..1] pre copy, [2..3] post copy
            hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(ctx_.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&s.copyHeap))) ||
                FAILED(ctx_.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.preAlloc))) ||
                FAILED(ctx_.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.preAlloc.Get(), nullptr,
                                                      IID_PPV_ARGS(&s.preList))) ||
                FAILED(s.preList->Close()) ||
                FAILED(ctx_.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&s.postAlloc))) ||
                FAILED(ctx_.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, s.postAlloc.Get(), nullptr,
                                                      IID_PPV_ARGS(&s.postList))) ||
                FAILED(s.postList->Close()))
            {
                status_ = "VSR cmdlist alloc failed";
                return false;
            }
        }

        configured_ = true;
        const char* qTag = (scaling == 2) ? "VSR-AI" : (scaling == 1 ? "VPE-Fast" : "VPE-Basic");
        char buf[128] {};
        std::snprintf(buf, sizeof(buf), "Intel %s %ux%u->%ux%u (fmt %u/%u)", qTag, inW, inH, outW, outH,
                      unsigned(vpeInFmt_), unsigned(vpeOutFmt_));
        status_ = buf;
        if (ctx_.log)
            ctx_.log("INFO", "UpscalerVsr: configured %s", buf);
        return true;
    }

    bool Execute(const UpscaleParams& params) override
    {
        if (!configured_ || !params.queue || !params.colorIn || !params.colorOut)
            return false;

        auto& s = slots_[params.frameId % kSlots];
        if (!WaitFence12(slotFence12_.Get(), s.doneVal))
            return false;

        const UINT inc = ctx_.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto recordFmtCopy = [&](ID3D12GraphicsCommandList* list, UINT baseSlot, ID3D12Resource* src, DXGI_FORMAT srcFmt,
                                 ID3D12Resource* dst, DXGI_FORMAT dstFmt, uint32_t w, uint32_t h)
        {
            auto hCpu = s.copyHeap->GetCPUDescriptorHandleForHeapStart();
            hCpu.ptr += SIZE_T(baseSlot) * inc;
            D3D12_SHADER_RESOURCE_VIEW_DESC sd {};
            sd.Format = srcFmt;
            sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sd.Texture2D.MipLevels = 1;
            ctx_.device->CreateShaderResourceView(src, &sd, hCpu);

            hCpu.ptr += inc;
            D3D12_UNORDERED_ACCESS_VIEW_DESC ud {};
            ud.Format = dstFmt;
            ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            ctx_.device->CreateUnorderedAccessView(dst, nullptr, &ud, hCpu);

            ID3D12DescriptorHeap* heaps[] = { s.copyHeap.Get() };
            list->SetDescriptorHeaps(1, heaps);
            list->SetComputeRootSignature(copyRoot_.Get());
            auto hGpu = s.copyHeap->GetGPUDescriptorHandleForHeapStart();
            hGpu.ptr += UINT64(baseSlot) * inc;
            list->SetComputeRootDescriptorTable(0, hGpu);
            hGpu.ptr += inc;
            list->SetComputeRootDescriptorTable(1, hGpu);
            const uint32_t c[4] = { w, h, 0u, 0u };
            list->SetComputeRoot32BitConstants(2, 4, c, 0);
            list->SetPipelineState(copyPso_.Get());
            list->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
        };

        // 1. Copy colorIn (NON_PIXEL_SHADER_RESOURCE) -> shared VPE input (COMMON)
        if (FAILED(s.preAlloc->Reset()) || FAILED(s.preList->Reset(s.preAlloc.Get(), nullptr)))
            return false;

        if (vpeInFmt_ == colorFmt_)
        {
            Barrier(s.preList.Get(), params.colorIn, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                    D3D12_RESOURCE_STATE_COPY_SOURCE);
            Barrier(s.preList.Get(), s.inputSurf.tex12.Get(), D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_COPY_DEST);
            s.preList->CopyResource(s.inputSurf.tex12.Get(), params.colorIn);
            Barrier(s.preList.Get(), s.inputSurf.tex12.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_STATE_COMMON);
            Barrier(s.preList.Get(), params.colorIn, D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        }
        else
        {
            Barrier(s.preList.Get(), s.inConvTex.Get(), D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            recordFmtCopy(s.preList.Get(), 0u, params.colorIn, colorFmt_, s.inConvTex.Get(), vpeInFmt_, inW_, inH_);
            Barrier(s.preList.Get(), s.inConvTex.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    D3D12_RESOURCE_STATE_COPY_SOURCE);
            Barrier(s.preList.Get(), s.inputSurf.tex12.Get(), D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_COPY_DEST);
            s.preList->CopyResource(s.inputSurf.tex12.Get(), s.inConvTex.Get());
            Barrier(s.preList.Get(), s.inputSurf.tex12.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_STATE_COMMON);
            Barrier(s.preList.Get(), s.inConvTex.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_COMMON);
        }
        if (FAILED(s.preList->Close()))
            return false;

        ID3D12CommandList* preCmd = s.preList.Get();
        params.queue->ExecuteCommandLists(1, &preCmd);

        const uint64_t val = ++fenceSeq_;
        if (FAILED(params.queue->Signal(readyFence12_.Get(), val)) ||
            FAILED(imm11_4_->Wait(readyFence11_.Get(), val)))
            return false;

        // 2. Run Intel VPE VideoProcessorBlt on D3D11
        bool bltOk = false;
        if (s.inputSurf.mutex->AcquireSync(0, 100) == S_OK)
        {
            if (s.outputSurf.mutex->AcquireSync(0, 100) == S_OK)
            {
                D3D11_VIDEO_PROCESSOR_STREAM stream {};
                stream.Enable = TRUE;
                stream.InputFrameOrField = static_cast<UINT>(params.frameId);
                stream.pInputSurface = s.inputSurf.inView.Get();
                bltOk = SUCCEEDED(vidCtx_->VideoProcessorBlt(vpeProc_.Get(), s.outputSurf.outView.Get(),
                                                             static_cast<UINT>(params.frameId), 1, &stream));
                s.outputSurf.mutex->ReleaseSync(0);
            }
            s.inputSurf.mutex->ReleaseSync(0);
        }

        if (FAILED(imm11_4_->Signal(revFence11_.Get(), val)))
            return false;
        imm11_->Flush();
        if (FAILED(params.queue->Wait(revFence12_.Get(), val)))
            return false;
        if (!bltOk)
            return false;

        // 3. Copy shared VPE output (COMMON) -> params.colorOut (UNORDERED_ACCESS)
        if (FAILED(s.postAlloc->Reset()) || FAILED(s.postList->Reset(s.postAlloc.Get(), nullptr)))
            return false;

        if (vpeOutFmt_ == colorFmt_)
        {
            Barrier(s.postList.Get(), s.outputSurf.tex12.Get(), D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_COPY_SOURCE);
            Barrier(s.postList.Get(), params.colorOut, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                    D3D12_RESOURCE_STATE_COPY_DEST);
            s.postList->CopyResource(params.colorOut, s.outputSurf.tex12.Get());
            Barrier(s.postList.Get(), params.colorOut, D3D12_RESOURCE_STATE_COPY_DEST,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            Barrier(s.postList.Get(), s.outputSurf.tex12.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE,
                    D3D12_RESOURCE_STATE_COMMON);
        }
        else
        {
            Barrier(s.postList.Get(), s.outputSurf.tex12.Get(), D3D12_RESOURCE_STATE_COMMON,
                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            recordFmtCopy(s.postList.Get(), 2u, s.outputSurf.tex12.Get(), vpeOutFmt_, params.colorOut, colorFmt_, outW_,
                          outH_);
            Barrier(s.postList.Get(), s.outputSurf.tex12.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                    D3D12_RESOURCE_STATE_COMMON);
        }
        if (FAILED(s.postList->Close()))
            return false;

        ID3D12CommandList* postCmd = s.postList.Get();
        params.queue->ExecuteCommandLists(1, &postCmd);
        params.queue->Signal(slotFence12_.Get(), val);
        s.doneVal = val;
        return true;
    }

    void Shutdown() override
    {
        Drain();
        configured_ = false;
        for (auto& s : slots_)
            s = {};
        copyPso_.Reset();
        copyRoot_.Reset();
        vpeProc_.Reset();
        vpeEnum_.Reset();
        readyFence12_.Reset();
        readyFence11_.Reset();
        revFence11_.Reset();
        revFence12_.Reset();
        slotFence12_.Reset();
        vidCtx1_.Reset();
        vidCtx_.Reset();
        vidDev_.Reset();
        imm11_4_.Reset();
        imm11_.Reset();
        dev11_5_.Reset();
        dev11_.Reset();
        if (waitEv_)
        {
            CloseHandle(waitEv_);
            waitEv_ = nullptr;
        }
        if (d3d11Mod_)
        {
            FreeLibrary(d3d11Mod_);
            d3d11Mod_ = nullptr;
        }
        inW_ = inH_ = outW_ = outH_ = 0;
        colorFmt_ = vpeInFmt_ = vpeOutFmt_ = DXGI_FORMAT_UNKNOWN;
    }
};
} // namespace

std::unique_ptr<INativeUpscaler> CreateVsrUpscaler()
{
    return std::make_unique<VsrUpscaler>();
}
} // namespace ovl

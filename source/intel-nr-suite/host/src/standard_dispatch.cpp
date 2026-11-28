#include "standard_dispatch.h"
#include <d3dcompiler.h>
#include "ffx_api/ffx_upscale.h"
#include "ffx_api/dx12/ffx_api_dx12.h"

using Microsoft::WRL::ComPtr;
namespace optihost
{
namespace
{
void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
             D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    if (before == after) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = { resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after };
    list->ResourceBarrier(1, &b);
}

// Presentation/color conversion only. Enhancement is dispatched through the SDK.
constexpr char kPresentShader[] = R"(
Texture2D<float4> color : register(t0);
SamplerState sampler0 : register(s0);
cbuffer Options : register(b0) { uint scRgb; }
struct V { float4 p : SV_Position; float2 uv : TEXCOORD0; };
V VS(uint id : SV_VertexID) {
    V v; v.uv = float2((id << 1) & 2, id & 2);
    v.p = float4(v.uv * float2(2,-2) + float2(-1,1), 0, 1); return v;
}
float3 PQ(float3 nits) {
    float3 p = pow(max(nits,0) / 10000.0, 0.1593017578125);
    return pow((0.8359375 + 18.8515625*p)/(1.0+18.6875*p),78.84375);
}
float3 FromPQ(float3 encoded) {
    float3 p = pow(saturate(encoded),1.0/78.84375);
    return 10000.0*pow(max(p-0.8359375,0)/(18.8515625-18.6875*p),1.0/0.1593017578125);
}
float4 PS(V v) : SV_Target {
    float4 c = color.SampleLevel(sampler0,v.uv,0);
    if(scRgb == 2) {
        c.rgb = mul(float3x3(1.660491,-0.587641,-0.072850,
                            -0.124550,1.132900,-0.008349,
                            -0.018151,-0.100579,1.118730),FromPQ(c.rgb)/80.0);
    } else if(scRgb == 1) {
        float3 rec2020 = mul(float3x3(0.627404,0.329283,0.043313,
                                    0.069097,0.919540,0.011362,
                                    0.016391,0.088013,0.895595),c.rgb);
        c.rgb = PQ(rec2020 * 80.0);
    }
    return float4(c.rgb,1);
}
)";
}

bool StandardDispatch::Initialize(ID3D12Device* device, HMODULE proxy, const std::wstring& exeDir,
                                  uint32_t bufferCount, DXGI_FORMAT terminalFormat,
                                  void (*log)(const char*, ...))
{
    device_ = device;
    log_ = log;
    buffers_ = bufferCount;
    terminalFormat_ = terminalFormat;

    // Reuse OptiCaptureHost's normal NGX parameter/feature inlet, binding the
    // standard exports already supplied by both standard and customized
    // OptiScaler. No NVIDIA runtime or NR model DLL is loaded by the host.
#define BIND_NGX(member, name) member = proxy ? reinterpret_cast<decltype(member)>(GetProcAddress(proxy, name)) : nullptr
    BIND_NGX(ngxInit_, "NVSDK_NGX_D3D12_Init");
    BIND_NGX(ngxShutdown_, "NVSDK_NGX_D3D12_Shutdown1");
    BIND_NGX(ngxAllocate_, "NVSDK_NGX_D3D12_AllocateParameters");
    BIND_NGX(ngxDestroy_, "NVSDK_NGX_D3D12_DestroyParameters");
    BIND_NGX(ngxCreate_, "NVSDK_NGX_D3D12_CreateFeature");
    BIND_NGX(ngxRelease_, "NVSDK_NGX_D3D12_ReleaseFeature");
    BIND_NGX(ngxEvaluate_, "NVSDK_NGX_D3D12_EvaluateFeature");
#undef BIND_NGX
    if (ngxInit_ && ngxShutdown_ && ngxAllocate_ && ngxDestroy_ && ngxCreate_ && ngxRelease_ && ngxEvaluate_)
    {
        const auto rc = ngxInit_(0x4F43484Full, exeDir.c_str(), device_, nullptr, NVSDK_NGX_Version_API);
        ngxInitialized_ = NVSDK_NGX_SUCCEED(rc);
        log_("Standard OptiScaler NGX input probe on selected adapter: 0x%08X.", unsigned(rc));
    }

    // The SDK runtime is user-imported. Both supported standard names are used
    // by existing OptiScaler FFX hooks; no custom OptiScaler export is required.
    const wchar_t* files[] = { L"amd_fidelityfx_dx12.dll", L"amd_fidelityfx_loader_dx12.dll",
                               L"deps\\fsr\\amd_fidelityfx_dx12.dll",
                               L"deps\\fsr\\amd_fidelityfx_loader_dx12.dll" };
    for (auto file : files)
    {
        if (ngxInitialized_) break;
        const auto path = exeDir + file;
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        runtime_ = LoadLibraryExW(path.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        if (!runtime_) continue;
        ffxLoadFunctions(&api_, runtime_);
        if (api_.CreateContext && api_.DestroyContext && api_.Dispatch) break;
        FreeLibrary(runtime_);
        runtime_ = nullptr;
        api_ = {};
    }
    if (!ngxInitialized_)
        log_(runtime_ ? "Standard FidelityFX input runtime loaded; runtime context probes selected adapter LUID."
                      : "Standard input unavailable: import OptiScaler as dxgi.dll; presenting captured frames.");

    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 1;
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[0].DescriptorTable = { 1, &range };
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants = { 0, 0, 1 };
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rd{ 2, params, 1, &sampler,
                                D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT };
    ComPtr<ID3DBlob> sig, err, vs, ps;
    if (FAILED(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err)) ||
        FAILED(device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&root_))) ||
        FAILED(D3DCompile(kPresentShader, sizeof(kPresentShader), "present.hlsl", nullptr, nullptr, "VS", "vs_5_0", 0, 0, &vs, &err)) ||
        FAILED(D3DCompile(kPresentShader, sizeof(kPresentShader), "present.hlsl", nullptr, nullptr, "PS", "ps_5_0", 0, 0, &ps, &err)))
        return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root_.Get();
    pd.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    pd.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = terminalFormat_;
    pd.SampleDesc.Count = 1;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&present_)))) return false;
    pd.RTVFormats[0] = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (FAILED(device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&linearConvert_)))) return false;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = buffers_ * 2 + 2;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srv_)))) return false;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = buffers_ * 2;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtv_)))) return false;
    srvInc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    rtvInc_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return true;
}

bool StandardDispatch::MakeTexture(ComResource& out, uint32_t w, uint32_t h, DXGI_FORMAT fmt,
                                   D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = w; d.Height = h; d.DepthOrArraySize = 1; d.MipLevels = 1;
    d.Format = fmt; d.SampleDesc.Count = 1; d.Flags = flags;
    return SUCCEEDED(device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state,
                                                       nullptr, IID_PPV_ARGS(&out)));
}

void StandardDispatch::ReleaseContext()
{
    if (ngxFeature_) ngxRelease_(ngxFeature_);
    ngxFeature_ = nullptr;
    if (ngxParameters_) ngxDestroy_(ngxParameters_);
    ngxParameters_ = nullptr;
    if (context_ && api_.DestroyContext) api_.DestroyContext(&context_, nullptr);
    context_ = nullptr;
    output_.Reset(); flatDepth_.Reset(); zeroMotion_.Reset(); linearInput_.Reset();
    constantsReady_ = false; first_ = true; dispatchFailed_ = false;
}

bool StandardDispatch::Configure(const Frame& frame, uint32_t outputWidth, uint32_t outputHeight)
{
    const uint32_t flags = (frame.hdrPq ? 1u : 0u) | (frame.hdrScRgb ? 2u : 0u) |
                           (frame.depthInverted ? 4u : 0u);
    if (width_ == frame.width && height_ == frame.height && outWidth_ == outputWidth &&
        outHeight_ == outputHeight && colorFlags_ == flags) return true;
    ReleaseContext(); // caller drains its queue before changing this configuration
    width_ = frame.width; height_ = frame.height;
    outWidth_ = outputWidth; outHeight_ = outputHeight; colorFlags_ = flags;
    const auto uav = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (!MakeTexture(flatDepth_, width_, height_, DXGI_FORMAT_R32_FLOAT, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
        !MakeTexture(zeroMotion_, width_, height_, DXGI_FORMAT_R16G16_FLOAT, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS))
        return false;
    auto cpu = srv_->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(buffers_ * 2) * srvInc_;
    D3D12_UNORDERED_ACCESS_VIEW_DESC uv{};
    uv.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    uv.Format = DXGI_FORMAT_R32_FLOAT;
    device_->CreateUnorderedAccessView(flatDepth_.Get(), nullptr, &uv, cpu);
    cpu.ptr += srvInc_;
    uv.Format = DXGI_FORMAT_R16G16_FLOAT;
    device_->CreateUnorderedAccessView(zeroMotion_.Get(), nullptr, &uv, cpu);
    if (ngxInitialized_)
    {
        const auto rc = ngxAllocate_(&ngxParameters_);
        if (NVSDK_NGX_FAILED(rc) || !ngxParameters_)
        {
            log_("OptiScaler standard parameter allocation failed: 0x%08X; presenting captured frames.", unsigned(rc));
            return true;
        }
        auto* p = ngxParameters_;
        p->Set(NVSDK_NGX_Parameter_CreationNodeMask, 1u);
        p->Set(NVSDK_NGX_Parameter_VisibilityNodeMask, 1u);
        p->Set(NVSDK_NGX_Parameter_Width, width_);
        p->Set(NVSDK_NGX_Parameter_Height, height_);
        p->Set(NVSDK_NGX_Parameter_OutWidth, outWidth_);
        p->Set(NVSDK_NGX_Parameter_OutHeight, outHeight_);
        p->Set(NVSDK_NGX_Parameter_PerfQualityValue,
               int(width_ == outWidth_ && height_ == outHeight_ ?
                   NVSDK_NGX_PerfQuality_Value_DLAA : NVSDK_NGX_PerfQuality_Value_MaxQuality));
        int createFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
        if (frame.hdrPq || frame.hdrScRgb) createFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
        if (frame.depthInverted) createFlags |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
        p->Set(NVSDK_NGX_Parameter_DLSS_Feature_Create_Flags, createFlags);
        p->Set(NVSDK_NGX_Parameter_DLSS_Enable_Output_Subrects, 0);
        const auto fmt = frame.hdrPq || frame.hdrScRgb ? DXGI_FORMAT_R16G16B16A16_FLOAT : terminalFormat_;
        if (!MakeTexture(output_, outWidth_, outHeight_, fmt, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)) return false;
        if (frame.hdrPq && !MakeTexture(linearInput_, width_, height_, DXGI_FORMAT_R16G16B16A16_FLOAT,
            D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET)) return false;
        log_("OptiScaler standard input %ux%u -> %ux%u (%s); NR/upscaler/FG remain in Insert menu.",
             width_,height_,outWidth_,outHeight_,width_ == outWidth_ && height_ == outHeight_ ? "Native AA" : "upscale");
        return true;
    }
    if (!runtime_) return true;

    ffxCreateBackendDX12Desc backend{};
    backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
    backend.device = device_;
    // Existing OptiCaptureHost SDK 2.x compatibility chain (API version 4.1.1).
    struct Version { ffxCreateContextDescHeader header; uint32_t version; } version{};
    version.header.type = 0x0001000bu;
    version.version = (4u << 22) | (1u << 12) | 1u;
    version.header.pNext = &backend.header;
    ffxCreateContextDescUpscale desc{};
    desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    desc.header.pNext = &version.header;
    desc.maxRenderSize = { width_, height_ };
    desc.maxUpscaleSize = { outWidth_, outHeight_ };
    if (!frame.hdrScRgb) desc.flags |= FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
    if (frame.hdrPq || frame.hdrScRgb) desc.flags |= FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE;
    if (frame.depthInverted) desc.flags |= FFX_UPSCALE_ENABLE_DEPTH_INVERTED;
    const auto rc = api_.CreateContext(&context_, &desc.header, nullptr);
    if (rc != FFX_API_RETURN_OK || !context_)
    {
        context_ = nullptr;
        log_("Standard FidelityFX context unsupported on selected adapter/runtime (code %u); presenting captured frames.", unsigned(rc));
        return true;
    }
    const auto fmt = frame.hdrScRgb ? DXGI_FORMAT_R16G16B16A16_FLOAT : terminalFormat_;
    if (!MakeTexture(output_, outWidth_, outHeight_, fmt, uav, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)) return false;
    log_("Standard SDK input %ux%u -> %ux%u (%s); enhancements controlled by OptiScaler Insert menu.",
         width_, height_, outWidth_, outHeight_, width_ == outWidth_ && height_ == outHeight_ ? "Native AA" : "upscale");
    return true;
}

bool StandardDispatch::Record(ID3D12GraphicsCommandList* list, Frame& frame,
                              ID3D12Resource* backBuffer, uint32_t slot)
{
    ID3D12DescriptorHeap* heaps[] = { srv_.Get() };
    list->SetDescriptorHeaps(1, heaps);
    if (!constantsReady_)
    {
        auto cpu = srv_->GetCPUDescriptorHandleForHeapStart();
        auto gpu = srv_->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += static_cast<SIZE_T>(buffers_ * 2) * srvInc_;
        gpu.ptr += static_cast<UINT64>(buffers_ * 2) * srvInc_;
        const float depth[] = { 0.5f, 0, 0, 0 }, zero[] = { 0, 0, 0, 0 };
        list->ClearUnorderedAccessViewFloat(gpu, cpu, flatDepth_.Get(), depth, 0, nullptr);
        cpu.ptr += srvInc_; gpu.ptr += srvInc_;
        list->ClearUnorderedAccessViewFloat(gpu, cpu, zeroMotion_.Get(), zero, 0, nullptr);
        Barrier(list, flatDepth_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Barrier(list, zeroMotion_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        constantsReady_ = true;
    }
    ID3D12Resource* shown = frame.color;
    auto shownState = frame.colorState;
    bool shownScRgb = frame.hdrScRgb;
    if ((context_ || ngxParameters_) && !dispatchFailed_)
    {
        Frame apiFrame = frame;
        if (ngxParameters_ && frame.hdrPq)
        {
            // NGX's standard HDR inlet is linear; decode PQ before dispatch,
            // then encode the linear output to the HDR10 terminal at Present.
            Draw(list, frame.color, frame.colorState, linearInput_.Get(),
                 D3D12_RESOURCE_STATE_RENDER_TARGET,width_,height_,slot*2,2,linearConvert_.Get());
            Barrier(list,linearInput_.Get(),D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            apiFrame.color = linearInput_.Get();
            apiFrame.colorState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            apiFrame.hdrPq = false; apiFrame.hdrScRgb = true;
        }
        Barrier(list, frame.color, frame.colorState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (frame.depth) Barrier(list, frame.depth, frame.depthState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (frame.motionVectors) Barrier(list, frame.motionVectors, frame.motionState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        ffxDispatchDescUpscale d{};
        d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
        d.commandList = list;
        d.color = ffxApiGetResourceDX12(frame.color, FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.depth = ffxApiGetResourceDX12(frame.depth ? frame.depth : flatDepth_.Get(), FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.motionVectors = ffxApiGetResourceDX12(frame.motionVectors ? frame.motionVectors : zeroMotion_.Get(), FFX_API_RESOURCE_STATE_COMPUTE_READ);
        d.output = ffxApiGetResourceDX12(output_.Get(), FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        d.motionVectorScale = { frame.motionScaleX, frame.motionScaleY };
        d.renderSize = { frame.width, frame.height };
        d.upscaleSize = { outWidth_, outHeight_ };
        d.frameTimeDelta = frame.frameTimeMs;
        d.preExposure = 1.0f;
        d.reset = first_ || frame.reset;
        d.cameraNear = 0.1f; d.cameraFar = 1000.0f;
        d.cameraFovAngleVertical = 1.04719755f; d.viewSpaceToMetersFactor = 1.0f;
        d.flags = frame.hdrPq ? FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_PQ :
                  frame.hdrScRgb ? 0u : FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
        const auto rc = ngxParameters_ ?
            (RecordNgx(list, apiFrame) ? FFX_API_RETURN_OK : FFX_API_RETURN_ERROR) : api_.Dispatch(&context_, &d.header);
        first_ = false;
        Barrier(list, frame.color, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, frame.colorState);
        if (frame.depth) Barrier(list, frame.depth, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, frame.depthState);
        if (frame.motionVectors) Barrier(list, frame.motionVectors, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, frame.motionState);
        if (linearInput_) Barrier(list,linearInput_.Get(),D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_RENDER_TARGET);
        if (rc == FFX_API_RETURN_OK)
        {
            shown = output_.Get(); shownState = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            shownScRgb = ngxParameters_ ? (frame.hdrPq || frame.hdrScRgb) : frame.hdrScRgb;
        }
        else
        {
            dispatchFailed_ = true;
            log_("Standard dispatch failed (%u); presenting captured frames, menu remains available.", unsigned(rc));
        }
    }
    Draw(list,shown,shownState,backBuffer,D3D12_RESOURCE_STATE_PRESENT,
         outWidth_,outHeight_,slot*2+1,shownScRgb ? 1u : 0u,present_.Get());
    return true;
}

void StandardDispatch::Draw(ID3D12GraphicsCommandList* list, ID3D12Resource* shown,
                            D3D12_RESOURCE_STATES shownState, ID3D12Resource* target,
                            D3D12_RESOURCE_STATES targetState, uint32_t width,uint32_t height,
                            uint32_t descriptorSlot,uint32_t conversion,ID3D12PipelineState* pipeline)
{
    Barrier(list,shown,shownState,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    Barrier(list,target,targetState,D3D12_RESOURCE_STATE_RENDER_TARGET);
    ID3D12DescriptorHeap* heaps[] = {srv_.Get()};
    auto cpu = srv_->GetCPUDescriptorHandleForHeapStart();
    auto gpu = srv_->GetGPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(descriptorSlot) * srvInc_;
    gpu.ptr += static_cast<UINT64>(descriptorSlot) * srvInc_;
    D3D12_SHADER_RESOURCE_VIEW_DESC sv{};
    sv.Format = shown->GetDesc().Format;
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sv.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(shown, &sv, cpu);
    auto rt = rtv_->GetCPUDescriptorHandleForHeapStart();
    rt.ptr += static_cast<SIZE_T>(descriptorSlot) * rtvInc_;
    device_->CreateRenderTargetView(target, nullptr, rt);
    list->SetDescriptorHeaps(1, heaps);
    list->SetPipelineState(pipeline); list->SetGraphicsRootSignature(root_.Get());
    list->SetGraphicsRootDescriptorTable(0, gpu);
    list->SetGraphicsRoot32BitConstant(1, conversion, 0);
    D3D12_VIEWPORT vp{ 0, 0, float(width), float(height), 0, 1 };
    D3D12_RECT sc{ 0, 0, LONG(width), LONG(height) };
    list->RSSetViewports(1, &vp); list->RSSetScissorRects(1, &sc);
    list->OMSetRenderTargets(1, &rt, FALSE, nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    Barrier(list, shown, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, shownState);
    Barrier(list,target,D3D12_RESOURCE_STATE_RENDER_TARGET,targetState);
}

void StandardDispatch::Shutdown()
{
    ReleaseContext();
    if (ngxInitialized_) ngxShutdown_(device_);
    ngxInitialized_ = false;
    present_.Reset(); linearConvert_.Reset(); root_.Reset(); srv_.Reset(); rtv_.Reset();
    if (runtime_) FreeLibrary(runtime_);
    runtime_ = nullptr; api_ = {}; device_ = nullptr;
    width_ = height_ = outWidth_ = outHeight_ = 0;
}

bool StandardDispatch::RecordNgx(ID3D12GraphicsCommandList* list, const Frame& frame)
{
    auto* p = ngxParameters_;
    if (!ngxFeature_)
    {
        const auto rc = ngxCreate_(list, NVSDK_NGX_Feature_SuperSampling, p, &ngxFeature_);
        if (NVSDK_NGX_FAILED(rc) || !ngxFeature_)
        {
            log_("OptiScaler standard feature creation failed: 0x%08X.", unsigned(rc));
            return false;
        }
    }
    p->Set(NVSDK_NGX_Parameter_Color, frame.color);
    p->Set(NVSDK_NGX_Parameter_Output, output_.Get());
    p->Set(NVSDK_NGX_Parameter_Depth, frame.depth ? frame.depth : flatDepth_.Get());
    p->Set(NVSDK_NGX_Parameter_MotionVectors, frame.motionVectors ? frame.motionVectors : zeroMotion_.Get());
    p->Set(NVSDK_NGX_Parameter_Jitter_Offset_X, 0.0f);
    p->Set(NVSDK_NGX_Parameter_Jitter_Offset_Y, 0.0f);
    p->Set(NVSDK_NGX_Parameter_MV_Scale_X, frame.motionScaleX);
    p->Set(NVSDK_NGX_Parameter_MV_Scale_Y, frame.motionScaleY);
    p->Set(NVSDK_NGX_Parameter_Reset, first_ || frame.reset ? 1 : 0);
    p->Set(NVSDK_NGX_Parameter_Sharpness, 0.0f);
    p->Set(NVSDK_NGX_Parameter_DLSS_Pre_Exposure, 1.0f);
    p->Set(NVSDK_NGX_Parameter_FrameTimeDeltaInMsec, frame.frameTimeMs);
    p->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Width, frame.width);
    p->Set(NVSDK_NGX_Parameter_DLSS_Render_Subrect_Dimensions_Height, frame.height);
    const auto rc = ngxEvaluate_(list, ngxFeature_, p, nullptr);
    if (NVSDK_NGX_FAILED(rc)) log_("OptiScaler standard evaluate failed: 0x%08X.", unsigned(rc));
    return NVSDK_NGX_SUCCEED(rc);
}
}

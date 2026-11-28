// Thin D3D12 port of Magpie AmdOpticalFlowProvider / FrameGuidanceService.
// Magpie-derived portions: GNU GPL version 3; see licenses/Magpie-GPL-3.0.txt.
// FidelityFX SDK: AMD MIT notice is preserved in licenses/FidelityFX-MIT.txt.
#include "host_modules.h"
#include "guidance_contract.h"
#include "magpie_shaders.h"
#include <d3dcompiler.h>
#include <ffx_dx12.h>
#include <ffx_opticalflow.h>
#include <wrl/client.h>
#include <vector>
#include <string>

using Microsoft::WRL::ComPtr;

// The SDK backend calls this one DXGI symbol for adapter capabilities. Resolve
// the real system DLL by absolute path, preserving the host's separate proxy
// factory path and avoiding a static/delay dxgi.dll dependency.
extern "C" HRESULT WINAPI CreateDXGIFactory2(UINT flags, REFIID iid, void** factory)
{
    using Factory = HRESULT(WINAPI*)(UINT, REFIID, void**);
    static const Factory systemFactory = []() -> Factory
    {
        wchar_t systemDirectory[MAX_PATH]{};
        const UINT length = GetSystemDirectoryW(systemDirectory, ARRAYSIZE(systemDirectory));
        if (!length || length >= ARRAYSIZE(systemDirectory)) return nullptr;
        const std::wstring path = std::wstring(systemDirectory, length) + L"\\dxgi.dll";
        const HMODULE module = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return module ? reinterpret_cast<Factory>(GetProcAddress(module, "CreateDXGIFactory2")) : nullptr;
    }();
    return systemFactory ? systemFactory(flags, iid, factory) : DXGI_ERROR_UNSUPPORTED;
}

namespace optihost
{
namespace
{
void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
{
    if (before == after) return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list->ResourceBarrier(1, &barrier);
}

guidance::Identity IdentityOf(const Frame& frame)
{
    return {frame.frameId, frame.width, frame.height, frame.color};
}

bool MatchesExtent(ID3D12Resource* resource, uint32_t width, uint32_t height)
{
    if (!resource) return false;
    const auto desc = resource->GetDesc();
    return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
           desc.Width == width && desc.Height == height &&
           desc.DepthOrArraySize == 1 && desc.SampleDesc.Count == 1;
}

class AmdGuidance final : public FrameModule
{
  public:
    ~AmdGuidance() override { Shutdown(); }

    bool Initialize(const ModuleContext& context) override
    {
        context_ = context;
        if (!context.device || !context.queue) return false;
        D3D12_FEATURE_DATA_SHADER_MODEL shader{D3D_SHADER_MODEL_6_2};
        D3D12_FEATURE_DATA_D3D12_OPTIONS1 options{};
        D3D12_FEATURE_DATA_FORMAT_SUPPORT sparse{DXGI_FORMAT_R16G16_SINT};
        if (FAILED(context.device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader, sizeof(shader))) ||
            shader.HighestShaderModel < D3D_SHADER_MODEL_6_2 ||
            FAILED(context.device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS1, &options, sizeof(options))) ||
            !options.WaveOps ||
            FAILED(context.device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &sparse, sizeof(sparse))) ||
            !(sparse.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE))
        {
            Log("AMD OF unavailable: selected adapter needs SM 6.2, wave ops and R16G16_SINT UAV stores.");
            return false;
        }
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event_ || FAILED(context.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&drainFence_))))
            return false;
        wchar_t path[32768]{};
        const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        if (!length || length >= ARRAYSIZE(path)) return false;
        std::wstring ini(path, length);
        ini.resize(ini.find_last_of(L"\\/") + 1);
        ini += L"OptiHost.ini";
        zeroDepth_ = GetPrivateProfileIntW(L"Guidance", L"ZeroDepth", 0, ini.c_str()) != 0;
        if (!CreateShaders()) return false;
        Log("AMD FidelityFX OF ready: source-resolution quality, current-to-previous/source pixels; fixed depth %s.",
            zeroDepth_ ? "0" : "0.5");
        return true;
    }

    // SCD must reach the standard OptiScaler dispatch for this very frame.
    bool RequiresCompletion() const override { return true; }

    bool Record(ID3D12GraphicsCommandList* list, Frame& frame) override
    {
        if (stopped_ || !list || !frame.color || frame.motionVectors || !frame.frameId ||
            !MatchesExtent(frame.color, frame.width, frame.height) ||
            (frame.depth && !MatchesExtent(frame.depth, frame.width, frame.height))) return false;
        if (frame.width < 64 || frame.height < 64) return false; // SDK's level-6 luma limit.
        const auto identity = IdentityOf(frame);
        if (pending_) return false; // The host must Complete one bundle before reusing it.
        if (hasCompleted_ && !frame.reset && guidance::IsCoherent(completed_, identity))
        {
            Publish(frame);
            frame.reset = frame.reset || completedReset_;
            return true; // Magpie's per-frame cache: duplicates do not advance OF history.
        }

        const DXGI_FORMAT preparedFormat = frame.hdrScRgb ?
            DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
        if (!created_ || width_ != frame.width || height_ != frame.height || preparedFormat_ != preparedFormat)
        {
            // Prior standard dispatch can still read the old bundle after Complete.
            // Drain the host queue before retiring textures/context on a resize.
            if (!Drain()) return false;
            ReleaseResources();
            if (!CreateResources(frame.width, frame.height, preparedFormat))
            {
                ReleaseResources();
                return false;
            }
        }
        const bool reset = !historyValid_ || frame.reset ||
            (hasCompleted_ && frame.frameId <= completed_.frameId);
        const auto originalState = frame.colorState;
        Transition(list, frame.color, originalState, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        WriteSrv(frame.color, frame.colorFormat == DXGI_FORMAT_UNKNOWN ? frame.color->GetDesc().Format : frame.colorFormat, 0);
        ID3D12DescriptorHeap* heaps[]{views_.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root_.Get());
        list->SetPipelineState(prepare_.Get());
        list->SetComputeRootDescriptorTable(0, Gpu(0));
        list->SetComputeRootDescriptorTable(1, Gpu(1));
        const uint32_t prepareParams[]{width_, height_, width_, height_};
        list->SetComputeRoot32BitConstants(2, ARRAYSIZE(prepareParams), prepareParams, 0);
        Transition(list, input_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        list->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
        Transition(list, input_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Transition(list, frame.color, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, originalState);

        FfxOpticalflowDispatchDescription dispatch{};
        dispatch.commandList = ffxGetCommandListDX12(list);
        dispatch.color = ffxGetResourceDX12(input_.Get(), ffxGetResourceDescriptionDX12(input_.Get()),
                                          L"OptiHost AMD OF color", FFX_API_RESOURCE_STATE_COMPUTE_READ);
        dispatch.opticalFlowVector = ffxGetResourceDX12(sparse_.Get(),
            ffxGetResourceDescriptionDX12(sparse_.Get(), FFX_API_RESOURCE_USAGE_UAV),
            L"OptiHost AMD OF vector", FFX_API_RESOURCE_STATE_COMPUTE_READ);
        dispatch.opticalFlowSCD = ffxGetResourceDX12(scd_.Get(),
            ffxGetResourceDescriptionDX12(scd_.Get(), FFX_API_RESOURCE_USAGE_UAV),
            L"OptiHost AMD OF SCD", FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        dispatch.reset = reset;
        dispatch.backbufferTransferFunction = frame.hdrPq ? FFX_API_BACKBUFFER_TRANSFER_FUNCTION_PQ :
            frame.hdrScRgb ? FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SCRGB : FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
        dispatch.minMaxLuminance = {0.0f, frame.hdrPq || frame.hdrScRgb ? 1000.0f : 1.0f};
        const auto result = ffxOpticalflowContextDispatch(&opticalFlow_, &dispatch);
        if (result != FFX_OK)
        {
            historyValid_ = false;
            stopped_ = true; // Keep in-flight SDK resources alive; host uses its fixed guidance.
            Log("AMD OF dispatch failed (%d); host retains its original frame.", int(result));
            return false;
        }
        // The SDK restores all externally registered resources to the input states.
        // Rebind our heap/root after the SDK's private compute pipeline.
        list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root_.Get());
        Transition(list, dense_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Transition(list, confidence_.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        if (reset)
        {
            constexpr float zero[4]{};
            list->ClearUnorderedAccessViewFloat(Gpu(4), Cpu(4), dense_.Get(), zero, 0, nullptr);
            list->ClearUnorderedAccessViewFloat(Gpu(5), Cpu(5), confidence_.Get(), zero, 0, nullptr);
        }
        else
        {
            list->SetPipelineState(densify_.Get());
            list->SetComputeRootDescriptorTable(0, Gpu(3));
            list->SetComputeRootDescriptorTable(1, Gpu(4));
            struct Params { uint32_t width, height, ofWidth, ofHeight, sparseWidth, sparseHeight; float x, y; };
            const Params params{width_, height_, width_, height_, sparseWidth_, sparseHeight_, 1.0f, 1.0f};
            list->SetComputeRoot32BitConstants(2, sizeof(params) / sizeof(uint32_t), &params, 0);
            list->Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
        }
        Transition(list, dense_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Transition(list, confidence_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        if (!depthReady_)
        {
            const float depth[4]{zeroDepth_ ? 0.0f : 0.5f, 0, 0, 0};
            list->ClearUnorderedAccessViewFloat(Gpu(6), Cpu(6), depth_.Get(), depth, 0, nullptr);
            Transition(list, depth_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            depthReady_ = true;
        }
        Transition(list, scd_.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION source{}, target{};
        source.pResource = scd_.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        target.pResource = scdReadback_.Get();
        target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        target.PlacedFootprint = scdFootprint_;
        list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
        Transition(list, scd_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        pendingIdentity_ = identity;
        pendingReset_ = reset;
        pending_ = true;
        Publish(frame);
        frame.reset = frame.reset || reset;
        return true;
    }

    bool Complete(Frame& frame, ID3D12Fence* fence, uint64_t value) override
    {
        if (!pending_)
            return hasCompleted_ && guidance::IsCoherent(completed_, IdentityOf(frame));
        if (!Wait(fence, value))
        {
            historyValid_ = false;
            frame.reset = true;
            return false;
        }
        pending_ = false;
        if (!guidance::IsCoherent(pendingIdentity_, IdentityOf(frame)) ||
            frame.motionVectors != dense_.Get() ||
            !MatchesExtent(frame.motionVectors, frame.width, frame.height) ||
            !MatchesExtent(frame.depth, frame.width, frame.height))
        {
            historyValid_ = false;
            frame.reset = true;
            return false;
        }
        const D3D12_RANGE read{static_cast<SIZE_T>(scdFootprint_.Offset),
                             static_cast<SIZE_T>(scdFootprint_.Offset + 3 * sizeof(uint32_t))};
        void* mapped = nullptr;
        if (FAILED(scdReadback_->Map(0, &read, &mapped)))
        {
            historyValid_ = false;
            frame.reset = true;
            return false;
        }
        const auto* words = reinterpret_cast<const uint32_t*>(
            static_cast<const uint8_t*>(mapped) + scdFootprint_.Offset);
        const bool sceneChanged = guidance::SceneChanged(words[1]);
        const D3D12_RANGE noWrite{};
        scdReadback_->Unmap(0, &noWrite);
        frame.reset = frame.reset || pendingReset_ || sceneChanged;
        completed_ = pendingIdentity_;
        completedReset_ = pendingReset_ || sceneChanged;
        hasCompleted_ = true;
        pending_ = false;
        historyValid_ = true;
        if (sceneChanged) Log("AMD OF SCD frameId=%llu: Reset=true before standard OptiScaler dispatch.",
                              static_cast<unsigned long long>(frame.frameId));
        return true;
    }

    void Shutdown() override
    {
        if (context_.queue && drainFence_) Drain();
        ReleaseResources();
        prepare_.Reset(); densify_.Reset(); root_.Reset(); views_.Reset(); drainFence_.Reset();
        if (event_) CloseHandle(event_);
        event_ = nullptr;
        context_ = {};
    }

  private:
    template<typename... T> void Log(const char* message, T... values) const
    { if (context_.log) context_.log(message, values...); }

    bool Wait(ID3D12Fence* fence, uint64_t value)
    {
        if (!fence || !value) return false;
        const uint64_t completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX) return false; // Removed device is not completion.
        if (completed >= value) return true;
        if (FAILED(fence->SetEventOnCompletion(value, event_)) ||
            WaitForSingleObject(event_, 5000) != WAIT_OBJECT_0) return false;
        const uint64_t afterWait = fence->GetCompletedValue();
        return afterWait != UINT64_MAX && afterWait >= value;
    }

    bool Drain()
    {
        if (!drainFence_) return false;
        return SUCCEEDED(context_.queue->Signal(drainFence_.Get(), ++drainValue_)) &&
               Wait(drainFence_.Get(), drainValue_);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(uint32_t index) const
    {
        auto handle = views_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += SIZE_T(index) * viewSize_;
        return handle;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(uint32_t index) const
    {
        auto handle = views_->GetGPUDescriptorHandleForHeapStart();
        handle.ptr += UINT64(index) * viewSize_;
        return handle;
    }
    void WriteSrv(ID3D12Resource* resource, DXGI_FORMAT format, uint32_t index)
    {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = format;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        context_.device->CreateShaderResourceView(resource, &view, Cpu(index));
    }
    void WriteUav(ID3D12Resource* resource, uint32_t index)
    {
        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = resource->GetDesc().Format;
        view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        context_.device->CreateUnorderedAccessView(resource, nullptr, &view, Cpu(index));
    }
    bool Texture(ComPtr<ID3D12Resource>& resource, uint32_t width, uint32_t height,
                 DXGI_FORMAT format, D3D12_RESOURCE_STATES state)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = width; desc.Height = height; desc.DepthOrArraySize = 1; desc.MipLevels = 1;
        desc.Format = format; desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return SUCCEEDED(context_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
            &desc, state, nullptr, IID_PPV_ARGS(&resource)));
    }
    bool CreateShaders()
    {
        D3D12_DESCRIPTOR_RANGE ranges[2]{};
        ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
        ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 2, 0, 0, 0};
        D3D12_ROOT_PARAMETER params[3]{};
        params[0].ParameterType = params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable = {1, &ranges[0]};
        params[1].DescriptorTable = {1, &ranges[1]};
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[2].Constants = {0, 0, 8};
        const D3D12_ROOT_SIGNATURE_DESC rootDesc{3, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> signature, errors, prepare, densify;
        if (FAILED(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors)) ||
            FAILED(context_.device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&root_))) ||
            FAILED(D3DCompile(PREPARE_INPUT_HLSL, sizeof(PREPARE_INPUT_HLSL), "Magpie/AMD_OF_Prepare.hlsl",
                nullptr, nullptr, "Prepare", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &prepare, &errors)) ||
            FAILED(D3DCompile(DENSIFY_HLSL, sizeof(DENSIFY_HLSL), "Magpie/AMD_OF_Densify.hlsl",
                nullptr, nullptr, "Densify", "cs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &densify, &errors))) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
        pipeline.pRootSignature = root_.Get();
        pipeline.CS = {prepare->GetBufferPointer(), prepare->GetBufferSize()};
        if (FAILED(context_.device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&prepare_)))) return false;
        pipeline.CS = {densify->GetBufferPointer(), densify->GetBufferSize()};
        if (FAILED(context_.device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&densify_)))) return false;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};
        heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap.NumDescriptors = 7;
        heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        viewSize_ = context_.device->GetDescriptorHandleIncrementSize(heap.Type);
        return SUCCEEDED(context_.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views_)));
    }

    bool CreateResources(uint32_t width, uint32_t height, DXGI_FORMAT format)
    {
        width_ = width; height_ = height; preparedFormat_ = format;
        scratch_.resize(ffxGetScratchMemorySizeDX12(FFX_OPTICALFLOW_CONTEXT_COUNT));
        FfxOpticalflowContextDescription desc{};
        desc.resolution = {width, height};
        auto result = ffxGetInterfaceDX12(&desc.backendInterface, ffxGetDeviceDX12(context_.device),
            scratch_.data(), scratch_.size(), FFX_OPTICALFLOW_CONTEXT_COUNT);
        if (result != FFX_OK) return false;
        result = ffxOpticalflowContextCreate(&opticalFlow_, &desc);
        if (result != FFX_OK) return false;
        created_ = true;
        FfxOpticalflowSharedResourceDescriptions shared{};
        if (ffxOpticalflowGetSharedResourceDescriptions(&opticalFlow_, &shared) != FFX_OK) return false;
        const auto& flow = shared.opticalFlowVector.resourceDescription;
        const auto& scd = shared.opticalFlowSCD.resourceDescription;
        if (flow.format != FFX_API_SURFACE_FORMAT_R16G16_SINT ||
            scd.format != FFX_API_SURFACE_FORMAT_R32_UINT || scd.width != 3 || scd.height != 1) return false;
        sparseWidth_ = flow.width; sparseHeight_ = flow.height;
        constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        if (!Texture(input_, width, height, format, read) ||
            !Texture(sparse_, flow.width, flow.height, DXGI_FORMAT_R16G16_SINT, read) ||
            !Texture(scd_, scd.width, scd.height, DXGI_FORMAT_R32_UINT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS) ||
            !Texture(dense_, width, height, DXGI_FORMAT_R16G16_FLOAT, read) ||
            !Texture(confidence_, width, height, DXGI_FORMAT_R8_UNORM, read) ||
            !Texture(depth_, width, height, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS)) return false;
        WriteUav(input_.Get(), 1); WriteUav(confidence_.Get(), 2);
        WriteSrv(sparse_.Get(), DXGI_FORMAT_R16G16_SINT, 3);
        WriteUav(dense_.Get(), 4); WriteUav(confidence_.Get(), 5); WriteUav(depth_.Get(), 6);
        const auto scdDesc = scd_->GetDesc();
        UINT64 bytes = 0;
        context_.device->GetCopyableFootprints(&scdDesc, 0, 1, 0, &scdFootprint_, nullptr, nullptr, &bytes);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = bytes; buffer.Height = 1; buffer.DepthOrArraySize = 1; buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1; buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(context_.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&scdReadback_)))) return false;
        Log("AMD OF bundle created: %ux%u, sparse %ux%u, full source extent unchanged.",
            width, height, sparseWidth_, sparseHeight_);
        return true;
    }

    void Publish(Frame& frame) const
    {
        frame.motionVectors = dense_.Get();
        frame.motionState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        frame.motionScaleX = frame.motionScaleY = 1.0f;
        if (!frame.depth)
        {
            frame.depth = depth_.Get();
            frame.depthState = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            frame.depthInverted = false;
        }
    }
    void ReleaseResources()
    {
        if (created_) ffxOpticalflowContextDestroy(&opticalFlow_);
        opticalFlow_ = {}; created_ = false; scratch_.clear();
        input_.Reset(); sparse_.Reset(); scd_.Reset(); dense_.Reset(); confidence_.Reset();
        depth_.Reset(); scdReadback_.Reset();
        width_ = height_ = sparseWidth_ = sparseHeight_ = 0;
        historyValid_ = depthReady_ = hasCompleted_ = pending_ = false;
    }

    ModuleContext context_{};
    ComPtr<ID3D12RootSignature> root_;
    ComPtr<ID3D12PipelineState> prepare_, densify_;
    ComPtr<ID3D12DescriptorHeap> views_;
    ComPtr<ID3D12Resource> input_, sparse_, scd_, dense_, confidence_, depth_, scdReadback_;
    ComPtr<ID3D12Fence> drainFence_;
    HANDLE event_ = nullptr;
    uint64_t drainValue_ = 0;
    UINT viewSize_ = 0;
    uint32_t width_ = 0, height_ = 0, sparseWidth_ = 0, sparseHeight_ = 0;
    DXGI_FORMAT preparedFormat_ = DXGI_FORMAT_UNKNOWN;
    FfxOpticalflowContext opticalFlow_{};
    std::vector<uint8_t> scratch_;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT scdFootprint_{};
    guidance::Identity pendingIdentity_{}, completed_{};
    bool zeroDepth_ = false, created_ = false, depthReady_ = false, historyValid_ = false, stopped_ = false;
    bool pending_ = false, pendingReset_ = false, hasCompleted_ = false, completedReset_ = false;
};
}

std::unique_ptr<FrameModule> CreateGuidanceModule()
{
    return std::make_unique<AmdGuidance>();
}
}

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "host_modules.h"
#include "vsr_policy.h"
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>

// Intel VPE extension values are the integration contract from specification 2.3.
// This module owns only pre-OptiScaler VPE + same-frame guide alignment.
namespace optihost
{
namespace
{
using Microsoft::WRL::ComPtr;
constexpr GUID kIntelVpe = {0xedd1d4b9, 0x8659, 0x4cbc, {0xa4, 0xd6, 0x98, 0x31, 0xa2, 0x16, 0x3a, 0xc3}};
// Driver call data is local to this process, never IPC wire data.
struct IntelVpeExt { UINT function; void* param; };
constexpr char kAlignHlsl[] = R"(
Texture2D<float2> g_mv : register(t0);
Texture2D<float> g_depth : register(t1);
Texture2D<float> g_mask : register(t2);
RWTexture2D<float2> out_mv : register(u0);
RWTexture2D<float> out_depth : register(u1);
RWTexture2D<float> out_mask : register(u2);
cbuffer Params : register(b0) { uint iw, ih, ow, oh, has_mv, has_depth, has_mask, padding; };
[numthreads(8,8,1)]
void main(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= ow || id.y >= oh) return;
    uint2 source = min(uint2((float2(id.xy) + 0.5) * float2(iw,ih) / float2(ow,oh)), uint2(iw-1,ih-1));
    out_mv[id.xy] = has_mv ? g_mv.Load(int3(source,0)) * float2(ow,oh) / float2(iw,ih) : float2(0,0);
    out_depth[id.xy] = has_depth ? g_depth.Load(int3(source,0)) : 0.5;
    out_mask[id.xy] = has_mask ? g_mask.Load(int3(source,0)) : 0;
}
)";
void Barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
             D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    if (!resource || from == to) return;
    D3D12_RESOURCE_BARRIER barrier{}; barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    list->ResourceBarrier(1, &barrier);
}
struct SharedTexture
{
    ComPtr<ID3D11Texture2D> texture11;
    ComPtr<IDXGIKeyedMutex> mutex;
    ComPtr<ID3D12Resource> texture12;
    ComPtr<ID3D11VideoProcessorInputView> input;
    ComPtr<ID3D11VideoProcessorOutputView> output;
};
struct Slot
{
    SharedTexture inputColor, outputColor, inputPreUi, outputPreUi;
    ComPtr<ID3D12Resource> motion, depth, mask;
    ComPtr<ID3D12DescriptorHeap> descriptors;
    ComPtr<ID3D12CommandAllocator> copyAllocator, alignAllocator;
    ComPtr<ID3D12GraphicsCommandList> copyList, alignList;
    ComPtr<ID3D12Fence> hostCompletion;
    uint64_t hostValue = 0, workValue = 0, copyValue = 0;
};
class IntelVsr final : public VsrModule
{
    ModuleContext context{};
    ComPtr<ID3D11Device> device11;
    ComPtr<ID3D11Device5> device5;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<ID3D11DeviceContext4> immediate4;
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext> videoContext;
    ComPtr<ID3D11VideoContext1> videoContext1;
    ComPtr<ID3D11VideoProcessorEnumerator> enumerator;
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<ID3D12Fence> copyReady12, reverse12, workDone;
    ComPtr<ID3D11Fence> copyReady11, reverse11;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    Slot slots[2];
    uint32_t inputWidth = 0, inputHeight = 0;
    DXGI_FORMAT inputFormat = DXGI_FORMAT_UNKNOWN, outputFormat = DXGI_FORMAT_UNKNOWN;
    bool hdr = false;
    bool resourcesReady = false;
    uint64_t sequence = 0;
    int pendingSlot = -1;
    HANDLE waitEvent = nullptr;

    void Log(const char* message) { if (context.log) context.log("VSR: %s", message); }
    bool Wait(ID3D12Fence* fence, uint64_t value)
    {
        if (!fence || !value || fence->GetCompletedValue() >= value) return true;
        ResetEvent(waitEvent);
        return SUCCEEDED(fence->SetEventOnCompletion(value, waitEvent)) &&
               WaitForSingleObject(waitEvent, 3000) == WAIT_OBJECT_0;
    }
    bool DrainSlots()
    {
        for (auto& slot : slots)
            if (!Wait(slot.hostCompletion.Get(), slot.hostValue) || !Wait(workDone.Get(), slot.workValue) ||
                !Wait(copyReady12.Get(), slot.copyValue)) return false;
        return true;
    }
    bool MakeShared(SharedTexture& shared, uint32_t width, uint32_t height, DXGI_FORMAT format, bool input)
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width; desc.Height = height; desc.ArraySize = desc.MipLevels = 1;
        desc.Format = format; desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        ComPtr<IDXGIResource1> resource; HANDLE handle = nullptr;
        if (FAILED(device11->CreateTexture2D(&desc, nullptr, &shared.texture11)) ||
            FAILED(shared.texture11.As(&shared.mutex)) || FAILED(shared.texture11.As(&resource)) ||
            FAILED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &handle))) return false;
        const HRESULT opened = context.device->OpenSharedHandle(handle, IID_PPV_ARGS(&shared.texture12));
        CloseHandle(handle);
        if (FAILED(opened)) return false;
        if (input)
        {
            D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC view{};
            view.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
            return SUCCEEDED(video->CreateVideoProcessorInputView(shared.texture11.Get(), enumerator.Get(), &view, &shared.input));
        }
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC view{};
        view.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        return SUCCEEDED(video->CreateVideoProcessorOutputView(shared.texture11.Get(), enumerator.Get(), &view, &shared.output));
    }
    bool MakeGuide(DXGI_FORMAT format, ComPtr<ID3D12Resource>& output)
    {
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{}; desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = context.outputWidth; desc.Height = context.outputHeight;
        desc.DepthOrArraySize = desc.MipLevels = 1; desc.SampleDesc.Count = 1; desc.Format = format;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        return SUCCEEDED(context.device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&output)));
    }
    bool CreatePipeline()
    {
        using CompileFn = decltype(&D3DCompile);
        using SerializeFn = decltype(&D3D12SerializeRootSignature);
        const HMODULE compiler = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const HMODULE d3d12 = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto compile = compiler ? reinterpret_cast<CompileFn>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
        const auto serialize = d3d12 ? reinterpret_cast<SerializeFn>(GetProcAddress(d3d12, "D3D12SerializeRootSignature")) : nullptr;
        if (!compile || !serialize) return false;
        ComPtr<ID3DBlob> code, errors, signature;
        if (FAILED(compile(kAlignHlsl, std::strlen(kAlignHlsl), "VsrGuideAlign", nullptr, nullptr, "main", "cs_5_0",
            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors))) return false;
        D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, 0},
                                          {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 3, 0, 0, 0}};
        D3D12_ROOT_PARAMETER parameters[3]{};
        for (int i = 0; i < 2; ++i) { parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE; parameters[i].DescriptorTable = {1, &ranges[i]}; }
        parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS; parameters[2].Constants = {0, 0, 8};
        D3D12_ROOT_SIGNATURE_DESC desc{}; desc.NumParameters = 3; desc.pParameters = parameters;
        if (FAILED(serialize(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors)) ||
            FAILED(context.device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&root)))) return false;
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso{}; pso.pRootSignature = root.Get();
        pso.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        return SUCCEEDED(context.device->CreateComputePipelineState(&pso, IID_PPV_ARGS(&pipeline)));
    }
    bool EnsureResources(const Frame& frame)
    {
        if (inputWidth == frame.width && inputHeight == frame.height && inputFormat == frame.colorFormat && hdr == frame.hdrPq)
            return resourcesReady;
        if (!DrainSlots()) return false;
        resourcesReady = false;
        for (auto& slot : slots) slot = {};
        processor.Reset(); enumerator.Reset();
        inputWidth = frame.width; inputHeight = frame.height; inputFormat = frame.colorFormat; hdr = frame.hdrPq;
        outputFormat = hdr ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
        content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        content.InputFrameRate = content.OutputFrameRate = {60, 1};
        content.InputWidth = inputWidth; content.InputHeight = inputHeight;
        content.OutputWidth = context.outputWidth; content.OutputHeight = context.outputHeight;
        content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        UINT inputSupport = 0, outputSupport = 0;
        if (FAILED(video->CreateVideoProcessorEnumerator(&content, &enumerator)) ||
            FAILED(enumerator->CheckVideoProcessorFormat(inputFormat, &inputSupport)) ||
            FAILED(enumerator->CheckVideoProcessorFormat(outputFormat, &outputSupport)) ||
            !(inputSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_INPUT) || !(outputSupport & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT) ||
            FAILED(video->CreateVideoProcessor(enumerator.Get(), 0, &processor))) return false;
        UINT version = 3, mode = 1, scaling = 2;
        IntelVpeExt extension{0x01, &version};
        if (FAILED(videoContext->VideoProcessorSetOutputExtension(processor.Get(), &kIntelVpe, sizeof(extension), &extension))) return false;
        extension = {0x20, &mode};
        if (FAILED(videoContext->VideoProcessorSetOutputExtension(processor.Get(), &kIntelVpe, sizeof(extension), &extension))) return false;
        extension = {0x37, &scaling};
        if (FAILED(videoContext->VideoProcessorSetStreamExtension(processor.Get(), 0, &kIntelVpe, sizeof(extension), &extension))) return false;
        const RECT source{0, 0, static_cast<LONG>(inputWidth), static_cast<LONG>(inputHeight)};
        const RECT dest{0, 0, static_cast<LONG>(context.outputWidth), static_cast<LONG>(context.outputHeight)};
        videoContext->VideoProcessorSetStreamSourceRect(processor.Get(), 0, TRUE, &source);
        videoContext->VideoProcessorSetStreamDestRect(processor.Get(), 0, TRUE, &dest);
        videoContext->VideoProcessorSetOutputTargetRect(processor.Get(), TRUE, &dest);
        videoContext->VideoProcessorSetStreamFrameFormat(processor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        videoContext->VideoProcessorSetStreamAutoProcessingMode(processor.Get(), 0, FALSE);
        if (videoContext1)
        {
            const auto colorSpace = hdr ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
            videoContext1->VideoProcessorSetStreamColorSpace1(processor.Get(), 0, colorSpace);
            videoContext1->VideoProcessorSetOutputColorSpace1(processor.Get(), colorSpace);
        }
        for (auto& slot : slots)
        {
            if (!MakeShared(slot.inputColor, inputWidth, inputHeight, inputFormat, true) ||
                !MakeShared(slot.outputColor, context.outputWidth, context.outputHeight, outputFormat, false) ||
                !MakeShared(slot.inputPreUi, inputWidth, inputHeight, inputFormat, true) ||
                !MakeShared(slot.outputPreUi, context.outputWidth, context.outputHeight, outputFormat, false) ||
                !MakeGuide(DXGI_FORMAT_R16G16_FLOAT, slot.motion) || !MakeGuide(DXGI_FORMAT_R32_FLOAT, slot.depth) ||
                !MakeGuide(DXGI_FORMAT_R8_UNORM, slot.mask)) return false;
            D3D12_DESCRIPTOR_HEAP_DESC heap{};
            heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV; heap.NumDescriptors = 6; heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            if (FAILED(context.device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&slot.descriptors))) ||
                FAILED(context.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.copyAllocator))) ||
                FAILED(context.device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.alignAllocator))) ||
                FAILED(context.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.copyAllocator.Get(), nullptr, IID_PPV_ARGS(&slot.copyList))) ||
                FAILED(slot.copyList->Close()) ||
                FAILED(context.device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.alignAllocator.Get(), nullptr, IID_PPV_ARGS(&slot.alignList))) ||
                FAILED(slot.alignList->Close())) return false;
        }
        resourcesReady = true;
        return true;
    }
    bool Blt(Slot& slot, uint64_t frameId, bool preUi)
    {
        auto& input = preUi ? slot.inputPreUi : slot.inputColor;
        auto& output = preUi ? slot.outputPreUi : slot.outputColor;
        if (input.mutex->AcquireSync(0, 100) != S_OK)
        {
            Log("video input mutex acquisition failed; preserving original frame");
            return false;
        }
        if (output.mutex->AcquireSync(0, 100) != S_OK)
        {
            input.mutex->ReleaseSync(0);
            Log("video output mutex acquisition failed; preserving original frame");
            return false;
        }
        D3D11_VIDEO_PROCESSOR_STREAM stream{}; stream.Enable = TRUE;
        stream.InputFrameOrField = static_cast<UINT>(frameId);
        stream.pInputSurface = input.input.Get();
        const HRESULT blt = videoContext->VideoProcessorBlt(processor.Get(), output.output.Get(),
                                                            static_cast<UINT>(frameId), 1, &stream);
        const HRESULT releasedOutput = output.mutex->ReleaseSync(0);
        const HRESULT releasedInput = input.mutex->ReleaseSync(0);
        return SUCCEEDED(blt) && SUCCEEDED(releasedOutput) && SUCCEEDED(releasedInput);
    }
    bool AlignGuides(Slot& slot, const Frame& frame)
    {
        if (FAILED(slot.alignAllocator->Reset()) || FAILED(slot.alignList->Reset(slot.alignAllocator.Get(), pipeline.Get()))) return false;
        auto* list = slot.alignList.Get();
        const UINT increment = context.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        auto handle = slot.descriptors->GetCPUDescriptorHandleForHeapStart();
        ID3D12Resource* inputs[3] = {frame.motionVectors, frame.depth, frame.uiMask};
        ID3D12Resource* outputs[3] = {slot.motion.Get(), slot.depth.Get(), slot.mask.Get()};
        const DXGI_FORMAT formats[3] = {DXGI_FORMAT_R16G16_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R8_UNORM};
        const D3D12_RESOURCE_STATES states[3] = {frame.motionState, frame.depthState, D3D12_RESOURCE_STATE_COMMON};
        for (int i = 0; i < 3; ++i)
        {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{}; srv.Format = formats[i]; srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING; srv.Texture2D.MipLevels = 1;
            context.device->CreateShaderResourceView(inputs[i], &srv, handle); handle.ptr += increment;
            Barrier(list, inputs[i], states[i], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            Barrier(list, outputs[i], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        for (int i = 0; i < 3; ++i)
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{}; uav.Format = formats[i]; uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            context.device->CreateUnorderedAccessView(outputs[i], nullptr, &uav, handle); handle.ptr += increment;
        }
        ID3D12DescriptorHeap* heaps[]{slot.descriptors.Get()}; list->SetDescriptorHeaps(1, heaps);
        list->SetComputeRootSignature(root.Get());
        auto gpu = slot.descriptors->GetGPUDescriptorHandleForHeapStart(); list->SetComputeRootDescriptorTable(0, gpu);
        gpu.ptr += 3ull * increment; list->SetComputeRootDescriptorTable(1, gpu);
        const uint32_t constants[8] = {frame.width, frame.height, context.outputWidth, context.outputHeight,
            frame.motionVectors ? 1u : 0u, frame.depth ? 1u : 0u, frame.uiMask ? 1u : 0u, 0};
        list->SetComputeRoot32BitConstants(2, 8, constants, 0);
        list->Dispatch((context.outputWidth + 7) / 8, (context.outputHeight + 7) / 8, 1);
        for (int i = 0; i < 3; ++i)
        {
            Barrier(list, inputs[i], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, states[i]);
            Barrier(list, outputs[i], D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        }
        return SUCCEEDED(list->Close());
    }
  public:
    ~IntelVsr() override { Shutdown(); }
    bool Initialize(const ModuleContext& ctx) override
    {
        context = ctx;
        if (!context.adapter || !context.device || !context.queue) return false;
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(context.adapter->GetDesc1(&desc)) || desc.VendorId != 0x8086 ||
            desc.AdapterLuid.LowPart != ctx.adapterLuid.LowPart || desc.AdapterLuid.HighPart != ctx.adapterLuid.HighPart) return false;
        const HMODULE d3d11 = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const auto create = d3d11 ? reinterpret_cast<decltype(&D3D11CreateDevice)>(GetProcAddress(d3d11, "D3D11CreateDevice")) : nullptr;
        if (!create || FAILED(create(context.adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &device11, nullptr, &immediate)) || FAILED(device11.As(&device5)) ||
            FAILED(immediate.As(&immediate4)) || FAILED(device11.As(&video)) || FAILED(immediate.As(&videoContext))) return false;
        immediate.As(&videoContext1);
        if (FAILED(context.device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&copyReady12))) ||
            FAILED(context.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&workDone))) ||
            FAILED(device5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&reverse11)))) return false;
        HANDLE ready = nullptr, reverse = nullptr;
        if (FAILED(context.device->CreateSharedHandle(copyReady12.Get(), nullptr, GENERIC_ALL, nullptr, &ready))) return false;
        const HRESULT opened = device5->OpenSharedFence(ready, IID_PPV_ARGS(&copyReady11)); CloseHandle(ready);
        if (FAILED(opened) || FAILED(reverse11->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &reverse))) return false;
        const HRESULT reverseOpened = context.device->OpenSharedHandle(reverse, IID_PPV_ARGS(&reverse12)); CloseHandle(reverse);
        waitEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return SUCCEEDED(reverseOpened) && waitEvent && CreatePipeline();
    }
    bool Process(Frame& frame, ID3D12Fence* readyFence, uint64_t readyValue) override
    {
        pendingSlot = -1;
        if (!device11 || !frame.color || !VsrIsUpscale(frame.width, frame.height, context.outputWidth, context.outputHeight)) return false;
        if (frame.hdrScRgb) { Log("scRGB input bypassed; VPE requires a tonemapped SDR/PQ surface"); return false; }
        if (!EnsureResources(frame)) { Log("Intel VPE format/extension unavailable; preserving original frame"); return false; }
        const int index = static_cast<int>(frame.frameId % 2);
        auto& slot = slots[index];
        if (!Wait(slot.hostCompletion.Get(), slot.hostValue) || !Wait(workDone.Get(), slot.workValue) ||
            !Wait(copyReady12.Get(), slot.copyValue)) return false;
        if (FAILED(slot.copyAllocator->Reset()) || FAILED(slot.copyList->Reset(slot.copyAllocator.Get(), nullptr))) return false;
        auto* copy = slot.copyList.Get();
        const auto copyInput = [&](ID3D12Resource* source, D3D12_RESOURCE_STATES sourceState, SharedTexture& target)
        {
            Barrier(copy, source, sourceState, D3D12_RESOURCE_STATE_COPY_SOURCE);
            Barrier(copy, target.texture12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            copy->CopyResource(target.texture12.Get(), source);
            Barrier(copy, target.texture12.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
            Barrier(copy, source, D3D12_RESOURCE_STATE_COPY_SOURCE, sourceState);
        };
        copyInput(frame.color, frame.colorState, slot.inputColor);
        if (frame.preUi) copyInput(frame.preUi, D3D12_RESOURCE_STATE_COMMON, slot.inputPreUi);
        if (FAILED(copy->Close())) return false;
        if (readyFence && readyValue && FAILED(context.queue->Wait(readyFence, readyValue))) return false;
        ID3D12CommandList* copyCommands[]{copy}; context.queue->ExecuteCommandLists(1, copyCommands);
        const uint64_t value = ++sequence; slot.copyValue = value;
        if (FAILED(context.queue->Signal(copyReady12.Get(), value)) || FAILED(immediate4->Wait(copyReady11.Get(), value))) return false;
        const bool colorDone = Blt(slot, frame.frameId, false);
        const bool preUiDone = !frame.preUi || Blt(slot, frame.frameId, true);
        // Always close the reverse-fence boundary after an attempted VPE call.
        if (FAILED(immediate4->Signal(reverse11.Get(), value))) return false;
        immediate->Flush();
        if (FAILED(context.queue->Wait(reverse12.Get(), value))) return false;
        if (!colorDone || !preUiDone) { context.queue->Signal(workDone.Get(), value); slot.workValue = value; return false; }
        if (!AlignGuides(slot, frame)) { context.queue->Signal(workDone.Get(), value); slot.workValue = value; return false; }
        ID3D12CommandList* alignCommands[]{slot.alignList.Get()}; context.queue->ExecuteCommandLists(1, alignCommands);
        if (FAILED(context.queue->Signal(workDone.Get(), value))) return false;
        slot.workValue = value;
        frame.color = slot.outputColor.texture12.Get(); frame.colorFormat = outputFormat;
        frame.motionVectors = slot.motion.Get(); frame.depth = slot.depth.Get();
        frame.preUi = frame.preUi ? slot.outputPreUi.texture12.Get() : nullptr;
        frame.uiMask = frame.uiMask ? slot.mask.Get() : nullptr;
        frame.width = context.outputWidth; frame.height = context.outputHeight;
        frame.colorState = frame.motionState = frame.depthState = D3D12_RESOURCE_STATE_COMMON;
        pendingSlot = index;
        return true;
    }
    void Submitted(ID3D12Fence* fence, uint64_t value) override
    {
        if (pendingSlot >= 0) { slots[pendingSlot].hostCompletion = fence; slots[pendingSlot].hostValue = value; }
        pendingSlot = -1;
    }
    void Shutdown() override
    {
        if (!device11) return;
        if (waitEvent && !DrainSlots()) Log("completion drain timed out during shutdown");
        for (auto& slot : slots) slot = {};
        processor.Reset(); enumerator.Reset(); pipeline.Reset(); root.Reset();
        copyReady11.Reset(); reverse11.Reset(); copyReady12.Reset(); reverse12.Reset(); workDone.Reset();
        videoContext1.Reset(); videoContext.Reset(); video.Reset(); immediate4.Reset(); immediate.Reset(); device5.Reset(); device11.Reset();
        if (waitEvent) CloseHandle(waitEvent); waitEvent = nullptr;
        inputWidth = inputHeight = 0;
        resourcesReady = false;
    }
};
}
std::unique_ptr<VsrModule> CreateVsrModule() { return std::make_unique<IntelVsr>(); }
}

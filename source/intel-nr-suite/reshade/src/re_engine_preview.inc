// The REFramework pd-upscaler ABI copies our output back into the game backbuffer.
// Fill that output with a spatial blit, independently of the shared Presenter feed.
constexpr char kRePreviewHlsl[] = R"(
Texture2D<float4> scene : register(t0);
SamplerState linearClamp : register(s0);
cbuffer Crop : register(b0) { float2 scale; float2 halfTexel; }
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Vertex vs(uint id : SV_VertexID)
{
    Vertex v;
    v.uv = float2((id << 1) & 2, id & 2);
    v.position = float4(v.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return v;
}
float4 ps(Vertex v) : SV_Target
{
    return scene.SampleLevel(linearClamp, clamp(v.uv * scale, halfTexel, scale - halfTexel), 0);
}
)";

ComPtr<ID3D11Device> reDevice11;

struct RePreviewSlot
{
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> commands;
    ComPtr<ID3D12DescriptorHeap> srv;
    ComPtr<ID3D12Resource> source;
    uint64_t pending = 0;
};

struct ReFeature
{
    int width = 0, height = 0, displayWidth = 0, displayHeight = 0;
    ComPtr<ID3D12Resource> output;
    ComPtr<ID3D11Texture2D> output11;
    ComPtr<ID3D12DescriptorHeap> rtv;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12Fence> fence;
    RePreviewSlot slots[3];
    uint64_t serial = 0;

    void Reset()
    {
        WaitFenceCpu(fence.Get(), serial, 2000);
        *this = {};
    }
};
ReFeature reFeatures[2];

ReFeature* GetReFeature(int id)
{
    return id >= 1 && id <= static_cast<int>(std::size(reFeatures)) ? &reFeatures[id - 1] : nullptr;
}

float Halton(int index, int base)
{
    float factor = 1.0f, value = 0;
    for (; index > 0; index /= base)
    {
        factor /= float(base);
        value += factor * float(index % base);
    }
    return value;
}

bool InitRePreview(ReFeature& feature, const PdInit& params)
{
    feature.Reset();
    if (params.displayWidth <= 0 || params.displayHeight <= 0)
        return false;
    feature.displayWidth = feature.width = params.displayWidth;
    feature.displayHeight = feature.height = params.displayHeight;
    const auto format = static_cast<DXGI_FORMAT>(params.format);
    if (!reQueue)
    {
        D3D11_TEXTURE2D_DESC desc {};
        desc.Width = params.displayWidth;
        desc.Height = params.displayHeight;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = format;
        return reDevice11 && SUCCEEDED(reDevice11->CreateTexture2D(&desc, nullptr, &feature.output11));
    }

    constexpr float renderScale[] = { 0.50f, 0.58f, 2.0f / 3.0f, 1.0f / 3.0f };
    const float scale = renderScale[std::clamp(params.quality, 0, 3)];
    feature.width = std::max(1, int(std::lround(params.displayWidth * scale)));
    feature.height = std::max(1, int(std::lround(params.displayHeight * scale)));
    ComPtr<ID3D12Device> device;
    if (FAILED(reQueue->GetDevice(IID_PPV_ARGS(&device))))
        return false;

    D3D12_HEAP_PROPERTIES heap {};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC desc {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = params.displayWidth;
    desc.Height = params.displayHeight;
    desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = format;
    // REFramework transitions its output from UAV to COPY_SOURCE before copying it.
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
               D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&feature.output))) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&feature.fence))))
        return false;

    D3D12_DESCRIPTOR_HEAP_DESC rhd {};
    rhd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rhd.NumDescriptors = 1;
    if (FAILED(device->CreateDescriptorHeap(&rhd, IID_PPV_ARGS(&feature.rtv))))
        return false;
    const auto typedFormat = NormalizeBackbufferFormat(format);
    D3D12_RENDER_TARGET_VIEW_DESC view {};
    view.Format = typedFormat;
    view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device->CreateRenderTargetView(feature.output.Get(), &view, feature.rtv->GetCPUDescriptorHandleForHeapStart());

    D3D12_DESCRIPTOR_RANGE range {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER roots[2] {};
    roots[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    roots[0].DescriptorTable = {1, &range};
    roots[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    roots[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    roots[1].Constants = {0, 0, 4};
    roots[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxAnisotropy = 1;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    const D3D12_ROOT_SIGNATURE_DESC rsd {2, roots, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    auto compile = GetSystemD3DCompile();
    auto serialize = GetD3D12SerializeRootSig();
    ComPtr<ID3DBlob> vs, ps, rs;
    if (!compile || !serialize ||
        FAILED(compile(kRePreviewHlsl, sizeof(kRePreviewHlsl) - 1, nullptr, nullptr, nullptr,
                       "vs", "vs_5_0", 0, 0, &vs, nullptr)) ||
        FAILED(compile(kRePreviewHlsl, sizeof(kRePreviewHlsl) - 1, nullptr, nullptr, nullptr,
                       "ps", "ps_5_0", 0, 0, &ps, nullptr)) ||
        FAILED(serialize(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rs, nullptr)) ||
        FAILED(device->CreateRootSignature(0, rs->GetBufferPointer(), rs->GetBufferSize(), IID_PPV_ARGS(&feature.root))))
        return false;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline {};
    pipeline.pRootSignature = feature.root.Get();
    pipeline.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    pipeline.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    auto& blend = pipeline.BlendState.RenderTarget[0];
    blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
    blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
    blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pipeline.SampleMask = UINT_MAX;
    pipeline.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pipeline.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pipeline.RasterizerState.DepthClipEnable = TRUE;
    pipeline.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pipeline.NumRenderTargets = 1;
    pipeline.RTVFormats[0] = typedFormat;
    pipeline.SampleDesc.Count = 1;
    if (FAILED(device->CreateGraphicsPipelineState(&pipeline, IID_PPV_ARGS(&feature.pipeline))))
        return false;

    D3D12_DESCRIPTOR_HEAP_DESC shd {};
    shd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    shd.NumDescriptors = 1;
    shd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    for (auto& slot : feature.slots)
    {
        if (FAILED(device->CreateDescriptorHeap(&shd, IID_PPV_ARGS(&slot.srv))) ||
            FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot.allocator))) ||
            FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot.allocator.Get(), nullptr,
                                             IID_PPV_ARGS(&slot.commands))) ||
            FAILED(slot.commands->Close()))
            return false;
    }
    return true;
}

void PresentRePreview(ReFeature& feature, const PdFrame& frame)
{
    if (!reQueue)
    {
        if (feature.output11)
        {
            ComPtr<ID3D11DeviceContext> context;
            reDevice11->GetImmediateContext(&context);
            context->CopyResource(feature.output11.Get(), static_cast<ID3D11Resource*>(frame.color));
        }
        return;
    }
    if (feature.serial > 0 && !reUseReshade && g_st.ipc && g_st.ipc->overlayVisible != 0 &&
        RePresenterIsRunning() && RePresenterHeartbeatIsFresh())
    {
        // REFramework can still copy the previous output in its usual UAV state.
        ++reSkipPreviewCount;
        return;
    }
    if (!feature.pipeline || !(frame.width >= 1 && frame.height >= 1))
        return;
    auto* source = static_cast<ID3D12Resource*>(frame.color);
    const auto desc = source->GetDesc();
    if (desc.SampleDesc.Count != 1 || desc.Width < frame.width || desc.Height < frame.height)
        return;
    auto& slot = feature.slots[feature.serial % std::size(feature.slots)];
    if (!WaitFenceCpu(feature.fence.Get(), slot.pending, 0))
        return;
    if (FAILED(slot.allocator->Reset()) || FAILED(slot.commands->Reset(slot.allocator.Get(), feature.pipeline.Get())))
        return;
    auto* commands = slot.commands.Get();
    ComPtr<ID3D12Device> device;
    // Use the queue's device, which also created the descriptor heap. A scene
    // resource may return the ReShade proxy device instead of that device.
    if (FAILED(reQueue->GetDevice(IID_PPV_ARGS(&device))))
        return;
    D3D12_SHADER_RESOURCE_VIEW_DESC srv {};
    srv.Format = NormalizeBackbufferFormat(desc.Format);
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;
    device->CreateShaderResourceView(source, &srv, slot.srv->GetCPUDescriptorHandleForHeapStart());
    const auto rtv = feature.rtv->GetCPUDescriptorHandleForHeapStart();
    Barrier(commands, feature.output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_RENDER_TARGET);
    commands->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    const D3D12_VIEWPORT viewport {0, 0, float(feature.displayWidth), float(feature.displayHeight), 0, 1};
    const D3D12_RECT scissor {0, 0, feature.displayWidth, feature.displayHeight};
    commands->RSSetViewports(1, &viewport);
    commands->RSSetScissorRects(1, &scissor);
    ID3D12DescriptorHeap* heaps[] = {slot.srv.Get()};
    commands->SetDescriptorHeaps(1, heaps);
    commands->SetGraphicsRootSignature(feature.root.Get());
    commands->SetGraphicsRootDescriptorTable(0, slot.srv->GetGPUDescriptorHandleForHeapStart());
    const float crop[] = {frame.width / float(desc.Width), frame.height / float(desc.Height),
                          0.5f / float(desc.Width), 0.5f / float(desc.Height)};
    commands->SetGraphicsRoot32BitConstants(1, 4, crop, 0);
    commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    commands->DrawInstanced(3, 1, 0, 0);
    Barrier(commands, feature.output.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (FAILED(commands->Close()))
        return;
    slot.source = source;
    ID3D12CommandList* lists[] = {commands};
    reQueue->ExecuteCommandLists(1, lists);
    slot.pending = ++feature.serial;
    reQueue->Signal(feature.fence.Get(), slot.pending);
}

#include "duplicate_filter.h"
#include "duplicate_frame_cs.h"

namespace optihost {
void DuplicateFilter::Reset() {
    current_.Reset(); previous_.Reset(); currentSrv_.Reset(); previousSrv_.Reset();
    result_.Reset(); readback_.Reset(); constants_.Reset(); resultUav_.Reset();
    shader_.Reset(); sampler_.Reset(); device_ = nullptr; description_ = {};
    checking_ = true; framesLeft_ = 16; nextSkip_ = 1; unavailable_ = false; readbackFailureLogged_ = false;
}
bool DuplicateFilter::Initialize(ID3D11Device* device, const D3D11_TEXTURE2D_DESC& source, bool alpha) {
    Reset(); device_ = device; description_ = source; compareAlpha_ = alpha;
    D3D11_TEXTURE2D_DESC desc = source;
    desc.MipLevels = desc.ArraySize = 1; desc.SampleDesc = {1, 0};
    desc.Usage = D3D11_USAGE_DEFAULT; desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = desc.MiscFlags = 0;
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = desc.Format;
    if (srv.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS) srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (srv.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS) srv.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; srv.Texture2D.MipLevels = 1;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &current_)) ||
        FAILED(device->CreateTexture2D(&desc, nullptr, &previous_)) ||
        FAILED(device->CreateShaderResourceView(current_.Get(), &srv, &currentSrv_)) ||
        FAILED(device->CreateShaderResourceView(previous_.Get(), &srv, &previousSrv_))) return false;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 4; bd.Usage = D3D11_USAGE_DEFAULT; bd.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    bd.StructureByteStride = 4;
    D3D11_UNORDERED_ACCESS_VIEW_DESC ud{};
    ud.Format = DXGI_FORMAT_R32_UINT; ud.ViewDimension = D3D11_UAV_DIMENSION_BUFFER; ud.Buffer.NumElements = 1;
    if (FAILED(device->CreateBuffer(&bd, nullptr, &result_)) ||
        FAILED(device->CreateUnorderedAccessView(result_.Get(), &ud, &resultUav_))) return false;
    bd.Usage = D3D11_USAGE_STAGING; bd.BindFlags = 0; bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateBuffer(&bd, nullptr, &readback_)) ||
        FAILED(device->CreateComputeShader(g_duplicate_frame_cs, sizeof(g_duplicate_frame_cs), nullptr, &shader_))) return false;
    const uint32_t values[4]{alpha ? 1u : 0u, 0, 0, 0};
    bd = {}; bd.ByteWidth = sizeof(values); bd.Usage = D3D11_USAGE_IMMUTABLE; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA data{}; data.pSysMem = values;
    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    return SUCCEEDED(device->CreateBuffer(&bd, &data, &constants_)) &&
        SUCCEEDED(device->CreateSamplerState(&sd, &sampler_));
}
bool DuplicateFilter::IsDuplicate(ID3D11DeviceContext* context, ID3D11Texture2D* input) {
    context->CopyResource(current_.Get(), input);
    ID3D11ShaderResourceView* srvs[]{currentSrv_.Get(), previousSrv_.Get()};
    ID3D11SamplerState* sampler = sampler_.Get();
    ID3D11UnorderedAccessView* uav = resultUav_.Get();
    ID3D11Buffer* constants = constants_.Get();
    static constexpr UINT zero[4]{};
    context->ClearUnorderedAccessViewUint(uav, zero);
    context->CSSetShaderResources(0, 2, srvs); context->CSSetSamplers(0, 1, &sampler);
    context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    context->CSSetConstantBuffers(0, 1, &constants); context->CSSetShader(shader_.Get(), nullptr, 0);
    context->Dispatch((description_.Width + 15) / 16, (description_.Height + 15) / 16, 1);
    ID3D11ShaderResourceView* nullSrvs[2]{}; ID3D11UnorderedAccessView* nullUav = nullptr;
    ID3D11Buffer* nullConstants = nullptr;
    context->CSSetShaderResources(0, 2, nullSrvs); context->CSSetUnorderedAccessViews(0, 1, &nullUav, nullptr);
    context->CSSetConstantBuffers(0, 1, &nullConstants); context->CSSetShader(nullptr, nullptr, 0);
    context->CopyResource(readback_.Get(), result_.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context->Map(readback_.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        if (log_ && !readbackFailureLogged_) log_("Capture duplicate readback failed; accepting input.");
        readbackFailureLogged_ = true;
        return false;
    }
    const bool duplicate = *static_cast<const uint32_t*>(mapped.pData) == 0;
    context->Unmap(readback_.Get(), 0);
    return duplicate;
}
bool DuplicateFilter::Accept(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* input, bool alpha) {
    if (mode_ == DuplicateMode::Never || !input || !device || !context) return true;
    D3D11_TEXTURE2D_DESC desc{}; input->GetDesc(&desc);
    if (device_ != device || desc.Width != description_.Width || desc.Height != description_.Height ||
        desc.Format != description_.Format || alpha != compareAlpha_) {
        if (!Initialize(device, desc, alpha)) {
            unavailable_ = true;
            if (log_) log_("Capture duplicate detection unavailable; accepting input.");
            return true;
        }
        context->CopyResource(previous_.Get(), input);
        return true;
    }
    if (unavailable_) return true;
    if (mode_ == DuplicateMode::Always) {
        if (IsDuplicate(context, input)) return false;
        context->CopyResource(previous_.Get(), input); return true;
    }
    // Magpie's Dynamic schedule: 16 initial checks, progressively longer
    // skip runs; any duplicate resets the schedule to consecutive checking.
    if (checking_) {
        if (--framesLeft_ == 0) { checking_ = false; framesLeft_ = nextSkip_; if (nextSkip_ < 16) ++nextSkip_; }
        if (IsDuplicate(context, input)) {
            checking_ = true; framesLeft_ = 16; nextSkip_ = 1; return false;
        }
        if (checking_) context->CopyResource(previous_.Get(), input);
    } else if (--framesLeft_ == 0) {
        checking_ = true; framesLeft_ = unsigned((-4 * int(nextSkip_) + 78) / 7);
        context->CopyResource(previous_.Get(), input);
    }
    return true;
}
}

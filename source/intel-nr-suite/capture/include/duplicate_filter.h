#pragma once
#include "capture_settings.h"
#include <d3d11.h>
#include <wrl/client.h>

namespace optihost {
// Magpie FrameSourceBase's RGB comparison and Dynamic schedule, adapted to
// caller-owned D3D11 capture devices. Only a four-byte difference flag is read
// back; captured frame pixels never leave the GPU.
class DuplicateFilter {
public:
    void Configure(DuplicateMode mode, CaptureLog log) { mode_ = mode; log_ = log; }
    bool Accept(ID3D11Device*, ID3D11DeviceContext*, ID3D11Texture2D*, bool compareAlpha = false);
    void Reset();
private:
    bool Initialize(ID3D11Device*, const D3D11_TEXTURE2D_DESC&, bool);
    bool IsDuplicate(ID3D11DeviceContext*, ID3D11Texture2D*);
    DuplicateMode mode_ = DuplicateMode::Never;
    CaptureLog log_ = nullptr;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> current_, previous_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> currentSrv_, previousSrv_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> result_, readback_, constants_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> resultUav_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler_;
    D3D11_TEXTURE2D_DESC description_{};
    ID3D11Device* device_ = nullptr;
    bool compareAlpha_ = false, checking_ = true, unavailable_ = false;
    bool readbackFailureLogged_ = false;
    unsigned framesLeft_ = 16, nextSkip_ = 1;
};
}

#pragma once

#include "host_frame.h"
#include <wrl/client.h>
#include <string>
#include "ffx_api/ffx_api_loader.h"
#include "nvsdk_ngx.h"

namespace optihost
{
// A normal FidelityFX application input. OptiScaler owns every enhancement and
// its original Insert menu; this class has no NR/upscaler/FG implementation.
class StandardDispatch
{
  public:
    bool Initialize(ID3D12Device*, HMODULE proxy, const std::wstring& exeDir, uint32_t bufferCount,
                    DXGI_FORMAT terminalFormat, void (*log)(const char*, ...));
    bool Configure(const Frame&, uint32_t outputWidth, uint32_t outputHeight);
    bool Record(ID3D12GraphicsCommandList*, Frame&, ID3D12Resource* backBuffer, uint32_t slot);
    void Shutdown();

  private:
    using ComResource = Microsoft::WRL::ComPtr<ID3D12Resource>;
    bool MakeTexture(ComResource&, uint32_t, uint32_t, DXGI_FORMAT, D3D12_RESOURCE_FLAGS,
                     D3D12_RESOURCE_STATES);
    void ReleaseContext();
    bool RecordNgx(ID3D12GraphicsCommandList*, const Frame&);
    void Draw(ID3D12GraphicsCommandList*, ID3D12Resource*, D3D12_RESOURCE_STATES,
              ID3D12Resource*, D3D12_RESOURCE_STATES, uint32_t, uint32_t,
              uint32_t descriptorSlot, uint32_t conversion, ID3D12PipelineState*);
    ID3D12Device* device_ = nullptr;
    void (*log_)(const char*, ...) = nullptr;
    HMODULE runtime_ = nullptr;
    ffxFunctions api_{};
    ffxContext context_ = nullptr;
    decltype(&NVSDK_NGX_D3D12_Init) ngxInit_ = nullptr;
    decltype(&NVSDK_NGX_D3D12_Shutdown1) ngxShutdown_ = nullptr;
    decltype(&NVSDK_NGX_D3D12_AllocateParameters) ngxAllocate_ = nullptr;
    decltype(&NVSDK_NGX_D3D12_DestroyParameters) ngxDestroy_ = nullptr;
    decltype(&NVSDK_NGX_D3D12_CreateFeature) ngxCreate_ = nullptr;
    decltype(&NVSDK_NGX_D3D12_ReleaseFeature) ngxRelease_ = nullptr;
    decltype(&NVSDK_NGX_D3D12_EvaluateFeature) ngxEvaluate_ = nullptr;
    NVSDK_NGX_Parameter* ngxParameters_ = nullptr;
    NVSDK_NGX_Handle* ngxFeature_ = nullptr;
    bool ngxInitialized_ = false;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> root_;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> present_, linearConvert_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> srv_, rtv_;
    ComResource flatDepth_, zeroMotion_, output_, linearInput_;
    uint32_t srvInc_ = 0, rtvInc_ = 0, buffers_ = 0;
    uint32_t width_ = 0, height_ = 0, outWidth_ = 0, outHeight_ = 0;
    uint32_t colorFlags_ = 0;
    DXGI_FORMAT terminalFormat_ = DXGI_FORMAT_UNKNOWN;
    bool first_ = true;
    bool constantsReady_ = false;
    bool dispatchFailed_ = false;
};
}

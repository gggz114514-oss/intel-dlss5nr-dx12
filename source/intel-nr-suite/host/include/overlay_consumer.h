#pragma once

#include "host_modules.h"
#include "ipc_protocol.h"
#include <wrl/client.h>
#include <functional>

namespace optihost
{
class OverlayConsumer
{
  public:
    bool Open(uint32_t pid);
    bool Acquire(ID3D12Device*, CapturedFrame&, const std::function<void()>& drain);
    void Touch(bool visible);
    void Submitted();
    void Close();
    HANDLE Event() const { return event_; }
    ovl::IntelNrOverlayIpc* Header() const { return ipc_; }
    uint32_t Generation() const { return generation_; }

  private:
    bool OpenResources(ID3D12Device*, uint32_t generation);
    bool OpenNamed(ID3D12Device*, const std::wstring&, REFIID, void**);
    HANDLE mapping_ = nullptr, event_ = nullptr;
    ovl::IntelNrOverlayIpc* ipc_ = nullptr;
    uint32_t pid_ = 0, generation_ = 0;
    uint64_t lastFrame_ = 0;
    Microsoft::WRL::ComPtr<ID3D12Resource> color_[ovl::kOverlaySlots];
    Microsoft::WRL::ComPtr<ID3D12Resource> motion_[ovl::kOverlaySlots];
    Microsoft::WRL::ComPtr<ID3D12Resource> depth_[ovl::kOverlaySlots];
    Microsoft::WRL::ComPtr<ID3D12Resource> preUi_[ovl::kOverlaySlots], mask_[ovl::kOverlaySlots];
    Microsoft::WRL::ComPtr<ID3D12Fence> ready_, consumed_;
};
}

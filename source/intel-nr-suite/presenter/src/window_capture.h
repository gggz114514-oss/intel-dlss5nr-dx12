#pragma once

#include "capture_runtime.h"
#include <memory>

class WindowCapture
{
public:
    static constexpr DXGI_FORMAT Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    struct Frame
    {
        Microsoft::WRL::ComPtr<IInspectable> capture;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        D3D11_BOX crop {};
    };
    struct Slot
    {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<IDXGIKeyedMutex> copyMutex;
        UINT64 consumed = 0;
    };

    WindowCapture();
    ~WindowCapture();
    bool Start(HWND target, IDXGIAdapter1* adapter, optihost::CaptureLog log);
    HANDLE FrameEvent() const;
    HRESULT Latest(Frame& frame);
    bool OpenFences(ID3D12Device* device, ID3D12Fence** producer);
    bool CreateSlot(ID3D12Device* device, UINT width, UINT height, Slot& slot, ID3D12Resource** texture12);
    HRESULT Submit(const Frame& frame, Slot& slot, UINT64 seq, optihost::DuplicateMode mode);
    HRESULT MarkConsumed(ID3D12CommandQueue* queue, Slot& slot);

private:
    struct State;
    std::unique_ptr<State> state_;
};

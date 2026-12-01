#pragma once

#include <windows.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <memory>

class PresenterCursor
{
public:
    struct DrawError
    {
        const char* step = nullptr;
        HRESULT hr = S_OK;
    };
    PresenterCursor();
    ~PresenterCursor();
    void Update(bool enabled, const RECT& source, const RECT& destination, POINT surfaceOrigin, bool scaleShape);
    void Stop();
    bool Active() const;
    bool NeedsRedraw();
    bool Draw(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* target,
              DXGI_FORMAT rtvFormat, D3D12_CPU_DESCRIPTOR_HANDLE rtv, UINT slot, decltype(&D3DCompile) compile,
              DrawError& error, bool& firstDraw);

    static int Guard(DWORD presenterPid);

private:
    struct State;
    std::unique_ptr<State> state_;
};

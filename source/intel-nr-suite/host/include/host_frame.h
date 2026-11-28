#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdint>

namespace optihost
{
// In-process interface. This is not a cross-process wire structure.
// All resources belong to the selected adapter LUID and this one frameId.
// The caller owns the resources until its completion fence is signalled.
struct Frame
{
    uint64_t frameId = 0;
    ID3D12Resource* color = nullptr;
    ID3D12Resource* motionVectors = nullptr;
    ID3D12Resource* depth = nullptr;
    ID3D12Resource* preUi = nullptr;
    ID3D12Resource* uiMask = nullptr;
    D3D12_RESOURCE_STATES colorState = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_STATES motionState = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_STATES depthState = D3D12_RESOURCE_STATE_COMMON;
    uint32_t width = 0;
    uint32_t height = 0;
    DXGI_FORMAT colorFormat = DXGI_FORMAT_UNKNOWN;
    float motionScaleX = 1.0f;
    float motionScaleY = 1.0f;
    float frameTimeMs = 16.666667f;
    bool reset = true;
    bool depthInverted = false;
    bool hdrPq = false;
    bool hdrScRgb = false;
};

// Capture/guidance/VSR modules record on the same list before standard dispatch.
// Return false to keep the original frame; no module owns NR/upscaler/FG controls.
using PrepareFrame = bool (*)(ID3D12Device*, ID3D12CommandQueue*,
                              ID3D12GraphicsCommandList*, LUID, Frame&);
}

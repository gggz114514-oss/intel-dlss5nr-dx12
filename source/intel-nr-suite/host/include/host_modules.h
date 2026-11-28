#pragma once

#include "host_frame.h"
#include <windows.h>
#include <memory>

namespace optihost
{
struct ModuleContext
{
    IDXGIAdapter1* adapter = nullptr;
    ID3D12Device* device = nullptr;
    ID3D12CommandQueue* queue = nullptr;
    LUID adapterLuid{};
    uint32_t outputWidth = 0;
    uint32_t outputHeight = 0;
    void (*log)(const char*, ...) = nullptr;
};

struct CapturedFrame
{
    Frame frame;
    ID3D12Fence* readyFence = nullptr;
    uint64_t readyValue = 0;
    ID3D12Fence* consumerFence = nullptr;
    uint64_t consumerValue = 0;
};

// The capture module owns resources and fences. Acquire keeps the returned slot
// immutable until the host signals consumerFence(consumerValue) on its queue
// after ExecuteCommandLists. No raw process-local handles cross IPC.
class CaptureSource
{
  public:
    virtual ~CaptureSource() = default;
    virtual bool Initialize(const ModuleContext&, HWND target, bool preferObs) = 0;
    virtual HANDLE FrameEvent() const = 0;
    virtual bool Acquire(CapturedFrame&) = 0;
    virtual void Shutdown() = 0;
};

// Record runs on the host's list after the ready-fence wait. Guidance executes
// at source resolution, then optional VSR aligns this same frameId bundle.
// Any owned resource returned in Frame remains live until Drain/Shutdown after
// the host completion fence, or an implementation's own per-slot fence wait.
class FrameModule
{
  public:
    virtual ~FrameModule() = default;
    virtual bool Initialize(const ModuleContext&) = 0;
    virtual bool Record(ID3D12GraphicsCommandList*, Frame&) = 0;
    virtual bool RequiresCompletion() const { return false; }
    virtual bool Complete(Frame&, ID3D12Fence*, uint64_t) { return true; }
    virtual void Shutdown() = 0;
};

// D3D11 VPE executes between submitted guidance and the later standard dispatch.
// Process waits readyFence on its D3D11 context, performs this same frameId, then
// queues the D3D12-side wait for its reverse fence before returning.
class VsrModule
{
  public:
    virtual ~VsrModule() = default;
    virtual bool Initialize(const ModuleContext&) = 0;
    virtual bool Process(Frame&, ID3D12Fence* readyFence, uint64_t readyValue) = 0;
    virtual void Submitted(ID3D12Fence* completionFence, uint64_t completionValue) = 0;
    virtual void Shutdown() = 0;
};

// Each factory is linked only when its optional source is supplied to build.ps1.
std::unique_ptr<CaptureSource> CreateCaptureSource();
std::unique_ptr<FrameModule> CreateGuidanceModule();
std::unique_ptr<VsrModule> CreateVsrModule();
}

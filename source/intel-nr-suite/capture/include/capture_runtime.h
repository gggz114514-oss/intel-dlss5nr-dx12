#pragma once
#include "host_modules.h"
#include "capture_settings.h"
#include "idle_presentation_clock.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <chrono>
#include <optional>
#include <utility>

namespace optihost {
bool CaptureNeedsFallback(const CaptureSource* source);
bool CaptureDimensions(const CaptureSource* source, uint32_t& width, uint32_t& height);
enum class SourceState { Ready, Suspended, Changed, Closed };
// Narrow SrcTracker.UpdateState port: keep the selected HWND/PID and client
// geometry, suspend when minimized/invisible, reset history when it resumes.
class CaptureSourceTracker {
public:
    bool Initialize(HWND target);
    SourceState Update();
    bool TakeReset() { return std::exchange(reset_, false); }
    uint32_t Width() const { return width_; }
    uint32_t Height() const { return height_; }
private:
    HWND target_ = nullptr;
    DWORD pid_ = 0;
    uint32_t width_ = 0, height_ = 0;
    bool suspended_ = false, reset_ = true;
};

class CaptureTiming {
public:
    using Clock = std::chrono::steady_clock;
    ~CaptureTiming();
    bool Initialize(HWND target, double refreshRate, CaptureLog log);
    const CaptureSettings& Settings() const { return settings_; }
    SourceState TrackSource();
    bool CaptureReady(); // Async: before acquisition, no expired-grid catch-up.
    bool SubmitReady();  // Front Edge: after acquisition and before GPU work.
    void CaptureStarted() { captureStart_ = Clock::now(); }
    bool TakeReset();
    void ResetHistory() { resumedFromIdle_ = true; }
    void ContentPresented();
    bool IdleRedrawDue() const;
    void IdleAttempted();
    DWORD WaitTimeoutMs() const;
    void SetXeLLOwnsPacing(bool owns) { settings_.xeLLOwnsPacing = owns; }
private:
    bool ReadyAt(Clock::time_point);
    CaptureSettings settings_;
    CaptureSourceTracker tracker_;
    Magpie::IdlePresentationClock idle_;
    Clock::duration period_{};
    Clock::time_point captureStart_{}, submitAt_{};
    HANDLE timer_ = nullptr;
    CaptureLog log_ = nullptr;
    bool resumedFromIdle_ = false;
};

// Host calls Invalidate only after its completion fence. A cached redraw uses
// final terminal pixels and does not re-enter guidance, VSR, NR or upscaling.
class CompletedCaptureCache {
public:
    bool Store(ID3D12Device*, ID3D12GraphicsCommandList*, ID3D12Resource* backBuffer);
    bool CopyTo(ID3D12GraphicsCommandList*, ID3D12Resource* backBuffer) const;
    void Invalidate() { image_.Reset(); }
    bool Available() const { return image_ != nullptr; }
private:
    Microsoft::WRL::ComPtr<ID3D12Resource> image_;
};
}

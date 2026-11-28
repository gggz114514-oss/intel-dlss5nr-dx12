#include "capture_runtime.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace optihost {
bool CaptureSourceTracker::Initialize(HWND target) {
    target_ = target;
    GetWindowThreadProcessId(target, &pid_);
    return Update() != SourceState::Closed;
}
SourceState CaptureSourceTracker::Update() {
    DWORD pid = 0; GetWindowThreadProcessId(target_, &pid);
    if (!IsWindow(target_) || !pid || pid != pid_) return SourceState::Closed;
    WINDOWPLACEMENT placement{sizeof(placement)};
    RECT client{};
    if (!GetWindowPlacement(target_, &placement) || !GetClientRect(target_, &client)) return SourceState::Closed;
    if (!IsWindowVisible(target_) || placement.showCmd == SW_SHOWMINIMIZED ||
        client.right <= client.left || client.bottom <= client.top) {
        suspended_ = true; return SourceState::Suspended;
    }
    if (suspended_) { suspended_ = false; reset_ = true; }
    const auto width = uint32_t(client.right - client.left), height = uint32_t(client.bottom - client.top);
    const bool changed = width_ && (width != width_ || height != height_);
    width_ = width; height_ = height;
    if (changed) { reset_ = true; return SourceState::Changed; }
    return SourceState::Ready;
}
CaptureTiming::~CaptureTiming() { if (timer_) CloseHandle(timer_); }
bool CaptureTiming::Initialize(HWND target, double refresh, CaptureLog log) {
    log_ = log;
    settings_ = LoadCaptureSettings(CaptureExeDir());
    if (!(std::isfinite(refresh) && refresh >= 10 && refresh <= 1000)) refresh = 60;
    const double idleRate = std::min(refresh, settings_.followSource ? double(settings_.idleRate) :
        double(std::min(settings_.idleRate, settings_.frameRate)));
    idle_.SetRate(settings_.idleRedraw ? idleRate : 0.0);
    period_ = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / settings_.frameRate));
    if (log_) log_("External timing: follow=%d base=%d pacing=%s duplicate=%u idle=%g XeLL=%d RTSS-sync=%d",
        settings_.followSource ? 1 : 0, settings_.frameRate,
        settings_.pacing == CapturePacing::FrontEdge ? "FrontEdge" : "Async",
        unsigned(settings_.duplicates), settings_.idleRedraw ? idleRate : 0.0,
        settings_.xeLLOwnsPacing ? 1 : 0, CaptureRtssRate(settings_));
    return tracker_.Initialize(target);
}
SourceState CaptureTiming::TrackSource() { return tracker_.Update(); }
bool CaptureTiming::ReadyAt(Clock::time_point due) {
    const auto now = Clock::now();
    if (due <= now) return true;
    // Port of Magpie WaitForFramePacing: preserve pending messages and never
    // dispatch the host UI while a captured frame is pending submission.
    if (!timer_) timer_ = CreateWaitableTimerExW(nullptr, nullptr,
        CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(due - now).count();
    LARGE_INTEGER delay{}; delay.QuadPart = -std::max<int64_t>(1, (ns + 99) / 100);
    if (timer_ && SetWaitableTimerEx(timer_, &delay, 0, nullptr, nullptr, nullptr, 0))
        MsgWaitForMultipleObjectsEx(1, &timer_, 50, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    else
        MsgWaitForMultipleObjectsEx(0, nullptr, DWORD(std::min<int64_t>((ns + 999999) / 1000000, 50)), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    return Clock::now() >= due;
}
bool CaptureTiming::CaptureReady() {
    return settings_.followSource || settings_.xeLLOwnsPacing || settings_.pacing != CapturePacing::Async ||
        captureStart_ == Clock::time_point{} || ReadyAt(captureStart_ + period_);
}
bool CaptureTiming::SubmitReady() {
    return settings_.followSource || settings_.xeLLOwnsPacing || settings_.pacing != CapturePacing::FrontEdge ||
        submitAt_ == Clock::time_point{} || ReadyAt(submitAt_ + period_);
}
bool CaptureTiming::TakeReset() {
    const bool sourceReset = tracker_.TakeReset();
    return std::exchange(resumedFromIdle_, false) || sourceReset;
}
void CaptureTiming::ContentPresented() { submitAt_ = Clock::now(); idle_.Presented(submitAt_, true); }
bool CaptureTiming::IdleRedrawDue() const {
    const auto remaining = idle_.Remaining(Clock::now());
    return remaining && *remaining <= Clock::duration::zero();
}
void CaptureTiming::IdleAttempted() { idle_.Attempted(Clock::now()); resumedFromIdle_ = true; }
DWORD CaptureTiming::WaitTimeoutMs() const {
    const auto remaining = idle_.Remaining(Clock::now());
    if (!remaining) return 50;
    const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(*remaining).count();
    return DWORD(std::clamp<int64_t>((ns + 999999) / 1000000, 0, 50));
}
namespace {
void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource; b.Transition.StateBefore = before; b.Transition.StateAfter = after;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES; list->ResourceBarrier(1, &b);
}
bool Matches(ID3D12Resource* a, ID3D12Resource* b) {
    if (!a || !b) return false;
    const auto x = a->GetDesc(), y = b->GetDesc();
    return x.Width == y.Width && x.Height == y.Height && x.Format == y.Format;
}
}
bool CompletedCaptureCache::Store(ID3D12Device* device, ID3D12GraphicsCommandList* list, ID3D12Resource* backBuffer) {
    if (!device || !list || !backBuffer) return false;
    if (!Matches(image_.Get(), backBuffer)) {
        // The host drains its queue before a swapchain size/format change.
        image_.Reset();
        auto desc = backBuffer->GetDesc(); desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        D3D12_HEAP_PROPERTIES heap{}; heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&image_)))) return false;
    }
    Transition(list, backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(list, image_.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(image_.Get(), backBuffer);
    Transition(list, image_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
    Transition(list, backBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
    return true;
}
bool CompletedCaptureCache::CopyTo(ID3D12GraphicsCommandList* list, ID3D12Resource* backBuffer) const {
    if (!list || !Matches(image_.Get(), backBuffer)) return false;
    Transition(list, image_.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
    Transition(list, backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(backBuffer, image_.Get());
    Transition(list, backBuffer, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PRESENT);
    Transition(list, image_.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
    return true;
}
}

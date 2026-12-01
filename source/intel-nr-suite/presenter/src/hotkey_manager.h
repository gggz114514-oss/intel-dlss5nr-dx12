#pragma once

#include "hotkey_config.h"

#include <atomic>
#include <thread>

namespace ovl
{
inline constexpr UINT WM_APP_HOTKEY = WM_APP + 17;

UINT CurrentHotkeyModifiers();

class HotkeyManager
{
public:
    ~HotkeyManager();
    void Start(HWND window);
    void Stop();
    void Update(HWND foreground, bool recording, bool block, bool panelOpen);
    void SetBindings(const HotkeyBindings& bindings, bool externalCapture);
    DWORD Failure() const { return failure_.load(); }

private:
    void Run();
    bool OnKey(const KBDLLHOOKSTRUCT& key);
    void CheckHook(HHOOK& hook);
    static LRESULT CALLBACK HookProc(int code, WPARAM msg, LPARAM data);
    static thread_local HotkeyManager* current_;

    HWND window_ = nullptr;
    std::thread thread_;
    std::atomic<DWORD> threadId_ {0};
    std::atomic<DWORD> failure_ {0};
    std::atomic<bool> stopping_ {false};
    std::atomic<unsigned> pendingReleases_ {0};
    std::atomic<HWND> armedForeground_ {nullptr};
    std::atomic<unsigned> flags_ {0};
    std::array<std::atomic<UINT>, kHotkeyCount> bindings_ {};

    // The state below is used only by the hook thread.
    std::array<bool, 256> rawDown_ {}, pressed_ {}, swallowed_ {};
    UINT missedKey_ = 0;
};
}

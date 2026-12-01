#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "hotkey_manager.h"
#include <system_error>

namespace ovl
{
namespace
{
constexpr unsigned Recording = 1, Block = 2, PanelOpen = 4;

bool IsDown(UINT vk)
{
    return (GetAsyncKeyState(int(vk)) & 0x8000) != 0;
}

template<class Down>
UINT Modifiers(Down down)
{
    UINT mods = 0;
    if (down(VK_LCONTROL) || down(VK_RCONTROL)) mods |= MOD_CONTROL;
    if (down(VK_LMENU) || down(VK_RMENU)) mods |= MOD_ALT;
    if (down(VK_LSHIFT) || down(VK_RSHIFT)) mods |= MOD_SHIFT;
    return mods;
}

void MaskAltMenu()
{
    INPUT input {};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = 0xE8;
    input.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof(input));
}
}

thread_local HotkeyManager* HotkeyManager::current_ = nullptr;

UINT CurrentHotkeyModifiers()
{
    return Modifiers(IsDown);
}

HotkeyManager::~HotkeyManager()
{
    Stop();
}

void HotkeyManager::Start(HWND window)
{
    window_ = window;
    try
    {
        thread_ = std::thread(&HotkeyManager::Run, this);
    }
    catch (const std::system_error&)
    {
        failure_.store(ERROR_NOT_ENOUGH_MEMORY);
    }
}

void HotkeyManager::Stop()
{
    if (!thread_.joinable())
        return;
    armedForeground_.store(nullptr);
    stopping_.store(true);
    // StopCapture can end rendering before its own key is released.
    const ULONGLONG until = GetTickCount64() + 300;
    while (pendingReleases_.load() && !failure_.load() && GetTickCount64() < until)
        Sleep(5);
    if (const DWORD id = threadId_.load())
        PostThreadMessageW(id, WM_QUIT, 0, 0);
    thread_.join();
}

void HotkeyManager::Update(HWND foreground, bool recording, bool block, bool panelOpen)
{
    flags_.store((recording ? Recording : 0) | (block ? Block : 0) | (panelOpen ? PanelOpen : 0),
                 std::memory_order_relaxed);
    armedForeground_.store(foreground, std::memory_order_release);
}

void HotkeyManager::SetBindings(const HotkeyBindings& bindings, bool externalCapture)
{
    for (size_t i = 0; i < bindings.size(); ++i)
    {
        const auto key = bindings[i];
        bindings_[i].store(HotkeyAvailable(i, externalCapture) ? (key.mods << 8) | key.vk : 0,
                           std::memory_order_relaxed);
    }
}

void HotkeyManager::Run()
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    MSG msg {};
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    threadId_.store(GetCurrentThreadId());
    if (stopping_.load())
    {
        threadId_.store(0);
        return;
    }
    current_ = this;
    for (UINT vk = 1; vk < rawDown_.size(); ++vk)
        rawDown_[vk] = pressed_[vk] = IsDown(vk);

    HHOOK hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
    if (!hook)
    {
        const DWORD error = GetLastError();
        failure_.store(error ? error : ERROR_INVALID_HOOK_HANDLE);
    }
    const UINT_PTR timer = hook ? SetTimer(nullptr, 0, 100, nullptr) : 0;
    while (hook && GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        if (msg.message == WM_TIMER && msg.wParam == timer)
            CheckHook(hook);
    }
    if (timer)
        KillTimer(nullptr, timer);
    if (hook)
        UnhookWindowsHookEx(hook);
    if (!stopping_.load() && !failure_.load())
        failure_.store(ERROR_INVALID_HOOK_HANDLE);
    current_ = nullptr;
    threadId_.store(0);
}

void HotkeyManager::CheckHook(HHOOK& hook)
{
    // Windows silently removes timed-out hooks. A held configured key missing from
    // the callback on consecutive samples warrants checking the old handle.
    UINT missed = 0;
    if (armedForeground_.load(std::memory_order_acquire) && !(flags_.load(std::memory_order_relaxed) & Recording))
        for (const auto& packed : bindings_)
        {
            const UINT vk = packed.load(std::memory_order_relaxed) & 0xFF;
            if (vk && !rawDown_[vk] && IsDown(vk))
            {
                missed = vk;
                break;
            }
        }
    if (missed && missed == missedKey_)
    {
        if (UnhookWindowsHookEx(hook))
        {
            rawDown_[missed] = pressed_[missed] = true;
            hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
            if (!hook)
            {
                const DWORD error = GetLastError();
                failure_.store(error ? error : ERROR_INVALID_HOOK_HANDLE);
            }
        }
        else if (GetLastError() == ERROR_INVALID_HOOK_HANDLE)
        {
            hook = nullptr;
            failure_.store(ERROR_INVALID_HOOK_HANDLE);
            PostMessageW(window_, WM_NULL, 0, 0);
        }
        missed = 0;
    }
    missedKey_ = missed;
}

LRESULT CALLBACK HotkeyManager::HookProc(int code, WPARAM msg, LPARAM data)
{
    if (code == HC_ACTION && current_ && current_->OnKey(*reinterpret_cast<const KBDLLHOOKSTRUCT*>(data)))
        return 1;
    return CallNextHookEx(nullptr, code, msg, data);
}

bool HotkeyManager::OnKey(const KBDLLHOOKSTRUCT& event)
{
    if (event.vkCode >= rawDown_.size())
        return false;
    const bool down = !(event.flags & LLKHF_UP);
    rawDown_[event.vkCode] = down;
    if (event.flags & LLKHF_INJECTED)
        return false;
    const UINT vk = HotkeyVirtualKey(event.vkCode, (event.flags & LLKHF_EXTENDED) != 0);
    const bool wasDown = pressed_[vk];
    pressed_[vk] = down;
    // Complete a swallowed pair even when the action has since transferred focus.
    if (swallowed_[vk])
    {
        swallowed_[vk] = down;
        if (!down)
            pendingReleases_.fetch_sub(1, std::memory_order_relaxed);
        return true;
    }
    const HWND armed = armedForeground_.load(std::memory_order_acquire);
    const unsigned flags = flags_.load(std::memory_order_relaxed);
    if (!down || wasDown || !armed || (flags & Recording) || ModifierForKey(vk) ||
        pressed_[VK_LWIN] || pressed_[VK_RWIN])
        return false;

    const UINT mods = Modifiers([this](UINT key) { return pressed_[key]; });
    if (vk == VK_ESCAPE && mods == 0 && (flags & PanelOpen))
    {
        if (GetForegroundWindow() == armed)
            PostMessageW(window_, WM_APP_HOTKEY, WPARAM(HotkeyAction::Count), 0);
        return false;
    }
    const KeyBinding key {vk, mods};
    if (!vk || !ValidHotkey(key))
        return false;
    const UINT packed = (mods << 8) | vk;
    for (size_t i = 0; i < bindings_.size(); ++i)
    {
        if (bindings_[i].load(std::memory_order_relaxed) != packed)
            continue;
        const HWND foreground = GetForegroundWindow();
        if ((foreground != armed && foreground != window_) || !PostMessageW(window_, WM_APP_HOTKEY, i, 0))
            return false;
        if (!(flags & Block))
            return false;
        swallowed_[vk] = true;
        pendingReleases_.fetch_add(1, std::memory_order_relaxed);
        if (mods & MOD_ALT)
            MaskAltMenu();
        return true;
    }
    return false;
}
}

#pragma once

#include <windows.h>
#include <array>
#include <string>
#include <string_view>

namespace ovl
{
enum class HotkeyAction : unsigned
{
    TogglePanel, ToggleFullscreen, Screenshot, ToggleOverlay, ToggleNr, ToggleSplit, StopCapture, Count
};

struct KeyBinding
{
    UINT vk = 0;
    UINT mods = 0;
    constexpr bool operator==(const KeyBinding&) const = default;
};

inline constexpr UINT kHotkeyModifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT;
inline constexpr size_t kHotkeyCount = static_cast<size_t>(HotkeyAction::Count);
using HotkeyBindings = std::array<KeyBinding, kHotkeyCount>;

inline constexpr const wchar_t* kHotkeyIniKeys[] = {
    L"HotkeyPanel", L"HotkeyFullscreen", L"HotkeyScreenshot", L"HotkeyOverlay",
    L"HotkeyNr", L"HotkeySplit", L"HotkeyStopCapture"
};

constexpr HotkeyBindings DefaultHotkeys(bool externalCapture)
{
    return {{{VK_INSERT, externalCapture ? MOD_CONTROL : 0u},
             {externalCapture ? VK_RETURN : 0u, externalCapture ? MOD_CONTROL | MOD_SHIFT : 0u},
             {VK_F11, 0}, {VK_END, 0}, {VK_PRIOR, 0}, {VK_NEXT, 0},
             {externalCapture ? VK_F12 : 0u, externalCapture ? MOD_CONTROL | MOD_SHIFT : 0u}}};
}

constexpr bool HotkeyAvailable(size_t index, bool externalCapture)
{
    return index < kHotkeyCount && (externalCapture ||
        (index != size_t(HotkeyAction::ToggleFullscreen) && index != size_t(HotkeyAction::StopCapture)));
}

constexpr UINT ModifierForKey(UINT vk)
{
    switch (vk)
    {
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return MOD_CONTROL;
    case VK_MENU: case VK_LMENU: case VK_RMENU: return MOD_ALT;
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return MOD_SHIFT;
    default: return 0;
    }
}

constexpr bool ValidHotkey(KeyBinding key)
{
    if (!key.vk)
        return !key.mods;
    return key.vk <= 0xFE && !(key.mods & ~kHotkeyModifiers) && !ModifierForKey(key.vk) &&
           key.vk != VK_LWIN && key.vk != VK_RWIN && key.vk != VK_ESCAPE &&
           !(key.vk == VK_DELETE && (key.mods & (MOD_CONTROL | MOD_ALT)) == (MOD_CONTROL | MOD_ALT)) &&
           !(key.vk == VK_TAB && (key.mods & MOD_ALT));
}

constexpr UINT HotkeyVirtualKey(UINT vk, bool extended)
{
    return vk == VK_INSERT && !extended ? VK_NUMPAD0 : vk;
}

struct HotkeyName
{
    UINT vk;
    std::wstring_view text;
};

inline constexpr HotkeyName kCanonicalHotkeyNames[] = {
    {VK_INSERT, L"Insert"}, {VK_DELETE, L"Delete"}, {VK_HOME, L"Home"}, {VK_END, L"End"},
    {VK_PRIOR, L"PageUp"}, {VK_NEXT, L"PageDown"}, {VK_RETURN, L"Enter"}, {VK_TAB, L"Tab"},
    {VK_SPACE, L"Space"}, {VK_PAUSE, L"Pause"}, {VK_SCROLL, L"ScrollLock"}, {VK_SNAPSHOT, L"PrintScreen"},
    {VK_ADD, L"Add"}, {VK_SUBTRACT, L"Subtract"}, {VK_MULTIPLY, L"Multiply"}, {VK_DIVIDE, L"Divide"},
    {VK_OEM_3, L"`"}, {VK_OEM_MINUS, L"-"}, {VK_OEM_PLUS, L"="}, {VK_OEM_4, L"["},
    {VK_OEM_6, L"]"}, {VK_OEM_5, L"\\"}, {VK_OEM_1, L";"}, {VK_OEM_7, L"'"},
    {VK_OEM_COMMA, L","}, {VK_OEM_PERIOD, L"."}, {VK_OEM_2, L"/"}
};

constexpr wchar_t UpperHotkeyChar(wchar_t c)
{
    return c >= L'a' && c <= L'z' ? wchar_t(c - L'a' + L'A') : c;
}

constexpr bool EqualHotkeyText(std::wstring_view lhs, std::wstring_view rhs)
{
    if (lhs.size() != rhs.size())
        return false;
    for (size_t i = 0; i < lhs.size(); ++i)
        if (UpperHotkeyChar(lhs[i]) != UpperHotkeyChar(rhs[i]))
            return false;
    return true;
}

constexpr std::wstring_view TrimHotkeyText(std::wstring_view value)
{
    const auto start = value.find_first_not_of(L" \t\r\n");
    return start == value.npos ? std::wstring_view{} :
        value.substr(start, value.find_last_not_of(L" \t\r\n") - start + 1);
}

constexpr UINT ParseHotkeyVk(std::wstring_view key)
{
    for (const auto& name : kCanonicalHotkeyNames)
        if (EqualHotkeyText(key, name.text))
            return name.vk;
    constexpr HotkeyName aliases[] = {
        {VK_INSERT, L"Ins"}, {VK_DELETE, L"Del"}, {VK_PRIOR, L"PgUp"},
        {VK_NEXT, L"PgDn"}, {VK_RETURN, L"Return"}, {VK_OEM_3, L"Oem3"}
    };
    for (const auto& name : aliases)
        if (EqualHotkeyText(key, name.text))
            return name.vk;
    if (key.size() == 1)
    {
        const auto c = UpperHotkeyChar(key[0]);
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9'))
            return c;
    }
    if (key.size() >= 2 && key.size() <= 3 && UpperHotkeyChar(key[0]) == L'F' && key[1] != L'0')
    {
        unsigned n = 0;
        for (auto c : key.substr(1))
        {
            if (c < L'0' || c > L'9')
                return 0;
            n = n * 10 + (c - L'0');
        }
        return n <= 24 ? VK_F1 + n - 1 : 0;
    }
    if (key.size() == 7 && EqualHotkeyText(key.substr(0, 6), L"Numpad") && key[6] >= L'0' && key[6] <= L'9')
        return VK_NUMPAD0 + key[6] - L'0';
    if (key.size() == 7 && EqualHotkeyText(key.substr(0, 5), L"VK_0x"))
    {
        constexpr std::wstring_view digits = L"0123456789ABCDEF";
        const auto high = digits.find(UpperHotkeyChar(key[5]));
        const auto low = digits.find(UpperHotkeyChar(key[6]));
        if (high != digits.npos && low != digits.npos)
            return UINT(high * 16 + low);
    }
    return 0;
}

constexpr bool ParseHotkey(std::wstring_view text, KeyBinding& result)
{
    text = TrimHotkeyText(text);
    if (EqualHotkeyText(text, L"None"))
    {
        result = {};
        return true;
    }
    UINT mods = 0;
    for (auto plus = text.find(L'+'); plus != text.npos; plus = text.find(L'+'))
    {
        const auto token = TrimHotkeyText(text.substr(0, plus));
        const UINT mod = EqualHotkeyText(token, L"Ctrl") ? MOD_CONTROL :
            EqualHotkeyText(token, L"Alt") ? MOD_ALT : EqualHotkeyText(token, L"Shift") ? MOD_SHIFT : 0;
        if (!mod || (mods & mod))
            return false;
        mods |= mod;
        text.remove_prefix(plus + 1);
    }
    const KeyBinding key {ParseHotkeyVk(TrimHotkeyText(text)), mods};
    if (!key.vk || !ValidHotkey(key))
        return false;
    result = key;
    return true;
}

inline std::wstring FormatHotkey(KeyBinding key)
{
    if (!key.vk)
        return L"None";
    std::wstring result;
    if (key.mods & MOD_CONTROL) result += L"Ctrl+";
    if (key.mods & MOD_ALT) result += L"Alt+";
    if (key.mods & MOD_SHIFT) result += L"Shift+";
    for (const auto& name : kCanonicalHotkeyNames)
        if (name.vk == key.vk)
            return result.append(name.text);
    if ((key.vk >= '0' && key.vk <= '9') || (key.vk >= 'A' && key.vk <= 'Z'))
        return result + wchar_t(key.vk);
    if (key.vk >= VK_F1 && key.vk <= VK_F24)
        return result + L"F" + std::to_wstring(key.vk - VK_F1 + 1);
    if (key.vk >= VK_NUMPAD0 && key.vk <= VK_NUMPAD9)
        return result + L"Numpad" + wchar_t(L'0' + key.vk - VK_NUMPAD0);
    constexpr wchar_t digits[] = L"0123456789ABCDEF";
    return result + L"VK_0x" + digits[(key.vk >> 4) & 15] + digits[key.vk & 15];
}
}

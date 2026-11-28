#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace optihost {
using CaptureLog = void (*)(const char*, ...);
enum class DuplicateMode : uint32_t { Never = 0, Dynamic = 1, Always = 2 };
enum class CapturePacing : uint32_t { FrontEdge = 0, Async = 1 };

struct CaptureSettings {
    bool followSource = true;
    int frameRate = 60;
    CapturePacing pacing = CapturePacing::FrontEdge;
    DuplicateMode duplicates = DuplicateMode::Never;
    bool idleRedraw = true;
    int idleRate = 30;
    bool xeLLOwnsPacing = false;
    bool rtssSync = false;
    int inputHeight = 0;
    bool videoSource = false;
};
inline std::wstring CaptureExeDir() {
    wchar_t path[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!n || n == ARRAYSIZE(path)) return {};
    const std::wstring full(path, n);
    const auto cut = full.find_last_of(L"\\/");
    return cut == std::wstring::npos ? std::wstring{} : full.substr(0, cut + 1);
}
inline CaptureSettings LoadCaptureSettings(const std::wstring& directory) {
    CaptureSettings s;
    const auto ini = directory + L"capture_defaults.ini";
    const auto read = [&](const wchar_t* section, const wchar_t* key, int def) {
        return static_cast<int>(GetPrivateProfileIntW(section, key, def, ini.c_str()));
    };
    s.followSource = read(L"CaptureTiming", L"FollowSource", 1) != 0;
    s.frameRate = std::clamp(read(L"CaptureTiming", L"FrameRate", 60), 15, 360);
    s.pacing = read(L"CaptureTiming", L"Pacing", 0) == 1 ? CapturePacing::Async : CapturePacing::FrontEdge;
    s.duplicates = static_cast<DuplicateMode>(std::clamp(read(L"CaptureTiming", L"DuplicateDetection", 0), 0, 2));
    s.idleRedraw = read(L"CaptureTiming", L"IdleRedraw", 1) != 0;
    s.idleRate = std::clamp(read(L"CaptureTiming", L"IdleRate", 30), 15, 360);
    s.xeLLOwnsPacing = read(L"CaptureTiming", L"XeLLOwnsPacing", 0) != 0;
    s.rtssSync = read(L"CaptureTiming", L"RTSSSync", 0) != 0;
    s.inputHeight = read(L"OBS", L"InputHeight", 0);
    wchar_t sourceKind[32]{};
    GetPrivateProfileStringW(L"OBS", L"SourceKind", L"window", sourceKind, ARRAYSIZE(sourceKind), ini.c_str());
    s.videoSource = _wcsicmp(sourceKind, L"video") == 0;
    return s;
}
// Same Magpie policy: synchronized RTSS limiting follows the effective base
// target, never an FG multiplier. Follow-source has no synchronized limit.
inline int CaptureRtssRate(const CaptureSettings& s) {
    return s.rtssSync && !s.followSource ? s.frameRate : 0;
}
struct ObsInputPlan { uint32_t width = 0, height = 0; bool scaled = false; };
// Port of RealtimeToolbox.ObsInputScale.Plan. Only explicitly identified
// stretched low-resolution video may request a downfilter; games stay 1:1.
inline bool PlanObsInput(uint32_t width, uint32_t height, const CaptureSettings& s, ObsInputPlan& p) {
    if (width < 2 || height < 2 || (s.inputHeight != 0 && s.inputHeight != 720 && s.inputHeight != 1080) ||
        (s.inputHeight != 0 && !s.videoSource)) return false;
    p = {width, height, false};
    if (!s.inputHeight) return true;
    const double boxWidth = s.inputHeight == 720 ? 1280.0 : 1920.0;
    const double scale = std::min(1.0, std::min(boxWidth / width, double(s.inputHeight) / height));
    if (scale >= 1.0) return true;
    p.width = std::max(2u, uint32_t(std::floor(width * scale)) / 2 * 2);
    p.height = std::max(2u, uint32_t(std::floor(height * scale)) / 2 * 2);
    p.scaled = p.width != width || p.height != height;
    return true;
}
}

#include "obs_configuration.h"
#include <filesystem>
#include <fstream>
#include <sstream>

namespace optihost {
namespace {
std::string Utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
    std::string output(size_t(count), '\0');
    if (count) WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), output.data(), count, nullptr, nullptr);
    return output;
}
std::string JsonString(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') { out += '\\'; out += char(c); }
        else if (c < 0x20) {
            static constexpr char hex[] = "0123456789abcdef";
            out += "\\u00"; out += hex[c >> 4]; out += hex[c & 15];
        } else out += char(c);
    }
    return out + '"';
}
std::string ObsEscape(const std::wstring& text) {
    std::string out;
    for (char c : Utf8(text)) {
        if (c == '#') out += "#22";
        else if (c == ':') out += "#3A";
        else out += c;
    }
    return out;
}
bool Save(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), std::streamsize(text.size()));
    return bool(file);
}
// Reused dedicated OBS 32 cold-start dock state from LiveSession.cs. Avoids
// OBS resetting/activating its UI despite --minimize-to-tray.
constexpr char dockState[] = "AAAA/wAAAAD9AAAAAgAAAAAAAAEYAAAAAPwCAAAAAvsAAAAUAHMAYwBlAG4AZQBzAEQAbwBjAGsBAAAAAP////8AAAB5AP////sAAAAWAHMAbwB1AHIAYwBlAHMARABvAGMAawEAAAAA/////wAAAHkA////AAAAAwAAA8cAAADY/AEAAAAE+wAAABIAbQBpAHgAZQByAEQAbwBjAGsBAAAAAAAAAkAAAAD3AP////sAAAAeAHQAcgBhAG4AcwBpAHQAaQBvAG4AcwBEAG8AYwBrAQAAAAAAAACzAAAAggD////7AAAAGABjAG8AbgB0AHIAbwBsAHMARABvAGMAawEAAAAAAAAAzAAAAKIA////+wAAABIAcwB0AGEAdABzAEQAbwBjAGsCAAADogAAAosAAAK8AAAAyAAAAAAAAAAAAAAAAQAAAAIAAAABAAAAAvwAAAAA";
}
std::string BuildObsScene(const ObsWindowIdentity& window, const ObsInputPlan& plan) {
    const auto identity = JsonString(ObsEscape(window.title) + ":" + ObsEscape(window.windowClass) + ":" + ObsEscape(window.executable));
    std::ostringstream out;
    out << R"({"name":"IntelNRSuite","current_scene":"Selected Source Only","current_program_scene":"Selected Source Only","scene_order":[{"name":"Selected Source Only"}],"sources":[{"name":"Selected Window","id":"window_capture","versioned_id":"window_capture","uuid":"3d696173-0b5b-4b78-9775-04aab4f40eab","settings":{"window":)"
        << identity << R"(,"priority":0,"method":2,"cursor":false,"client_area":true,"force_sdr":true,"capture_audio":false},"filters":[)";
    // OBS loads forward, inserting at the front: bridge.target=scale_filter.
    // Scale only the explicit video path with the original stock GPU filter.
    if (plan.scaled)
        out << R"({"name":"XeSS Input Scale","id":"scale_filter","versioned_id":"scale_filter","enabled":true,"settings":{"resolution":")"
            << plan.width << 'x' << plan.height << R"(","sampling":"bicubic","undistort":false}},)";
    out << R"({"name":"XeSS GPU Bridge","id":"xess_obs_bridge_filter","versioned_id":"xess_obs_bridge_filter","enabled":true,"settings":{}}]},{"name":"Selected Source Only","id":"scene","versioned_id":"scene","settings":{"items":[{"name":"Selected Window","source_uuid":"3d696173-0b5b-4b78-9775-04aab4f40eab","visible":true,"id":1,"pos":{"x":0,"y":0},"scale":{"x":1,"y":1},"rot":0,"align":5}],"id_counter":1}}]})";
    return out.str();
}
bool WriteObsConfiguration(const std::wstring& root, const ObsWindowIdentity& window,
                           const ObsInputPlan& plan, unsigned fps, unsigned adapterIndex) {
    namespace fs = std::filesystem;
    const fs::path obs(root), config = obs / L"config/obs-studio";
    const auto profile = config / L"basic/profiles/IntelNRSuite", scenes = config / L"basic/scenes";
    std::error_code ec;
    fs::create_directories(profile, ec); if (ec) return false;
    fs::create_directories(scenes, ec); if (ec) return false;
    fs::create_directories(config / L"temp", ec); if (ec) return false;
    const std::string basic = "[General]\nFirstRun=true\nConfirmOnExit=false\n[Basic]\nProfile=IntelNRSuite\nProfileDir=IntelNRSuite\nSceneCollection=IntelNRSuite\nSceneCollectionFile=IntelNRSuite\n[BasicWindow]\nPreviewEnabled=false\nSysTrayEnabled=true\nSysTrayWhenStarted=true\n";
    const std::string video = "[Video]\nAdapterIdx=" + std::to_string(adapterIndex) + "\n";
    std::ostringstream profileText;
    profileText << "[General]\nName=IntelNRSuite\n[Video]\nBaseCX=" << plan.width << "\nBaseCY=" << plan.height
        << "\nOutputCX=" << plan.width << "\nOutputCY=" << plan.height << "\nFPSType=1\nFPSInt=" << fps
        << "\nColorFormat=NV12\nColorSpace=709\nColorRange=Partial\n[Audio]\nSampleRate=48000\nChannelSetup=Stereo\n[Output]\nMode=Simple\n";
    return Save(obs / L"portable_mode.txt", "Dedicated Intel NR Suite OBS instance\n") &&
        Save(config / L"global.ini", basic + video) &&
        Save(config / L"user.ini", basic + "DockState=" + dockState + '\n') &&
        Save(profile / L"basic.ini", profileText.str()) &&
        Save(scenes / L"IntelNRSuite.json", BuildObsScene(window, plan));
}
}

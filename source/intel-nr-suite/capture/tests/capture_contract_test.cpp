#include "capture_settings.h"
#include "obs_configuration.h"
#include "idle_presentation_clock.h"
#include "obs_bridge_protocol.h"
#include <cstdio>
#include <cstdlib>
#include <chrono>

static void Check(bool value, const char* reason) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", reason); std::exit(1); }
}
int main() {
    using namespace optihost;
    CaptureSettings settings;
    ObsInputPlan plan{};
    Check(PlanObsInput(2560, 1440, settings, plan) && plan.width == 2560 && plan.height == 1440 && !plan.scaled,
        "native game capture stays 1:1");
    settings.inputHeight = 720;
    Check(!PlanObsInput(2560, 1440, settings, plan), "game downfilter is refused");
    settings.videoSource = true;
    Check(PlanObsInput(2560, 1440, settings, plan) && plan.width == 1280 && plan.height == 720 && plan.scaled,
        "explicit stretched video uses existing 720p filter plan");
    Check(PlanObsInput(960, 540, settings, plan) && plan.width == 960 && plan.height == 540 && !plan.scaled,
        "capture filter never enlarges source");
    Check(PlanObsInput(2048, 1536, settings, plan) && plan.width == 960 && plan.height == 720,
        "video filter preserves aspect ratio");
    settings.inputHeight = 900;
    Check(!PlanObsInput(2560, 1440, settings, plan), "unsupported filter request rejected");
    settings.rtssSync = true;
    Check(CaptureRtssRate(settings) == 0, "follow source has no synchronized RTSS limit");
    settings.followSource = false; settings.frameRate = 48;
    Check(CaptureRtssRate(settings) == 48, "RTSS uses base target without FG multiplier");
    const auto native = BuildObsScene({L"Title:#\"\n", L"Class", L"player.exe"}, {1280, 720, false});
    Check(native.find("game_capture") == std::string::npos && native.find("window_capture") != std::string::npos,
        "external capture uses portable window source without game hook");
    Check(native.find("scale_filter") == std::string::npos && native.find("xess_obs_bridge_filter") != std::string::npos,
        "native source has bridge only");
    Check(native.find("#3A#22\\\"\\u000a:Class:player.exe") != std::string::npos, "OBS and JSON identity escaping");
    const auto video = BuildObsScene({L"Video", L"Class", L"player.exe"}, {1280, 720, true});
    Check(video.find("scale_filter") < video.find("xess_obs_bridge_filter"), "OBS filter insertion order preserved");
    Check(video.find("\"force_sdr\":true") != std::string::npos && video.find("\"scale\":{\"x\":1,\"y\":1}") != std::string::npos,
        "stock SDR handling and no scene rescale");
    Magpie::IdlePresentationClock idle;
    using namespace std::chrono;
    const auto start = Magpie::IdlePresentationClock::Clock::time_point{} + seconds(1);
    idle.SetRate(30); idle.Presented(start, true);
    Check(idle.Remaining(start + milliseconds(499)).value() > milliseconds(0), "normal 24/30 FPS gaps do not trigger idle");
    Check(idle.Remaining(start + milliseconds(500)).value() == milliseconds(0), "idle begins at half second");
    idle.Attempted(start + milliseconds(500));
    Check(idle.Remaining(start + milliseconds(510)).value() > milliseconds(0), "idle attempts are paced");
    idle.Presented(start + milliseconds(600), true);
    Check(idle.Remaining(start + milliseconds(610)).value() >= milliseconds(490), "new content resets idle threshold");
    idle.SetRate(0);
    Check(!idle.Remaining(start + seconds(5)), "disabled idle waits for source");
    std::puts("PASS: native/video resolution, portable OBS configuration, RTSS base target, Magpie idle clock and protocol ABI (CPU only).");
}

#include "capture_runtime.h"
#include "obs_configuration.h"
#include "obs_bridge_reader.h"
#include <filesystem>
#include <array>
#include <cmath>

namespace optihost {
namespace {
bool ReadWindowIdentity(HWND target, ObsWindowIdentity& identity) {
    wchar_t title[32768]{}, windowClass[256]{};
    GetWindowTextW(target, title, ARRAYSIZE(title));
    if (!GetClassNameW(target, windowClass, ARRAYSIZE(windowClass))) return false;
    DWORD pid = 0; GetWindowThreadProcessId(target, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    wchar_t executable[32768]{}; DWORD size = ARRAYSIZE(executable);
    const bool read = process && QueryFullProcessImageNameW(process, 0, executable, &size);
    if (process) CloseHandle(process);
    if (!read) return false;
    identity = {title, windowClass, std::filesystem::path(executable).filename().wstring()};
    return true;
}
unsigned AdapterIndex(IDXGIAdapter1* adapter, LUID luid) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return UINT_MAX;
    for (unsigned i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> entry;
        if (FAILED(factory->EnumAdapters1(i, &entry))) return UINT_MAX;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(entry->GetDesc1(&desc)) && std::memcmp(&desc.AdapterLuid, &luid, sizeof(LUID)) == 0) return i;
    }
}
unsigned SourceRefresh(HWND target) {
    MONITORINFOEXW monitor{}; monitor.cbSize = sizeof(monitor);
    DEVMODEW mode{}; mode.dmSize = sizeof(mode);
    if (GetMonitorInfoW(MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST), &monitor) &&
        EnumDisplaySettingsW(monitor.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
        return mode.dmDisplayFrequency;
    return 60;
}
BOOL CALLBACK CloseOwnedWindow(HWND hwnd, LPARAM parameter) {
    DWORD pid = 0; GetWindowThreadProcessId(hwnd, &pid);
    if (pid == DWORD(parameter)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return TRUE;
}
class PortableObsCapture final : public CaptureSource {
public:
    ~PortableObsCapture() override { Shutdown(); }
    bool Initialize(const ModuleContext& context, HWND target, bool preferObs) override {
        context_ = context;
        if (!preferObs) return Unavailable("PreferOBS=0");
        if (!context.device || !context.adapter || !tracker_.Initialize(target)) return Unavailable("invalid source/device");
        const LUID deviceLuid = context.device->GetAdapterLuid();
        if (std::memcmp(&deviceLuid, &context.adapterLuid, sizeof(LUID)) != 0) return Unavailable("host adapter LUID mismatch");
        const auto directory = CaptureExeDir();
        const auto runtime = directory + L"obs\\runtime\\";
        const auto executable = runtime + L"bin\\64bit\\obs64.exe";
        const auto plugin = runtime + L"obs-plugins\\64bit\\xess-obs-bridge.dll";
        if (GetFileAttributesW(executable.c_str()) == INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW(plugin.c_str()) == INVALID_FILE_ATTRIBUTES) return Unavailable("missing imported obs/runtime executable or xess-obs-bridge plugin");
        settings_ = LoadCaptureSettings(directory);
        ObsInputPlan plan{};
        if (!PlanObsInput(tracker_.Width(), tracker_.Height(), settings_, plan))
            return Unavailable("InputHeight requires explicit SourceKind=video and 0/720/1080");
        ObsWindowIdentity identity{};
        const unsigned adapterIndex = AdapterIndex(context.adapter, context.adapterLuid);
        if (!ReadWindowIdentity(target, identity) || adapterIndex == UINT_MAX) return Unavailable("window identity/adapter unavailable");
        const unsigned fps = settings_.followSource ? SourceRefresh(target) : unsigned(settings_.frameRate);
        if (!WriteObsConfiguration(runtime, identity, plan, fps, adapterIndex)) return Unavailable("dedicated portable OBS configuration is not writable");
        // Keep child scratch out of the user's TEMP. The dedicated portable
        // runtime owns all OBS config and child scratch.
        std::wstring environment;
        LPWCH inherited = GetEnvironmentStringsW();
        if (!inherited) return Unavailable("child environment unavailable");
        for (const wchar_t* p = inherited; *p; p += wcslen(p) + 1) {
            if (_wcsnicmp(p, L"TEMP=", 5) == 0 || _wcsnicmp(p, L"TMP=", 4) == 0) continue;
            environment.append(p, wcslen(p) + 1);
        }
        FreeEnvironmentStringsW(inherited);
        const auto childTemp = runtime + L"config\\obs-studio\\temp";
        for (const auto& entry : {L"TEMP=" + childTemp, L"TMP=" + childTemp}) { environment += entry; environment += L'\0'; }
        environment += L'\0';
        std::wstring command = L"\"" + executable + L"\" --portable --multi --disable-updater --minimize-to-tray --profile IntelNRSuite --collection IntelNRSuite";
        STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.dwFlags = STARTF_USESHOWWINDOW; startup.wShowWindow = SW_SHOWMINNOACTIVE;
        PROCESS_INFORMATION process{};
        const auto cwd = runtime + L"bin\\64bit";
        if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, environment.data(), cwd.c_str(), &startup, &process))
            return Unavailable("portable OBS CreateProcess failed");
        process_ = process.hProcess; pid_ = process.dwProcessId; CloseHandle(process.hThread);
        target_ = target; reader_.diagnostic_target(target); reader_.configure(settings_.duplicates, context.log);
        std::string error;
        if (!reader_.connect(pid_, context.device, context.adapter, context.adapterLuid, error) ||
            !reader_.open_on_device(context.device, resources_, error)) {
            Unavailable(error.c_str()); Shutdown(); return false;
        }
        if (reader_.width() != plan.width || reader_.height() != plan.height) {
            Unavailable("OBS bridge extent differs from native/video-filter plan"); Shutdown(); return false;
        }
        if (context.log) context.log("Portable OBS initialized: pid=%lu window=%llu source=%ux%u captured=%ux%u LUID=%08lX:%08lX; SDR stock window capture (no injection).",
            static_cast<unsigned long>(pid_), static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(target)),
            tracker_.Width(), tracker_.Height(), plan.width, plan.height,
            static_cast<unsigned long>(context.adapterLuid.HighPart), static_cast<unsigned long>(context.adapterLuid.LowPart));
        return true;
    }
    HANDLE FrameEvent() const override { return reader_.frame_event(); }
    bool Acquire(CapturedFrame& out) override {
        out = {};
        if (failed_ || !process_) return false;
        const auto state = tracker_.Update();
        if (state == SourceState::Suspended) return false;
        if (state == SourceState::Changed || state == SourceState::Closed || WaitForSingleObject(process_, 0) == WAIT_OBJECT_0)
            return Failed("OBS source geometry/identity changed or owned process exited");
        ObsBridgeFrame frame{}; std::string error;
        if (!reader_.next(frame, 0, error)) {
            if (error == "obs_bridge_frame_timeout" || error == "obs_bridge_duplicate") return false;
            return Failed(error.c_str());
        }
        auto& f = out.frame;
        f.frameId = ++frameId_; f.color = frame.resource; f.colorFormat = frame.format;
        f.width = reader_.width(); f.height = reader_.height();
        f.reset = tracker_.TakeReset() || frameId_ == 1;
        if (lastQpc_ && frame.qpc_timestamp > lastQpc_) {
            LARGE_INTEGER frequency{}; QueryPerformanceFrequency(&frequency);
            f.frameTimeMs = float(1000.0 * double(frame.qpc_timestamp - lastQpc_) / double(frequency.QuadPart));
        }
        lastQpc_ = frame.qpc_timestamp;
        out.readyFence = frame.producer_fence; out.readyValue = frame.producer_fence_value;
        if (!reader_.reserve_consumption(UINT(frame.slot), out.consumerFence, out.consumerValue)) return Failed("OBS consumer fence unavailable");
        return true;
    }
    void Shutdown() override {
        // Host must drain its queue first. Close only this module's connection
        // and ask its own OBS process to exit normally; never force-kill it.
        reader_.close(); for (auto& resource : resources_) resource.Reset();
        if (process_) {
            if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) {
                EnumWindows(CloseOwnedWindow, LPARAM(pid_));
                if (WaitForSingleObject(process_, 2000) != WAIT_OBJECT_0 && context_.log)
                    context_.log("Owned portable OBS pid=%lu did not confirm normal exit; no force termination was attempted.", static_cast<unsigned long>(pid_));
            }
            CloseHandle(process_); process_ = nullptr;
        }
        pid_ = 0; target_ = nullptr;
    }
    bool NeedsFallback() const { return failed_; }
    bool Dimensions(uint32_t& width, uint32_t& height) const {
        width = reader_.width(); height = reader_.height();
        return width && height;
    }
private:
    bool Unavailable(const char* reason) {
        if (context_.log) context_.log("Portable OBS unavailable (%s); selecting existing WGC fallback.", reason);
        return false;
    }
    bool Failed(const char* reason) { failed_ = true; return Unavailable(reason); }
    ModuleContext context_{};
    CaptureSettings settings_;
    CaptureSourceTracker tracker_;
    ObsBridgeReader reader_;
    std::array<ComPtr<ID3D12Resource>, xess_obs_bridge::kRingSlots> resources_{};
    HANDLE process_ = nullptr;
    HWND target_ = nullptr;
    DWORD pid_ = 0;
    uint64_t frameId_ = 0, lastQpc_ = 0;
    bool failed_ = false;
};
}
std::unique_ptr<CaptureSource> CreateCaptureSource() { return std::make_unique<PortableObsCapture>(); }
bool CaptureNeedsFallback(const CaptureSource* source) {
    const auto* obs = dynamic_cast<const PortableObsCapture*>(source);
    return obs && obs->NeedsFallback();
}
bool CaptureDimensions(const CaptureSource* source, uint32_t& width, uint32_t& height) {
    const auto* obs = dynamic_cast<const PortableObsCapture*>(source);
    return obs && obs->Dimensions(width, height);
}
}

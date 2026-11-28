#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "ipc_protocol.h"
#include "vsr_policy.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

constexpr int64_t kSequence = 0x100000001LL;
constexpr int64_t kAck = 0x100000002LL;
static_assert(optihost::VsrIsUpscale(1280, 720, 2560, 1440));
static_assert(!optihost::VsrIsUpscale(2560, 1440, 2560, 1440));
static_assert(!optihost::VsrIsUpscale(2560, 1440, 1280, 720));
static_assert(!optihost::VsrIsUpscale(1280, 1080, 1920, 720));
int Consume(uint32_t pid)
{
    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, ovl::MakeIpcName(pid).c_str());
    HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, ovl::MakeEventName(pid).c_str());
    if (!map || !event) return 10;
    auto* ipc = static_cast<ovl::IntelNrOverlayIpc*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ovl::IntelNrOverlayIpc)));
    if (!ipc || WaitForSingleObject(event, 2000) != WAIT_OBJECT_0) return 11;
    const long before = InterlockedCompareExchange(reinterpret_cast<volatile long*>(&ipc->reserved0), 0, 0);
    const bool valid = before == 2 && ipc->magic == ovl::kOverlayIpcMagic && ipc->version == 3 &&
        ipc->gamePid == pid && ipc->gameHwnd == 0x12345678u && ipc->adapterLuidHigh == -123 &&
        ipc->resourceGen == 7 && ipc->width == 1920 && ipc->height == 1080 && ipc->frameSeq == kSequence &&
        ipc->slotIndex == 2 && ipc->flags == (ovl::OVL_FLAG_HDR_PQ | ovl::OVL_FLAG_HAS_MV) &&
        ipc->mvScaleX == -2.0f && ipc->frameTimeMs == 41.0f &&
        std::strcmp(ipc->statusText, "x86 named-object publication") == 0 &&
        InterlockedCompareExchange(reinterpret_cast<volatile long*>(&ipc->reserved0), 0, 0) == before;
    if (valid)
    {
        ipc->presenterPid = GetCurrentProcessId();
        InterlockedExchange64(&ipc->presenterAliveTick, kAck);
        InterlockedExchange64(&ipc->presenterFrames, kSequence);
    }
    UnmapViewOfFile(ipc); CloseHandle(event); CloseHandle(map);
    return valid ? 0 : 12;
}
int Produce(const wchar_t* consumer)
{
    const uint32_t pid = GetCurrentProcessId();
    HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        sizeof(ovl::IntelNrOverlayIpc), ovl::MakeIpcName(pid).c_str());
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, ovl::MakeEventName(pid).c_str());
    if (!map || !event) return 20;
    auto* ipc = static_cast<ovl::IntelNrOverlayIpc*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(ovl::IntelNrOverlayIpc)));
    if (!ipc) return 21;
    std::memset(ipc, 0, sizeof(*ipc));
    InterlockedIncrement(reinterpret_cast<volatile long*>(&ipc->reserved0));
    ipc->magic = ovl::kOverlayIpcMagic; ipc->version = 3; ipc->gamePid = pid;
    ipc->gameHwnd = 0x12345678u; ipc->adapterLuidHigh = -123;
    ipc->resourceGen = 7; ipc->width = 1920; ipc->height = 1080; ipc->slotIndex = 2;
    ipc->flags = ovl::OVL_FLAG_HDR_PQ | ovl::OVL_FLAG_HAS_MV;
    ipc->mvScaleX = -2.0f; ipc->frameTimeMs = 41.0f;
    std::strcpy(ipc->statusText, "x86 named-object publication");
    InterlockedExchange64(&ipc->frameSeq, kSequence);
    InterlockedIncrement(reinterpret_cast<volatile long*>(&ipc->reserved0));
    std::wstring command = L"\"" + std::wstring(consumer) + L"\" --consume " + std::to_wstring(pid);
    STARTUPINFOW si{}; si.cb = sizeof(si); PROCESS_INFORMATION pi{};
    if (!CreateProcessW(consumer, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return 22;
    CloseHandle(pi.hThread); SetEvent(event);
    const DWORD wait = WaitForSingleObject(pi.hProcess, 5000);
    DWORD exitCode = 1; GetExitCodeProcess(pi.hProcess, &exitCode); CloseHandle(pi.hProcess);
    const bool passed = wait == WAIT_OBJECT_0 && exitCode == 0 && ipc->presenterPid != 0 &&
        ipc->presenterAliveTick == kAck && ipc->presenterFrames == kSequence;
    UnmapViewOfFile(ipc); CloseHandle(event); CloseHandle(map);
    std::printf("x86 producer -> x64 consumer: %s (consumer rc=%lu)\n", passed ? "PASS" : "FAIL", exitCode);
    return passed ? 0 : 23;
}
int wmain(int argc, wchar_t** argv)
{
    if (argc == 3 && std::wcscmp(argv[1], L"--consume") == 0) return Consume(std::wcstoul(argv[2], nullptr, 10));
    if (argc == 3 && std::wcscmp(argv[1], L"--produce") == 0) return Produce(argv[2]);
    std::printf("arch=%u sizeof=%u align=%u frameSeq=%u menuTick=%u aliveTick=%u statusText=%u\n",
        unsigned(sizeof(void*) * 8), unsigned(sizeof(ovl::IntelNrOverlayIpc)), unsigned(alignof(ovl::IntelNrOverlayIpc)),
        unsigned(offsetof(ovl::IntelNrOverlayIpc, frameSeq)), unsigned(offsetof(ovl::IntelNrOverlayIpc, reshadeMenuTick)),
        unsigned(offsetof(ovl::IntelNrOverlayIpc, presenterAliveTick)), unsigned(offsetof(ovl::IntelNrOverlayIpc, statusText)));
    return 0;
}

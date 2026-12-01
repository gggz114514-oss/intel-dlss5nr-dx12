#pragma once

#include <cstdint>
#include <cstddef>
#include <type_traits>
#include <cstdio>
#include <cwchar>
#include <string>

namespace ovl
{
constexpr uint32_t kOverlayIpcMagic = 0x4F564C31u; // "OVL1"
constexpr uint32_t kOverlayIpcVersion = 3u;
constexpr uint32_t kOverlaySlots = 3u;

enum OverlayFlags : uint32_t
{
    OVL_FLAG_NONE = 0u,
    OVL_FLAG_ENABLE_OVERLAY = 1u << 0,
    OVL_FLAG_ENABLE_NR = 1u << 1,
    OVL_FLAG_ENABLE_FG = 1u << 2,
    OVL_FLAG_DEPTH_INVERTED = 1u << 3,
    OVL_FLAG_HAS_MV = 1u << 4,
    OVL_FLAG_HAS_DEPTH = 1u << 5,
    OVL_FLAG_FLAT_DEPTH = 1u << 6,
    OVL_FLAG_HDR_PQ = 1u << 7,
    OVL_FLAG_HDR_SCRGB = 1u << 8,
    OVL_FLAG_RESET_HISTORY = 1u << 9,
    OVL_FLAG_FLIP_MV_X = 1u << 10,
    OVL_FLAG_FLIP_MV_Y = 1u << 11,
    OVL_FLAG_SYNC_BACKPRESSURE = 1u << 12,
    OVL_FLAG_SPLIT_COMPARE = 1u << 13,
    OVL_FLAG_ENABLE_STABILIZER = 1u << 14,
    OVL_FLAG_ENABLE_HUD = 1u << 15,
    OVL_FLAG_HAS_PRE_UI = 1u << 16,
    OVL_FLAG_HAS_UI_MASK = 1u << 17,
    OVL_FLAG_RE_NATIVE = 1u << 18,
    OVL_FLAG_RE_VIA_RESHADE = 1u << 19,
};

#pragma pack(push, 8)
struct alignas(8) IntelNrOverlayIpc
{
    uint32_t magic;
    uint32_t version;
    uint32_t gamePid;
    uint32_t reserved0; // publication counter: odd while producer writes frame metadata
    uint64_t gameHwnd;
    uint32_t adapterLuidLow;
    int32_t adapterLuidHigh;
    volatile int32_t shutdownRequested;

    uint32_t resourceGen;
    uint32_t width;
    uint32_t height;
    uint32_t dxgiFormat;

    float jitterX; // RE native producer; occupies the original v3 padding
    volatile int64_t frameSeq;
    uint32_t slotIndex;
    uint32_t flags;
    float frameTimeMs;
    float mvScaleX;
    float mvScaleY;

    uint32_t nrModel;          // 0 = Full, 1 = Small
    uint32_t nrInputHeight;    // 0 = native, else 360/480/540/720
    uint32_t nrStyle;          // 0/1/2
    float nrIntensity;         // default 2.0f
    float nrTone;              // default 1.0f
    float nrDisplayStrength;   // default 1.0f
    uint32_t fgInterpCount;    // 1 = 2X, 2 = 3X, 3 = 4X
    uint32_t reserved1; // Presenter backpressure: 0 = feeder default, 1 = off, 2 = on.
    float nrExtrapolation;
    float nrShadowFloor;
    float stabAlpha;
    float stabThreshold;

    float jitterY; // RE native producer; keeps the v3 layout
    volatile int64_t reshadeMenuTick;

    // Consumer telemetry. Resource handles are named NT objects;
    // no process-local handles, pointers or size_t values occur in this wire struct.
    uint32_t presenterPid;
    uint32_t nrActive;
    volatile int64_t presenterAliveTick;
    volatile int64_t presenterFrames;
    volatile int64_t nrFrames;
    volatile int64_t fgFrames;
    uint32_t fgActive;
    uint32_t overlayVisible;
    int32_t lastNrRc;
    int32_t lastFgResult;
    uint32_t maxFgInterp;
    uint32_t reserved2; // Presenter optical flow mode + 1, or 0 for an older/unseeded presenter.
    float nrMeanDiff;
    float nrMaxDiff;
    float baseFps;
    float outFps;
    float baseFrameMs;
    float outFrameMs;
    char statusText[256];
};
#pragma pack(pop)
static_assert(sizeof(IntelNrOverlayIpc) == 488);
static_assert(alignof(IntelNrOverlayIpc) == 8);
static_assert(offsetof(IntelNrOverlayIpc, gameHwnd) == 16);
static_assert(offsetof(IntelNrOverlayIpc, frameSeq) == 56);
static_assert(offsetof(IntelNrOverlayIpc, reshadeMenuTick) == 136);
static_assert(offsetof(IntelNrOverlayIpc, presenterAliveTick) == 152);
static_assert(offsetof(IntelNrOverlayIpc, statusText) == 232);
static_assert(std::is_standard_layout_v<IntelNrOverlayIpc>);

inline std::wstring MakeIpcName(uint32_t pid)
{
    wchar_t buf[128] {};
    std::swprintf(buf, 128, L"Local\\IntelNR_Ovl_IPC_%u", pid);
    return buf;
}

inline std::wstring MakeEventName(uint32_t pid)
{
    wchar_t buf[128] {};
    std::swprintf(buf, 128, L"Local\\IntelNR_Ovl_Evt_%u", pid);
    return buf;
}

inline std::wstring MakeFenceName(uint32_t pid, uint32_t gen, bool isPresenterDone)
{
    wchar_t buf[128] {};
    std::swprintf(buf, 128, L"Local\\IntelNR_Ovl_%s_%u_%u",
                  isPresenterDone ? L"PresFence" : L"GameFence", pid, gen);
    return buf;
}

inline std::wstring MakeTexName(uint32_t pid, uint32_t gen, const wchar_t* kind, uint32_t slot)
{
    wchar_t buf[128] {};
    std::swprintf(buf, 128, L"Local\\IntelNR_Ovl_%s_%u_%u_%u", kind, pid, gen, slot);
    return buf;
}
} // namespace ovl


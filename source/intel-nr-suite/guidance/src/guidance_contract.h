#pragma once
#include <cstdint>

namespace optihost::guidance
{
// FrameGuidanceService's cache and coherence checks, reduced to the metadata
// present in the host's in-process Frame contract. All surfaces use full extent.
struct Identity
{
    uint64_t frameId = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    const void* color = nullptr;
    bool operator==(const Identity&) const = default;
};

inline bool IsCoherent(const Identity& produced, const Identity& requested)
{
    return produced.frameId && produced.width && produced.height && produced.color &&
           produced == requested;
}

// FidelityFX SDK 2.3.0 ffx_frameinterpolation_callbacks_hlsl.h HasSceneChanged:
// slot 1 contains the last four scene-change bits, not a float threshold.
inline bool SceneChanged(uint32_t historyBits)
{
    return (historyBits & 0xfu) != 0;
}
}

#pragma once

// ABI copied from the public OBS bridge worktree.  The bridge module remains
// untouched: this receiver only consumes the documented control handshake,
// D3D11 NT handles, keyed-mutex slots and the small metadata mapping.
#include <windows.h>
#include <cstdint>

namespace xess_obs_bridge {

constexpr uint32_t kHelloMagic = 0x52424f58;   // XOBR
constexpr uint32_t kWelcomeMagic = 0x57424f58; // XOBW
constexpr uint32_t kMetadataMagic = 0x4d424f58; // XOBM
constexpr uint32_t kProtocolVersion = 1;
constexpr size_t kNameChars = 128;
constexpr uint32_t kRingSlots = 2;

#pragma pack(push, 1)
struct Hello {
    uint32_t magic;
    uint32_t version;
    uint32_t receiver_pid;
    uint32_t reserved;
};

struct Welcome {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t dxgi_format;
    uint32_t ring_slots;
    LUID adapter_luid;
    uint64_t shared_handle[kRingSlots];
    wchar_t metadata_name[kNameChars];
    wchar_t frame_event_name[kNameChars];
};

struct Metadata {
    uint32_t magic;
    uint32_t version;
    uint32_t width;
    uint32_t height;
    uint32_t dxgi_format;
    uint32_t reserved;
    volatile LONG64 sequence;
    volatile LONG64 generation;
    volatile LONG slot;
    uint64_t qpc_timestamp;
    uint64_t source_tick;
    volatile LONG64 published_frames;
    volatile LONG64 dropped_frames;
};
#pragma pack(pop)

static_assert(sizeof(LUID) == 8, "Windows LUID ABI changed");
static_assert(sizeof(Hello) == 16, "OBS bridge Hello ABI changed");
static_assert(sizeof(Welcome) == 560, "OBS bridge Welcome ABI changed");
static_assert(sizeof(Metadata) == 76, "OBS bridge Metadata ABI changed");

} // namespace xess_obs_bridge

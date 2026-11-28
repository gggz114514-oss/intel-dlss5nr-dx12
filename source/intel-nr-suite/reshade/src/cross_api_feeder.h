#pragma once
#include "ipc_protocol.h"
#include <reshade.hpp>

namespace cross_feed
{
struct Guides
{
    reshade::api::resource motion{0};
    reshade::api::resource depth{0};
    reshade::api::resource preUi{0};
    reshade::api::resource mask{0};
    bool flatDepth = false;
};
struct Published
{
    uint32_t slot = 0;
    bool motion = false;
    bool depth = false;
    bool preUi = false;
    bool mask = false;
};
// Captures exactly one source-sized bundle; metadata is published by the caller.
bool Publish(reshade::api::effect_runtime*, const Guides&, ovl::IntelNrOverlayIpc*,
             uint32_t& generation, uint64_t sequence, Published&);
void Shutdown();
bool InstallVulkanWatch();
void UninstallVulkanWatch();
}

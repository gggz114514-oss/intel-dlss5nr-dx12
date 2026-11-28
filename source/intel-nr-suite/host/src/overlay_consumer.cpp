#include "overlay_consumer.h"
#include <cstring>

namespace optihost
{
namespace
{
int64_t Read64(volatile int64_t& value)
{
    return InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(&value), 0, 0);
}
uint32_t Read32(const uint32_t& value)
{
    return uint32_t(InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(
        const_cast<uint32_t*>(&value)), 0, 0));
}
}

bool OverlayConsumer::Open(uint32_t pid)
{
    pid_ = pid;
    mapping_ = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, ovl::MakeIpcName(pid).c_str());
    if (!mapping_) return false;
    ipc_ = static_cast<ovl::IntelNrOverlayIpc*>(MapViewOfFile(mapping_, FILE_MAP_ALL_ACCESS,
                                                           0, 0, sizeof(*ipc_)));
    if (!ipc_ || ipc_->magic != ovl::kOverlayIpcMagic || ipc_->version != ovl::kOverlayIpcVersion)
    {
        Close(); return false;
    }
    event_ = OpenEventW(SYNCHRONIZE, FALSE, ovl::MakeEventName(pid).c_str());
    if (!event_) { Close(); return false; }
    ipc_->presenterPid = GetCurrentProcessId();
    std::snprintf(ipc_->statusText, sizeof(ipc_->statusText),
                  "OptiHost connected; NR/upscaler/FG use OptiScaler Insert menu");
    Touch(false);
    return true;
}

bool OverlayConsumer::OpenNamed(ID3D12Device* device, const std::wstring& name, REFIID iid, void** out)
{
    HANDLE handle = nullptr;
    if (FAILED(device->OpenSharedHandleByName(name.c_str(), GENERIC_ALL, &handle))) return false;
    const auto hr = device->OpenSharedHandle(handle, iid, out);
    CloseHandle(handle);
    return SUCCEEDED(hr);
}

bool OverlayConsumer::OpenResources(ID3D12Device* device, uint32_t generation)
{
    ready_.Reset(); consumed_.Reset();
    for (uint32_t i = 0; i < ovl::kOverlaySlots; ++i)
    {
        color_[i].Reset(); motion_[i].Reset(); depth_[i].Reset();
        preUi_[i].Reset(); mask_[i].Reset();
        if (!OpenNamed(device, ovl::MakeTexName(pid_, generation, L"Color", i), IID_PPV_ARGS(&color_[i]))) return false;
        // Optional guidance can be absent; StandardDispatch supplies zero MV and depth 0.5.
        OpenNamed(device, ovl::MakeTexName(pid_, generation, L"Mv", i), IID_PPV_ARGS(&motion_[i]));
        OpenNamed(device, ovl::MakeTexName(pid_, generation, L"Depth", i), IID_PPV_ARGS(&depth_[i]));
        OpenNamed(device, ovl::MakeTexName(pid_, generation, L"PreUi", i), IID_PPV_ARGS(&preUi_[i]));
        OpenNamed(device, ovl::MakeTexName(pid_, generation, L"Mask", i), IID_PPV_ARGS(&mask_[i]));
    }
    if (!OpenNamed(device, ovl::MakeFenceName(pid_, generation, false), IID_PPV_ARGS(&ready_)) ||
        !OpenNamed(device, ovl::MakeFenceName(pid_, generation, true), IID_PPV_ARGS(&consumed_))) return false;
    generation_ = generation;
    return true;
}

bool OverlayConsumer::Acquire(ID3D12Device* device, CapturedFrame& captured, const std::function<void()>& drain)
{
    if (!ipc_) return false;
    // reserved0 is the v3 publication counter. Read only a stable even metadata
    // publication, including frameSeq, resourceGen, slot and guidance flags.
    const auto before = Read32(ipc_->reserved0);
    if (before & 1u) return false;
    const uint64_t seq = uint64_t(Read64(ipc_->frameSeq));
    if (seq == 0 || seq == lastFrame_) return false;
    const uint32_t generation = ipc_->resourceGen, slot = ipc_->slotIndex, flags = ipc_->flags;
    Frame frame{};
    frame.frameId = seq;
    frame.width = ipc_->width; frame.height = ipc_->height;
    frame.colorFormat = DXGI_FORMAT(ipc_->dxgiFormat);
    frame.frameTimeMs = ipc_->frameTimeMs;
    frame.motionScaleX = ipc_->mvScaleX;
    frame.motionScaleY = ipc_->mvScaleY;
    frame.reset = lastFrame_ == 0 || generation != generation_ || (flags & ovl::OVL_FLAG_RESET_HISTORY) != 0;
    frame.depthInverted = (flags & ovl::OVL_FLAG_DEPTH_INVERTED) != 0;
    frame.hdrPq = (flags & ovl::OVL_FLAG_HDR_PQ) != 0;
    frame.hdrScRgb = (flags & ovl::OVL_FLAG_HDR_SCRGB) != 0;
    MemoryBarrier();
    if (Read32(ipc_->reserved0) != before || uint64_t(Read64(ipc_->frameSeq)) != seq ||
        slot >= ovl::kOverlaySlots || slot != (seq - 1) % ovl::kOverlaySlots || !generation) return false;
    if (generation != generation_)
    {
        drain(); // generation can change after the host's event/metadata check
        if (!OpenResources(device, generation)) return false;
    }
    frame.color = color_[slot].Get();
    frame.motionVectors = (flags & ovl::OVL_FLAG_HAS_MV) ? motion_[slot].Get() : nullptr;
    frame.depth = (flags & ovl::OVL_FLAG_HAS_DEPTH) ? depth_[slot].Get() : nullptr;
    frame.preUi = (flags & ovl::OVL_FLAG_HAS_PRE_UI) ? preUi_[slot].Get() : nullptr;
    frame.uiMask = (flags & ovl::OVL_FLAG_HAS_UI_MASK) ? mask_[slot].Get() : nullptr;
    captured = { frame, ready_.Get(), seq, consumed_.Get(), seq };
    lastFrame_ = seq;
    return true;
}

void OverlayConsumer::Touch(bool visible)
{
    if (!ipc_) return;
    InterlockedExchange64(reinterpret_cast<volatile LONG64*>(&ipc_->presenterAliveTick), LONG64(GetTickCount64()));
    ipc_->overlayVisible = visible ? 1u : 0u;
}

void OverlayConsumer::Submitted()
{
    if (ipc_) InterlockedIncrement64(reinterpret_cast<volatile LONG64*>(&ipc_->presenterFrames));
}

void OverlayConsumer::Close()
{
    if (ipc_)
    {
        ipc_->presenterPid = 0;
        ipc_->overlayVisible = 0;
        UnmapViewOfFile(ipc_); ipc_ = nullptr;
    }
    for (auto& r : color_) r.Reset();
    for (auto& r : motion_) r.Reset();
    for (auto& r : depth_) r.Reset();
    for (auto& r : preUi_) r.Reset();
    for (auto& r : mask_) r.Reset();
    ready_.Reset(); consumed_.Reset();
    if (event_) CloseHandle(event_);
    if (mapping_) CloseHandle(mapping_);
    event_ = mapping_ = nullptr;
}
}

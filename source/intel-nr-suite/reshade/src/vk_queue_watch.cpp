#include <windows.h>
#include "vk_queue_watch.h"
#include <MinHook.h>
#include <mutex>
#include <vector>

// Adapted from DLSSNR-AMD-main nr_pe_vkdevice.cpp.
// Copyright (c) 2026 mochizuki0323. MIT license: ../licenses/DLSSNR-AMD-MIT.txt.

namespace cross_feed
{
namespace
{
struct QueueInfo { VkQueue queue; VkDevice device; uint32_t family; };
struct DeviceInfo { VkDevice device; VkPhysicalDevice physical; };
std::mutex watchMutex;
std::vector<QueueInfo> queues;
std::vector<DeviceInfo> devices;
std::vector<void*> hookTargets;
PFN_vkCreateDevice createDevice;
PFN_vkGetDeviceQueue getQueue;
PFN_vkGetDeviceQueue2 getQueue2;

VkResult VKAPI_PTR WatchCreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                                     const VkAllocationCallbacks* allocator, VkDevice* out)
{
    const VkResult result = createDevice(physical, info, allocator, out);
    if (result == VK_SUCCESS && out && *out)
    {
        std::lock_guard guard(watchMutex);
        devices.push_back({*out, physical});
    }
    return result;
}
void Remember(VkDevice device, VkQueue queue, uint32_t family)
{
    if (!queue) return;
    std::lock_guard guard(watchMutex);
    for (const auto& q : queues) if (q.queue == queue) return;
    queues.push_back({queue, device, family});
}
void VKAPI_PTR WatchGetQueue(VkDevice device, uint32_t family, uint32_t index, VkQueue* out)
{
    getQueue(device, family, index, out);
    if (out) Remember(device, *out, family);
}
void VKAPI_PTR WatchGetQueue2(VkDevice device, const VkDeviceQueueInfo2* info, VkQueue* out)
{
    getQueue2(device, info, out);
    if (out && info) Remember(device, *out, info->queueFamilyIndex);
}
}

bool InstallVulkanWatch()
{
    HMODULE module = GetModuleHandleW(L"vulkan-1.dll");
    if (!module) return false;
    const MH_STATUS init = MH_Initialize();
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) return false;
    const struct { const char* name; void* hook; void** original; } entries[] = {
        {"vkCreateDevice", reinterpret_cast<void*>(WatchCreateDevice), reinterpret_cast<void**>(&createDevice)},
        {"vkGetDeviceQueue", reinterpret_cast<void*>(WatchGetQueue), reinterpret_cast<void**>(&getQueue)},
        {"vkGetDeviceQueue2", reinterpret_cast<void*>(WatchGetQueue2), reinterpret_cast<void**>(&getQueue2)}
    };
    for (const auto& e : entries)
    {
        void* target = reinterpret_cast<void*>(GetProcAddress(module, e.name));
        if (!target) continue;
        if (MH_CreateHook(target, e.hook, e.original) != MH_OK) continue;
        if (MH_EnableHook(target) == MH_OK) hookTargets.push_back(target);
        else MH_RemoveHook(target);
    }
    return hookTargets.size() >= 2;
}
void UninstallVulkanWatch()
{
    for (void* target : hookTargets) { MH_DisableHook(target); MH_RemoveHook(target); }
    hookTargets.clear();
    // ReShade/other addons may share MinHook's process-wide state: do not uninitialize it.
    std::lock_guard guard(watchMutex);
    queues.clear(); devices.clear();
}
bool VulkanQueueFamily(VkQueue queue, uint32_t& family, VkPhysicalDevice& physical)
{
    std::lock_guard guard(watchMutex);
    for (const auto& q : queues)
        if (q.queue == queue)
            for (const auto& d : devices)
                if (d.device == q.device) { family = q.family; physical = d.physical; return true; }
    return false;
}
}

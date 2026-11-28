#pragma once
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
namespace cross_feed
{
// Trimmed queue observation from nr_pe_vkdevice.cpp. No NR-device augmentation.
bool VulkanQueueFamily(VkQueue queue, uint32_t& family, VkPhysicalDevice& physical);
}

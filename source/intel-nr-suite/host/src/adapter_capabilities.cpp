#include "adapter_capabilities.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <ze_api.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <memory>
#include <vector>

namespace optihost
{
namespace
{
constexpr uint32_t intelVendor = 0x8086;

struct SystemLibrary
{
    HMODULE handle;
    explicit SystemLibrary(const wchar_t* name)
        : handle(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
    ~SystemLibrary() { if (handle) FreeLibrary(handle); }

    template<class Function>
    Function Get(const char* name) const
    {
        return handle ? std::bit_cast<Function>(GetProcAddress(handle, name)) : nullptr;
    }
};

bool ProbeLevelZero(LUID selected)
{
    const SystemLibrary loader(L"ze_loader.dll");
    const auto init = loader.Get<decltype(&zeInit)>("zeInit");
    const auto drivers = loader.Get<decltype(&zeDriverGet)>("zeDriverGet");
    const auto devices = loader.Get<decltype(&zeDeviceGet)>("zeDeviceGet");
    const auto properties = loader.Get<decltype(&zeDeviceGetProperties)>("zeDeviceGetProperties");
    if (!init || !drivers || !devices || !properties || init(ZE_INIT_FLAG_GPU_ONLY) != ZE_RESULT_SUCCESS)
        return false;

    uint32_t driverCount = 0;
    if (drivers(&driverCount, nullptr) != ZE_RESULT_SUCCESS || !driverCount)
        return false;
    std::vector<ze_driver_handle_t> driverList(driverCount);
    if (drivers(&driverCount, driverList.data()) != ZE_RESULT_SUCCESS)
        return false;

    for (uint32_t d = 0; d < driverCount; ++d)
    {
        uint32_t deviceCount = 0;
        if (devices(driverList[d], &deviceCount, nullptr) != ZE_RESULT_SUCCESS || !deviceCount)
            continue;
        std::vector<ze_device_handle_t> deviceList(deviceCount);
        if (devices(driverList[d], &deviceCount, deviceList.data()) != ZE_RESULT_SUCCESS)
            continue;
        for (uint32_t i = 0; i < deviceCount; ++i)
        {
            // Same identity check as the existing D3D12/Level Zero interop probe.
            ze_device_luid_ext_properties_t luid{ZE_STRUCTURE_TYPE_DEVICE_LUID_EXT_PROPERTIES};
            ze_device_properties_t props{ZE_STRUCTURE_TYPE_DEVICE_PROPERTIES, &luid};
            static_assert(sizeof(selected) == sizeof(luid.luid.id));
            if (properties(deviceList[i], &props) == ZE_RESULT_SUCCESS &&
                props.vendorId == intelVendor && props.type == ZE_DEVICE_TYPE_GPU &&
                luid.nodeMask && std::memcmp(&selected, luid.luid.id, sizeof(selected)) == 0)
                return true;
        }
    }
    return false;
}

bool ProbeVulkanCoopmat(LUID selected)
{
    const SystemLibrary loader(L"vulkan-1.dll");
    const auto get = loader.Get<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
    if (!get)
        return false;
    const auto create = std::bit_cast<PFN_vkCreateInstance>(get(nullptr, "vkCreateInstance"));
    if (!create)
        return false;

    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName = "OptiHost";
    application.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo options{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    options.pApplicationInfo = &application;
    VkInstance instance = VK_NULL_HANDLE;
    if (create(&options, nullptr, &instance) != VK_SUCCESS)
        return false;

    const auto destroy = std::bit_cast<PFN_vkDestroyInstance>(get(instance, "vkDestroyInstance"));
    if (!destroy)
        return false;
    const auto endInstance = [destroy](VkInstance handle) { destroy(handle, nullptr); };
    const std::unique_ptr<VkInstance_T, decltype(endInstance)> lifetime(instance, endInstance);

    const auto enumerate = std::bit_cast<PFN_vkEnumeratePhysicalDevices>(get(instance, "vkEnumeratePhysicalDevices"));
    const auto properties = std::bit_cast<PFN_vkGetPhysicalDeviceProperties2>(get(instance, "vkGetPhysicalDeviceProperties2"));
    const auto features = std::bit_cast<PFN_vkGetPhysicalDeviceFeatures2>(get(instance, "vkGetPhysicalDeviceFeatures2"));
    const auto extensions = std::bit_cast<PFN_vkEnumerateDeviceExtensionProperties>(get(instance, "vkEnumerateDeviceExtensionProperties"));
    const auto matrices = std::bit_cast<PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR>(
        get(instance, "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR"));
    if (!enumerate || !properties || !features || !extensions || !matrices)
        return false;

    uint32_t count = 0;
    if (enumerate(instance, &count, nullptr) != VK_SUCCESS || !count)
        return false;
    std::vector<VkPhysicalDevice> devices(count);
    if (enumerate(instance, &count, devices.data()) != VK_SUCCESS)
        return false;
    for (uint32_t i = 0; i < count; ++i)
    {
        VkPhysicalDeviceIDProperties luid{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &luid};
        properties(devices[i], &props);
        static_assert(sizeof(selected) == sizeof(luid.deviceLUID));
        if (props.properties.vendorID != intelVendor || !luid.deviceLUIDValid ||
            std::memcmp(&selected, luid.deviceLUID, sizeof(selected)) != 0)
            continue;

        uint32_t extensionCount = 0;
        if (extensions(devices[i], nullptr, &extensionCount, nullptr) != VK_SUCCESS || !extensionCount)
            return false;
        std::vector<VkExtensionProperties> available(extensionCount);
        if (extensions(devices[i], nullptr, &extensionCount, available.data()) != VK_SUCCESS ||
            std::none_of(available.begin(), available.begin() + extensionCount, [](const auto& ext) {
                return std::strcmp(ext.extensionName, VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME) == 0;
            }))
            return false;

        VkPhysicalDeviceCooperativeMatrixFeaturesKHR coop{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR};
        VkPhysicalDeviceFeatures2 featureInfo{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &coop};
        features(devices[i], &featureInfo);
        uint32_t configurations = 0;
        if (!coop.cooperativeMatrix || matrices(devices[i], &configurations, nullptr) != VK_SUCCESS || !configurations)
            return false;
        std::vector<VkCooperativeMatrixPropertiesKHR> supported(configurations,
            {VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR});
        return matrices(devices[i], &configurations, supported.data()) == VK_SUCCESS &&
            std::any_of(supported.begin(), supported.begin() + configurations, [](const auto& config) {
                return config.AType == VK_COMPONENT_TYPE_FLOAT16_KHR &&
                    config.BType == VK_COMPONENT_TYPE_FLOAT16_KHR &&
                    config.CType == VK_COMPONENT_TYPE_FLOAT32_KHR &&
                    config.ResultType == VK_COMPONENT_TYPE_FLOAT32_KHR;
            });
    }
    return false;
}
}

void LogIntelAdapterCapabilities(LUID adapterLuid, void (*log)(const char*, ...))
{
    log("Selected adapter: Level Zero matched by LUID=%s; Vulkan FP16/FP32 coopmat=%s",
        ProbeLevelZero(adapterLuid) ? "available" : "unavailable",
        ProbeVulkanCoopmat(adapterLuid) ? "available" : "unavailable");
}
}
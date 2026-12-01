#include "cross_api_feeder.h"
#include "vk_queue_watch.h"
#include <d3d10_1.h>
#include <d3d11_4.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>
#include <cstdio>
#include <cstring>

// Native DX11 NT ring operations are taken from the verified local DX11
// producer. Native DX10 uses the keyed-mutex bridge used by nr_pe_session.cpp.
namespace cross_feed
{
namespace
{
using Microsoft::WRL::ComPtr;
using namespace reshade::api;
constexpr unsigned kPlanes = 5;
constexpr const wchar_t* kKinds[kPlanes] = {L"Color", L"Mv", L"Depth", L"PreUi", L"Mask"};
struct Plane
{
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<IDXGIKeyedMutex> mutex;
    ComPtr<ID3D11RenderTargetView> rtv;
    HANDLE handle = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    bool initialized = false;
};
struct Slot { Plane planes[kPlanes]; uint64_t submitted = 0; };
struct Dx10Bridge
{
    ComPtr<ID3D10Texture2D> texture10;
    ComPtr<ID3D11Texture2D> texture11;
    ComPtr<IDXGIKeyedMutex> mutex10, mutex11;
};
struct VulkanFunctions
{
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkSemaphore game = VK_NULL_HANDLE, host = VK_NULL_HANDLE;
    PFN_vkCreateImage CreateImage = nullptr;
    PFN_vkDestroyImage DestroyImage = nullptr;
    PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
    PFN_vkGetMemoryWin32HandlePropertiesKHR GetMemoryWin32HandlePropertiesKHR = nullptr;
    PFN_vkAllocateMemory AllocateMemory = nullptr;
    PFN_vkFreeMemory FreeMemory = nullptr;
    PFN_vkBindImageMemory BindImageMemory = nullptr;
    PFN_vkCreateSemaphore CreateSemaphore = nullptr;
    PFN_vkDestroySemaphore DestroySemaphore = nullptr;
    PFN_vkImportSemaphoreWin32HandleKHR ImportSemaphoreWin32HandleKHR = nullptr;
    PFN_vkCmdPipelineBarrier CmdPipelineBarrier = nullptr;
    PFN_vkCmdCopyImage CmdCopyImage = nullptr;
    PFN_vkCmdClearColorImage CmdClearColorImage = nullptr;
    PFN_vkQueueSubmit QueueSubmit = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
};
struct State
{
    device* sourceDevice = nullptr;
    command_queue* sourceQueue = nullptr;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11Device5> dev5;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext4> context4;
    ComPtr<ID3D11Fence> gameFence, hostFence;
    HANDLE gameHandle = nullptr, hostHandle = nullptr, waitEvent = nullptr;
    Slot slots[ovl::kOverlaySlots];
    Dx10Bridge bridge[kPlanes];
    resource staging[kPlanes]{};
    uint32_t width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    bool gpuVulkan = false;
    bool ringReady = false;
    VulkanFunctions vk;
} state;

void Status(ovl::IntelNrOverlayIpc* ipc, const char* text)
{
    std::snprintf(ipc->statusText, sizeof(ipc->statusText), "%s", text);
}
bool WaitFence(ID3D11Fence* fence, uint64_t value, DWORD timeout)
{
    if (!value || fence->GetCompletedValue() >= value) return true;
    if (timeout == 0) return false;
    if (!state.waitEvent) state.waitEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!state.waitEvent) return false;
    ResetEvent(state.waitEvent);
    return SUCCEEDED(fence->SetEventOnCompletion(value, state.waitEvent)) &&
           WaitForSingleObject(state.waitEvent, timeout) == WAIT_OBJECT_0;
}
DXGI_FORMAT Normalize(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return format;
    }
}
VkFormat VkFormatFor(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_UNORM: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case DXGI_FORMAT_R11G11B10_FLOAT: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case DXGI_FORMAT_R16G16_FLOAT: return VK_FORMAT_R16G16_SFLOAT;
    case DXGI_FORMAT_R32_FLOAT: return VK_FORMAT_R32_SFLOAT;
    case DXGI_FORMAT_R8_UNORM: return VK_FORMAT_R8_UNORM;
    default: return VK_FORMAT_UNDEFINED;
    }
}
DXGI_FORMAT PlaneFormat(unsigned p)
{
    return p == 1 ? DXGI_FORMAT_R16G16_FLOAT : p == 2 ? DXGI_FORMAT_R32_FLOAT :
           p == 4 ? DXGI_FORMAT_R8_UNORM : state.format;
}
bool CreateNamedTexture(Plane& plane, unsigned p, const std::wstring& name)
{
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = state.width; desc.Height = state.height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = PlaneFormat(p); desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ComPtr<IDXGIResource1> resource1;
    return SUCCEEDED(state.dev->CreateTexture2D(&desc, nullptr, &plane.texture)) &&
           SUCCEEDED(plane.texture.As(&plane.mutex)) && SUCCEEDED(plane.texture.As(&resource1)) &&
           SUCCEEDED(resource1->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                                   name.c_str(), &plane.handle)) &&
           SUCCEEDED(state.dev->CreateRenderTargetView(plane.texture.Get(), nullptr, &plane.rtv));
}
bool CreateSameLuidDevice(device* source)
{
    LUID luid{};
    if (!source->get_property(device_properties::adapter_luid, &luid)) return false;
    // Use the source's DXGI factory for native DX10; Vulkan obtains System32 DXGI dynamically.
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    static const HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto createFactory = dxgi ? reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    if (!createFactory || FAILED(createFactory(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumAdapterByLuid(luid, IID_PPV_ARGS(&adapter)))) return false;
    using CreateDeviceFn = decltype(&D3D11CreateDevice);
    static const HMODULE d3d11 = LoadLibraryExW(L"d3d11.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto createDevice = d3d11 ? reinterpret_cast<CreateDeviceFn>(GetProcAddress(d3d11, "D3D11CreateDevice")) : nullptr;
    return createDevice && SUCCEEDED(createDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &state.dev, nullptr, &state.context));
}
void DestroyVulkanImports()
{
    auto& v = state.vk;
    for (auto& slot : state.slots)
        for (auto& p : slot.planes)
        {
            if (p.image && v.DestroyImage) v.DestroyImage(v.device, p.image, nullptr);
            if (p.memory && v.FreeMemory) v.FreeMemory(v.device, p.memory, nullptr);
            p.image = VK_NULL_HANDLE; p.memory = VK_NULL_HANDLE; p.initialized = false;
        }
    if (v.game && v.DestroySemaphore) v.DestroySemaphore(v.device, v.game, nullptr);
    if (v.host && v.DestroySemaphore) v.DestroySemaphore(v.device, v.host, nullptr);
    v = {}; state.gpuVulkan = false;
}
bool ImportSemaphore(HANDLE handle, VkSemaphore& semaphore)
{
    auto& v = state.vk;
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}; info.pNext = &type;
    if (v.CreateSemaphore(v.device, &info, nullptr, &semaphore) != VK_SUCCESS) return false;
    VkImportSemaphoreWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
    import.semaphore = semaphore; import.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
    import.handle = handle;
    return v.ImportSemaphoreWin32HandleKHR(v.device, &import) == VK_SUCCESS;
}
bool ImportVulkanPlane(Plane& p, unsigned index)
{
    auto& v = state.vk;
    VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO}; info.pNext = &external;
    info.imageType = VK_IMAGE_TYPE_2D; info.format = VkFormatFor(PlaneFormat(index));
    info.extent = {state.width, state.height, 1}; info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT; info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE; info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (v.CreateImage(v.device, &info, nullptr, &p.image) != VK_SUCCESS) return false;
    VkMemoryRequirements req{}; v.GetImageMemoryRequirements(v.device, p.image, &req);
    VkMemoryWin32HandlePropertiesKHR props{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
    if (v.GetMemoryWin32HandlePropertiesKHR(v.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT,
                                            p.handle, &props) != VK_SUCCESS) return false;
    VkPhysicalDeviceMemoryProperties memoryProps{};
    v.GetPhysicalDeviceMemoryProperties(v.physical, &memoryProps);
    const uint32_t bits = req.memoryTypeBits & props.memoryTypeBits;
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < memoryProps.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memoryProps.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
        { type = i; break; }
    if (type == UINT32_MAX) return false;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO}; dedicated.image = p.image;
    VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
    import.pNext = &dedicated; import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
    import.handle = p.handle;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.pNext = &import; allocate.allocationSize = req.size; allocate.memoryTypeIndex = type;
    return v.AllocateMemory(v.device, &allocate, nullptr, &p.memory) == VK_SUCCESS &&
           v.BindImageMemory(v.device, p.image, p.memory, 0) == VK_SUCCESS;
}
bool InitializeVulkan()
{
    auto& v = state.vk;
    v.device = reinterpret_cast<VkDevice>(static_cast<uintptr_t>(state.sourceDevice->get_native()));
    v.queue = reinterpret_cast<VkQueue>(static_cast<uintptr_t>(state.sourceQueue->get_native()));
    if (!VulkanQueueFamily(v.queue, v.family, v.physical)) return false;
    HMODULE loader = GetModuleHandleW(L"vulkan-1.dll");
    const auto gpa = loader ? reinterpret_cast<PFN_vkGetDeviceProcAddr>(GetProcAddress(loader, "vkGetDeviceProcAddr")) : nullptr;
    if (!gpa) return false;
#define VK_LOAD(name) v.name = reinterpret_cast<PFN_vk##name>(gpa(v.device, "vk" #name)); if (!v.name) return false
    VK_LOAD(CreateImage); VK_LOAD(DestroyImage); VK_LOAD(GetImageMemoryRequirements);
    VK_LOAD(GetMemoryWin32HandlePropertiesKHR); VK_LOAD(AllocateMemory); VK_LOAD(FreeMemory); VK_LOAD(BindImageMemory);
    VK_LOAD(CreateSemaphore); VK_LOAD(DestroySemaphore); VK_LOAD(ImportSemaphoreWin32HandleKHR);
    VK_LOAD(CmdPipelineBarrier); VK_LOAD(CmdCopyImage); VK_LOAD(CmdClearColorImage); VK_LOAD(QueueSubmit);
#undef VK_LOAD
    v.GetPhysicalDeviceMemoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
        GetProcAddress(loader, "vkGetPhysicalDeviceMemoryProperties"));
    if (!v.GetPhysicalDeviceMemoryProperties || !ImportSemaphore(state.gameHandle, v.game) ||
        !ImportSemaphore(state.hostHandle, v.host)) return false;
    for (auto& slot : state.slots)
        for (unsigned p = 0; p < kPlanes; ++p)
            if (!ImportVulkanPlane(slot.planes[p], p)) return false;
    return true;
}
void DropRing()
{
    state.ringReady = false;
    if (state.sourceQueue) state.sourceQueue->wait_idle();
    if (state.gameFence)
        for (const auto& slot : state.slots) WaitFence(state.gameFence.Get(), slot.submitted, 1000);
    DestroyVulkanImports();
    for (auto& slot : state.slots)
    {
        for (auto& plane : slot.planes)
        {
            if (plane.handle) CloseHandle(plane.handle);
            plane = {};
        }
        slot.submitted = 0;
    }
    if (state.sourceDevice)
        for (auto& s : state.staging) { if (s.handle) state.sourceDevice->destroy_resource(s); s = {0}; }
    for (auto& bridge : state.bridge) bridge = {};
    if (state.gameHandle) CloseHandle(state.gameHandle);
    if (state.hostHandle) CloseHandle(state.hostHandle);
    state.gameHandle = state.hostHandle = nullptr;
    state.gameFence.Reset(); state.hostFence.Reset();
    state.width = state.height = 0;
}
bool EnsureRing(effect_runtime* runtime, ovl::IntelNrOverlayIpc* ipc, uint32_t& generation)
{
    auto* source = runtime->get_device();
    const auto desc = source->get_resource_desc(runtime->get_current_back_buffer());
    const auto format = Normalize(static_cast<DXGI_FORMAT>(desc.texture.format));
    if (!desc.texture.width || !desc.texture.height || desc.texture.samples != 1 || VkFormatFor(format) == VK_FORMAT_UNDEFINED)
        return false;
    if (source == state.sourceDevice && state.width == desc.texture.width && state.height == desc.texture.height &&
        state.format == format) return state.ringReady;
    DropRing();
    state.dev.Reset(); state.dev5.Reset(); state.context.Reset(); state.context4.Reset();
    state.sourceDevice = source; state.sourceQueue = runtime->get_command_queue();
    state.width = desc.texture.width; state.height = desc.texture.height; state.format = format;
    const auto api = source->get_api();
    if (api == device_api::d3d11 || api == device_api::d3d10)
    {
        auto* native = reinterpret_cast<IUnknown*>(static_cast<uintptr_t>(source->get_native()));
        native->QueryInterface(IID_PPV_ARGS(&state.dev));
        if (state.dev) state.dev->GetImmediateContext(&state.context);
    }
    if (!state.dev && !CreateSameLuidDevice(source)) return false;
    if (FAILED(state.dev.As(&state.dev5)) || FAILED(state.context.As(&state.context4)) ||
        FAILED(state.dev5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&state.gameFence))) ||
        FAILED(state.dev5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&state.hostFence)))) return false;
    const uint32_t pid = GetCurrentProcessId(), gen = ++generation;
    if (FAILED(state.gameFence->CreateSharedHandle(nullptr, GENERIC_ALL, ovl::MakeFenceName(pid, gen, false).c_str(), &state.gameHandle)) ||
        FAILED(state.hostFence->CreateSharedHandle(nullptr, GENERIC_ALL, ovl::MakeFenceName(pid, gen, true).c_str(), &state.hostHandle))) return false;
    for (uint32_t s = 0; s < ovl::kOverlaySlots; ++s)
        for (unsigned p = 0; p < kPlanes; ++p)
            if (!CreateNamedTexture(state.slots[s].planes[p], p, ovl::MakeTexName(pid, gen, kKinds[p], s))) return false;
    if (api == device_api::vulkan)
    {
        state.gpuVulkan = InitializeVulkan();
        if (!state.gpuVulkan) { DestroyVulkanImports(); Status(ipc, "Vulkan Win32 external sharing unavailable; CPU transfer active"); }
    }
    InterlockedIncrement(reinterpret_cast<volatile long*>(&ipc->reserved0));
    ipc->width = state.width; ipc->height = state.height; ipc->dxgiFormat = state.format;
    ipc->resourceGen = gen;
    InterlockedExchange64(&ipc->frameSeq, 0);
    InterlockedIncrement(reinterpret_cast<volatile long*>(&ipc->reserved0));
    state.ringReady = true;
    return true;
}
bool Compatible(device* dev, resource source, unsigned p)
{
    if (!source.handle) return false;
    const auto desc = dev->get_resource_desc(source);
    return desc.texture.width == state.width && desc.texture.height == state.height &&
           desc.texture.samples == 1 && Normalize(static_cast<DXGI_FORMAT>(desc.texture.format)) == PlaneFormat(p);
}
bool CopyDx10(ID3D10Device* dev10, resource source, unsigned plane, ID3D11Texture2D* output)
{
    auto& bridge = state.bridge[plane];
    if (!bridge.texture10)
    {
        D3D10_TEXTURE2D_DESC desc{};
        desc.Width = state.width; desc.Height = state.height; desc.MipLevels = desc.ArraySize = 1;
        desc.Format = PlaneFormat(plane); desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D10_BIND_SHADER_RESOURCE | D3D10_BIND_RENDER_TARGET;
        desc.MiscFlags = D3D10_RESOURCE_MISC_SHARED_KEYEDMUTEX;
        ComPtr<IDXGIResource> resource1; HANDLE shared = nullptr;
        if (FAILED(dev10->CreateTexture2D(&desc, nullptr, &bridge.texture10)) ||
            FAILED(bridge.texture10.As(&resource1)) || FAILED(resource1->GetSharedHandle(&shared)) ||
            FAILED(state.dev->OpenSharedResource(shared, IID_PPV_ARGS(&bridge.texture11))) ||
            FAILED(bridge.texture10.As(&bridge.mutex10)) || FAILED(bridge.texture11.As(&bridge.mutex11))) return false;
        // Legacy DX10 bridge handle is process-local only and never transmitted.
    }
    if (bridge.mutex10->AcquireSync(0, 1) != S_OK) return false;
    dev10->CopyResource(bridge.texture10.Get(), reinterpret_cast<ID3D10Resource*>(static_cast<uintptr_t>(source.handle)));
    bridge.mutex10->ReleaseSync(1); dev10->Flush();
    if (bridge.mutex11->AcquireSync(1, 1000) != S_OK) return false;
    state.context->CopyResource(output, bridge.texture11.Get());
    bridge.mutex11->ReleaseSync(0); state.context->Flush();
    return true;
}
bool CpuCopy(effect_runtime* runtime, resource source, unsigned p, ID3D11Texture2D* output)
{
    auto* dev = runtime->get_device(); auto* queue = runtime->get_command_queue();
    if (!state.staging[p].handle)
    {
        resource_desc desc = dev->get_resource_desc(source);
        desc.heap = memory_heap::gpu_to_cpu; desc.usage = resource_usage::copy_dest; desc.flags = resource_flags::none;
        if (!dev->create_resource(desc, nullptr, resource_usage::copy_dest, &state.staging[p])) return false;
    }
    auto* list = queue->get_immediate_command_list();
    const auto before = p == 0 ? resource_usage::render_target : resource_usage::shader_resource;
    list->barrier(source, before, resource_usage::copy_source);
    list->copy_resource(source, state.staging[p]);
    list->barrier(source, resource_usage::copy_source, before);
    queue->flush_immediate_command_list(); queue->wait_idle();
    subresource_data data{};
    if (!dev->map_texture_region(state.staging[p], 0, nullptr, map_access::read_only, &data)) return false;
    state.context->UpdateSubresource(output, 0, nullptr, data.data, data.row_pitch, data.slice_pitch);
    dev->unmap_texture_region(state.staging[p], 0);
    return true;
}
bool WriteD3D11Plane(effect_runtime* runtime, resource source, unsigned p, Plane& plane)
{
    if (!source.handle)
    {
        const float clear[4] = {p == 2 ? 0.5f : 0.0f, 0, 0, 0};
        state.context->ClearRenderTargetView(plane.rtv.Get(), clear);
        return true;
    }
    auto* dev = runtime->get_device();
    if (dev->get_api() == device_api::vulkan)
        return CpuCopy(runtime, source, p, plane.texture.Get());

    auto* native = reinterpret_cast<IUnknown*>(static_cast<uintptr_t>(source.handle));
    ComPtr<ID3D11Resource> source11;
    if (SUCCEEDED(native->QueryInterface(IID_PPV_ARGS(&source11))))
    {
        state.context->CopyResource(plane.texture.Get(), source11.Get());
        return true;
    }
    auto* dev10 = reinterpret_cast<ID3D10Device*>(static_cast<uintptr_t>(dev->get_native()));
    return CopyDx10(dev10, source, p, plane.texture.Get());
}
void ExternalBarrier(VkCommandBuffer list, Plane& plane, bool acquire)
{
    auto& v = state.vk;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = plane.image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier.oldLayout = acquire ? (plane.initialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED) : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = acquire ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_GENERAL;
    barrier.srcQueueFamilyIndex = acquire ? VK_QUEUE_FAMILY_EXTERNAL : v.family;
    barrier.dstQueueFamilyIndex = acquire ? v.family : VK_QUEUE_FAMILY_EXTERNAL;
    barrier.srcAccessMask = acquire ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = acquire ? VK_ACCESS_TRANSFER_WRITE_BIT : 0;
    v.CmdPipelineBarrier(list, acquire ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT,
        acquire ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0,
        0, nullptr, 0, nullptr, 1, &barrier);
    if (!acquire) plane.initialized = true;
}
bool SubmitTimeline(bool signal, uint64_t value)
{
    auto& v = state.vk;
    VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
    timeline.waitSemaphoreValueCount = signal ? 0u : 1u; timeline.pWaitSemaphoreValues = &value;
    timeline.signalSemaphoreValueCount = signal ? 1u : 0u; timeline.pSignalSemaphoreValues = &value;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO}; submit.pNext = &timeline;
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    submit.waitSemaphoreCount = signal ? 0u : 1u; submit.pWaitSemaphores = &v.host; submit.pWaitDstStageMask = &stage;
    submit.signalSemaphoreCount = signal ? 1u : 0u; submit.pSignalSemaphores = &v.game;
    return v.QueueSubmit(v.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
}
bool VulkanCopy(effect_runtime* runtime, const resource sources[kPlanes], Slot& slot, uint64_t sequence)
{
    // The Vulkan producer transfers external image ownership and orders access with the shared fences.
    auto* queue = runtime->get_command_queue();
    queue->flush_immediate_command_list();
    if (slot.submitted && !SubmitTimeline(false, slot.submitted)) return false;
    auto* list = queue->get_immediate_command_list();
    const auto native = reinterpret_cast<VkCommandBuffer>(static_cast<uintptr_t>(list->get_native()));
    auto& v = state.vk;
    for (unsigned p = 0; p < kPlanes; ++p)
    {
        auto& plane = slot.planes[p];
        ExternalBarrier(native, plane, true);
        if (sources[p].handle)
        {
            const auto before = p == 0 ? resource_usage::render_target : resource_usage::shader_resource;
            list->barrier(sources[p], before, resource_usage::copy_source);
            VkImageCopy copy{};
            copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.extent = {state.width, state.height, 1};
            v.CmdCopyImage(native, (VkImage)sources[p].handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                plane.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
            list->barrier(sources[p], resource_usage::copy_source, before);
        }
        else
        {
            VkClearColorValue clear{}; if (p == 2) clear.float32[0] = 0.5f;
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            v.CmdClearColorImage(native, plane.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
        }
        ExternalBarrier(native, plane, false);
    }
    queue->flush_immediate_command_list();
    return SubmitTimeline(true, sequence);
}
}

bool Publish(effect_runtime* runtime, const Guides& guides, ovl::IntelNrOverlayIpc* ipc,
             uint32_t& generation, uint64_t sequence, Published& published)
{
    if (!EnsureRing(runtime, ipc, generation)) { Status(ipc, "Native NT ring unavailable on source adapter"); return false; }
    const auto index = static_cast<uint32_t>((sequence - 1) % ovl::kOverlaySlots);
    auto& slot = state.slots[index];
    // A timeout skips the frame. It never grants ownership of a busy slot.
    const DWORD waitMs = ipc->reserved1 == 1 ? 0u : 1u;
    if (!WaitFence(state.gameFence.Get(), slot.submitted, waitMs) ||
        !WaitFence(state.hostFence.Get(), slot.submitted, waitMs)) return false;
    resource sources[kPlanes] = {runtime->get_current_back_buffer(), guides.motion,
        guides.flatDepth ? resource{0} : guides.depth, guides.preUi, guides.mask};
    for (unsigned p = 0; p < kPlanes; ++p)
        if (!Compatible(runtime->get_device(), sources[p], p)) sources[p] = {0};
    if (!sources[0].handle) return false;
    runtime->get_command_queue()->flush_immediate_command_list();
    if (state.gpuVulkan)
    {
        if (!VulkanCopy(runtime, sources, slot, sequence)) return false;
    }
    else
    {
        if (slot.submitted && FAILED(state.context4->Wait(state.hostFence.Get(), slot.submitted))) return false;
        for (unsigned p = 0; p < kPlanes; ++p)
        {
            auto& plane = slot.planes[p];
            if (plane.mutex->AcquireSync(0, 1) != S_OK) return false;
            const bool wrote = WriteD3D11Plane(runtime, sources[p], p, plane);
            const HRESULT released = plane.mutex->ReleaseSync(0);
            if (!wrote || FAILED(released)) return false;
        }
        if (FAILED(state.context4->Signal(state.gameFence.Get(), sequence))) return false;
        state.context->Flush();
    }
    slot.submitted = sequence;
    published = {index, sources[1].handle != 0, sources[2].handle != 0, sources[3].handle != 0, sources[4].handle != 0};
    return true;
}
void Shutdown()
{
    DropRing();
    state.dev.Reset(); state.dev5.Reset(); state.context.Reset(); state.context4.Reset();
    state.sourceDevice = nullptr; state.sourceQueue = nullptr;
    if (state.waitEvent) CloseHandle(state.waitEvent);
    state.waitEvent = nullptr;
}
}

#define VK_USE_PLATFORM_ANDROID_KHR
#include "android_gpu_buffer_vulkan.h"

#include <android/hardware_buffer.h>

#include <memory>
#include <new>

struct ApcvrVulkanHardwareBuffer {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    AHardwareBuffer* hardware_buffer = nullptr;
};

namespace {
uint32_t choose_memory_type(
    VkPhysicalDevice physical_device,
    uint32_t type_bits) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physical_device, &properties);

    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) &&
            (properties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
            return i;
    }
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
        if (type_bits & (1u << i)) return i;
    }
    return UINT32_MAX;
}
} // namespace

extern "C" ApcvrVulkanHardwareBuffer*
apcvr_import_hardware_buffer_to_vulkan(
    VkPhysicalDevice physical_device,
    VkDevice device,
    AHardwareBuffer* hardware_buffer,
    VkImageUsageFlags usage) {
#if __ANDROID_API__ < 26
    (void)physical_device; (void)device; (void)hardware_buffer; (void)usage;
    return nullptr;
#else
    if (physical_device == VK_NULL_HANDLE || device == VK_NULL_HANDLE ||
        hardware_buffer == nullptr || usage == 0)
        return nullptr;

    auto get_properties =
        reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
            vkGetDeviceProcAddr(device, "vkGetAndroidHardwareBufferPropertiesANDROID"));
    if (!get_properties) return nullptr;

    AHardwareBuffer_Desc hardware_desc{};
    AHardwareBuffer_describe(hardware_buffer, &hardware_desc);
    if (hardware_desc.width == 0 || hardware_desc.height == 0 ||
        hardware_desc.layers != 1 ||
        hardware_desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM)
        return nullptr;

    // The broker currently allocates only sampled/color-output AHardwareBuffers.
    // Reject usages that cannot be represented by that native allocation rather
    // than creating a VkImage whose declared usage exceeds the backing buffer.
    constexpr VkImageUsageFlags kSupportedUsage =
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (usage & ~kSupportedUsage)
        return nullptr;
    if ((usage & VK_IMAGE_USAGE_SAMPLED_BIT) &&
        !(hardware_desc.usage & AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE))
        return nullptr;
    if ((usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
        !(hardware_desc.usage & AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT))
        return nullptr;

    VkExternalMemoryImageCreateInfo external_info{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external_info.handleTypes =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

    VkPhysicalDeviceExternalImageFormatInfo external_format_info{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
    external_format_info.handleType =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
    VkPhysicalDeviceImageFormatInfo2 format_query{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
    format_query.pNext = &external_format_info;
    format_query.format = VK_FORMAT_R8G8B8A8_UNORM;
    format_query.type = VK_IMAGE_TYPE_2D;
    format_query.tiling = VK_IMAGE_TILING_OPTIMAL;
    format_query.usage = usage;
    VkExternalImageFormatProperties external_properties{
        VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 format_properties{
        VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    format_properties.pNext = &external_properties;
    if (vkGetPhysicalDeviceImageFormatProperties2(
            physical_device, &format_query, &format_properties) != VK_SUCCESS ||
        !(external_properties.externalMemoryProperties.externalMemoryFeatures &
          VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) ||
        hardware_desc.width > format_properties.imageFormatProperties.maxExtent.width ||
        hardware_desc.height > format_properties.imageFormatProperties.maxExtent.height)
        return nullptr;

    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.pNext = &external_info;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    image_info.extent = {hardware_desc.width, hardware_desc.height, 1};
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = usage;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    auto imported = std::unique_ptr<ApcvrVulkanHardwareBuffer>(
        new (std::nothrow) ApcvrVulkanHardwareBuffer());
    if (!imported) return nullptr;

    if (vkCreateImage(device, &image_info, nullptr, &imported->image) != VK_SUCCESS)
        return nullptr;

    VkAndroidHardwareBufferPropertiesANDROID buffer_properties{
        VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID};
    if (get_properties(device, hardware_buffer, &buffer_properties) != VK_SUCCESS ||
        buffer_properties.allocationSize == 0 ||
        buffer_properties.memoryTypeBits == 0) {
        vkDestroyImage(device, imported->image, nullptr);
        return nullptr;
    }

    const uint32_t memory_type = choose_memory_type(
        physical_device, buffer_properties.memoryTypeBits);
    if (memory_type == UINT32_MAX) {
        vkDestroyImage(device, imported->image, nullptr);
        return nullptr;
    }

    VkImportAndroidHardwareBufferInfoANDROID import_info{
        VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID};
    import_info.buffer = hardware_buffer;

    VkMemoryDedicatedAllocateInfo dedicated_info{
        VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated_info.pNext = &import_info;
    dedicated_info.image = imported->image;

    VkMemoryAllocateInfo allocation_info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation_info.pNext = &dedicated_info;
    allocation_info.allocationSize = buffer_properties.allocationSize;
    allocation_info.memoryTypeIndex = memory_type;

    if (vkAllocateMemory(device, &allocation_info, nullptr, &imported->memory) != VK_SUCCESS) {
        vkDestroyImage(device, imported->image, nullptr);
        return nullptr;
    }
    if (vkBindImageMemory(device, imported->image, imported->memory, 0) != VK_SUCCESS) {
        vkFreeMemory(device, imported->memory, nullptr);
        vkDestroyImage(device, imported->image, nullptr);
        return nullptr;
    }

    AHardwareBuffer_acquire(hardware_buffer);
    imported->hardware_buffer = hardware_buffer;
    return imported.release();
#endif
}

extern "C" VkImage apcvr_vulkan_hardware_buffer_image(
    ApcvrVulkanHardwareBuffer* imported) {
    return imported ? imported->image : VK_NULL_HANDLE;
}

extern "C" void apcvr_destroy_vulkan_hardware_buffer(
    VkDevice device,
    ApcvrVulkanHardwareBuffer* imported) {
    if (!imported) return;
    if (device != VK_NULL_HANDLE) {
        if (imported->image != VK_NULL_HANDLE)
            vkDestroyImage(device, imported->image, nullptr);
        if (imported->memory != VK_NULL_HANDLE)
            vkFreeMemory(device, imported->memory, nullptr);
    }
    if (imported->hardware_buffer)
        AHardwareBuffer_release(imported->hardware_buffer);
    delete imported;
}

extern "C" VkResult apcvr_vulkan_create_sync_fd_semaphore(
    VkDevice device, VkSemaphore* semaphore) {
    if (device == VK_NULL_HANDLE || !semaphore)
        return VK_ERROR_INITIALIZATION_FAILED;
    *semaphore = VK_NULL_HANDLE;
    VkExportSemaphoreCreateInfo export_info{
        VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
    export_info.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    VkSemaphoreCreateInfo create_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    create_info.pNext = &export_info;
    return vkCreateSemaphore(device, &create_info, nullptr, semaphore);
}

extern "C" VkResult apcvr_vulkan_export_sync_fd(
    VkDevice device, VkSemaphore semaphore, int* out_fd) {
    if (device == VK_NULL_HANDLE || semaphore == VK_NULL_HANDLE || !out_fd)
        return VK_ERROR_INITIALIZATION_FAILED;
    *out_fd = -1;
    auto get_fd = reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(
        vkGetDeviceProcAddr(device, "vkGetSemaphoreFdKHR"));
    if (!get_fd) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkSemaphoreGetFdInfoKHR info{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR};
    info.semaphore = semaphore;
    info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    return get_fd(device, &info, out_fd);
}

extern "C" VkResult apcvr_vulkan_import_sync_fd(
    VkDevice device, VkSemaphore semaphore, int fd) {
    if (device == VK_NULL_HANDLE || semaphore == VK_NULL_HANDLE || fd < 0)
        return VK_ERROR_INITIALIZATION_FAILED;
    auto import_fd = reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(
        vkGetDeviceProcAddr(device, "vkImportSemaphoreFdKHR"));
    if (!import_fd) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkImportSemaphoreFdInfoKHR info{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR};
    info.semaphore = semaphore;
    info.flags = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT;
    info.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    info.fd = fd;
    return import_fd(device, &info);
}

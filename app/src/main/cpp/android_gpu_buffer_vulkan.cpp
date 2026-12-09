#define VK_USE_PLATFORM_ANDROID_KHR
#include "android_gpu_buffer_vulkan.h"

#include <android/hardware_buffer.h>

#include <algorithm>
#include <memory>
#include <new>

struct ApcvrImportedHardwareBufferImage {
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

extern "C" ApcvrImportedHardwareBufferImage*
apcvr_import_hardware_buffer_to_vulkan(
    VkPhysicalDevice physical_device,
    VkDevice device,
    AHardwareBuffer* hardware_buffer) {
#if __ANDROID_API__ < 26
    (void)physical_device; (void)device; (void)hardware_buffer;
    return nullptr;
#else
    if (physical_device == VK_NULL_HANDLE || device == VK_NULL_HANDLE ||
        hardware_buffer == nullptr)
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

    VkExternalMemoryImageCreateInfo external_info{
        VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    external_info.handleTypes =
        VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

    const VkImageUsageFlags image_usage =
        VK_IMAGE_USAGE_SAMPLED_BIT |
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT;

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
    format_query.usage = image_usage;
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
    image_info.usage = image_usage;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    auto imported = std::unique_ptr<ApcvrImportedHardwareBufferImage>(
        new (std::nothrow) ApcvrImportedHardwareBufferImage());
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

extern "C" VkImage apcvr_hardware_buffer_vulkan_image(
    const ApcvrImportedHardwareBufferImage* imported) {
    return imported ? imported->image : VK_NULL_HANDLE;
}

extern "C" void apcvr_destroy_hardware_buffer_vulkan_import(
    VkDevice device,
    ApcvrImportedHardwareBufferImage* imported) {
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

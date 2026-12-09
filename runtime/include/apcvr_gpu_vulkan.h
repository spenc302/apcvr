#pragma once

#include <android/hardware_buffer.h>
#include <vulkan/vulkan.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ApcvrVulkanHardwareBuffer ApcvrVulkanHardwareBuffer;

ApcvrVulkanHardwareBuffer* apcvr_import_hardware_buffer_to_vulkan(
    VkPhysicalDevice physical_device, VkDevice device,
    AHardwareBuffer* hardware_buffer, VkImageUsageFlags usage);
VkImage apcvr_vulkan_hardware_buffer_image(
    ApcvrVulkanHardwareBuffer* imported);
void apcvr_destroy_vulkan_hardware_buffer(
    VkDevice device, ApcvrVulkanHardwareBuffer* imported);

#ifdef __cplusplus
}
#endif

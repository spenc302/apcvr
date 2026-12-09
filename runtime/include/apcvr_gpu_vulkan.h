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

VkResult apcvr_vulkan_create_sync_fd_semaphore(
    VkDevice device, VkSemaphore* semaphore);
VkResult apcvr_vulkan_export_sync_fd(
    VkDevice device, VkSemaphore semaphore, int* out_fd);
VkResult apcvr_vulkan_import_sync_fd(
    VkDevice device, VkSemaphore semaphore, int fd);

#ifdef __cplusplus
}
#endif

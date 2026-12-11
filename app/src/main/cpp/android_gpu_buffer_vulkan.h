#pragma once

#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <android/hardware_buffer.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ApcvrVulkanHardwareBuffer ApcvrVulkanHardwareBuffer;

// Imports an acquired AHardwareBuffer into the same Vulkan device as a VkImage.
// The caller retains its reference; this wrapper acquires an additional reference.
// Usage must be supported by the device for the AHardwareBuffer's format.
ApcvrVulkanHardwareBuffer* apcvr_import_hardware_buffer_to_vulkan(
    VkPhysicalDevice physical_device,
    VkDevice device,
    AHardwareBuffer* hardware_buffer,
    VkImageUsageFlags usage);

VkImage apcvr_vulkan_hardware_buffer_image(
    ApcvrVulkanHardwareBuffer* imported);

void apcvr_destroy_vulkan_hardware_buffer(
    VkDevice device,
    ApcvrVulkanHardwareBuffer* imported);

// Create a binary semaphore exportable as a Linux sync-file FD. The device
// must have VK_KHR_external_semaphore_fd enabled.
VkResult apcvr_vulkan_create_sync_fd_semaphore(
    VkDevice device, VkSemaphore* semaphore);

// Export a signaled semaphore payload as a sync-file FD. The returned FD is
// owned by the caller and may be passed to apcvr_gpu_broker_publish_frame().
VkResult apcvr_vulkan_export_sync_fd(
    VkDevice device, VkSemaphore semaphore, int* out_fd);

// Import a sync-file FD as a temporary semaphore payload. On success Vulkan
// takes ownership of fd; on failure the caller retains ownership.
VkResult apcvr_vulkan_import_sync_fd(
    VkDevice device, VkSemaphore semaphore, int fd);

#ifdef __cplusplus
}
#endif

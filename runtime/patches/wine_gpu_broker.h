#pragma once

#include "apcvr_gpu_broker.h"
#include "apcvr_gpu_vulkan.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Wine Unix-side lifetime wrapper around libapcvr_gpu_broker.so. */
int apcvr_wine_gpu_broker_init(void);
VkResult apcvr_wine_gpu_broker_create_device(
    PFN_vkCreateDevice next, VkPhysicalDevice physical_device,
    const VkDeviceCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkDevice* out_device);
void apcvr_wine_gpu_broker_shutdown(void);
void apcvr_wine_gpu_broker_release_device_targets(VkDevice client_device);

int apcvr_wine_gpu_broker_allocate_rgba8(
    uint32_t width, uint32_t height, uint64_t* buffer_id,
    AHardwareBuffer** out_buffer);
int apcvr_wine_gpu_broker_publish_frame(
    uint64_t buffer_id, uint64_t frame_id, int producer_fence_fd);
int apcvr_wine_gpu_broker_wait_buffer(uint64_t buffer_id);
int apcvr_wine_gpu_broker_try_wait_buffer(uint64_t buffer_id);
int apcvr_wine_gpu_broker_release_buffer(uint64_t buffer_id);
int apcvr_wine_gpu_broker_ready(void);
int apcvr_wine_gpu_broker_device_supports_external(VkDevice device);
int apcvr_wine_gpu_broker_allocate_target(
    VkPhysicalDevice physical_device, VkDevice device,
    uint32_t eye_width, uint32_t height,
    uint64_t* buffer_id, VkImage* out_image);
int apcvr_wine_gpu_broker_publish_semaphore(
    uint64_t buffer_id, uint64_t frame_id,
    VkDevice device, VkSemaphore semaphore);
int apcvr_wine_gpu_broker_release_target(uint64_t buffer_id);

ApcvrVulkanHardwareBuffer* apcvr_wine_gpu_broker_import_vulkan(
    VkPhysicalDevice physical_device, VkDevice device,
    AHardwareBuffer* hardware_buffer, VkImageUsageFlags usage);
VkImage apcvr_wine_gpu_broker_vulkan_image(ApcvrVulkanHardwareBuffer* imported);
void apcvr_wine_gpu_broker_destroy_vulkan(
    VkDevice device, ApcvrVulkanHardwareBuffer* imported);

VkResult apcvr_wine_gpu_broker_create_sync_fd_semaphore(
    VkDevice device, VkSemaphore* semaphore);
VkResult apcvr_wine_gpu_broker_export_sync_fd(
    VkDevice device, VkSemaphore semaphore, int* out_fd);
VkResult apcvr_wine_gpu_broker_import_sync_fd(
    VkDevice device, VkSemaphore semaphore, int fd);

#ifdef __cplusplus
}
#endif

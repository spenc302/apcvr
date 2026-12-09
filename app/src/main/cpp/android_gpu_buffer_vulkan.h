#pragma once

#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <android/hardware_buffer.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ApcvrImportedHardwareBufferImage ApcvrImportedHardwareBufferImage;

// Imports an acquired AHardwareBuffer into an Android Vulkan device as a
// VkImage backed by the same allocation. The caller retains ownership of the
// AHardwareBuffer reference passed in; this function acquires its own ref.
ApcvrImportedHardwareBufferImage* apcvr_import_hardware_buffer_to_vulkan(
    VkPhysicalDevice physical_device,
    VkDevice device,
    AHardwareBuffer* hardware_buffer);

// Returns the imported VkImage, or VK_NULL_HANDLE for a null wrapper.
VkImage apcvr_hardware_buffer_vulkan_image(
    const ApcvrImportedHardwareBufferImage* imported);

// Destroys the VkImage/VkDeviceMemory wrapper and releases its AHardwareBuffer ref.
// The VkDevice must still be alive.
void apcvr_destroy_hardware_buffer_vulkan_import(
    VkDevice device,
    ApcvrImportedHardwareBufferImage* imported);

#ifdef __cplusplus
}
#endif

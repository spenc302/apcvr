#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APCVR_GPU_BRIDGE_VERSION 1u

enum ApcvrGpuBridgeOperation {
    APCVR_GPU_BRIDGE_QUERY = 1,
    APCVR_GPU_BRIDGE_ALLOCATE_RGBA8 = 2,
    APCVR_GPU_BRIDGE_PUBLISH = 3,
    APCVR_GPU_BRIDGE_WAIT = 4,
    APCVR_GPU_BRIDGE_RELEASE = 5
};

enum ApcvrGpuBridgeCapability {
    APCVR_GPU_BRIDGE_CAP_BROKER = 1u << 0,
    APCVR_GPU_BRIDGE_CAP_AHARDWAREBUFFER_VULKAN = 1u << 1,
    APCVR_GPU_BRIDGE_CAP_SYNC_FD = 1u << 2
};

/*
 * Stable PE/Unix request layout. No AHardwareBuffer pointers or file
 * descriptors cross this boundary. Vulkan handles are opaque 64-bit values
 * and are interpreted only by the Wine Unix side.
 */
typedef struct ApcvrGpuBridgeRequest {
    uint32_t size;
    uint32_t version;
    uint32_t operation;
    uint32_t flags;
    int32_t result;
    uint32_t capabilities;
    uint64_t frame_id;
    uint64_t buffer_id;
    uint64_t physical_device;
    uint64_t device;
    uint64_t queue;
    uint64_t left_image;
    uint64_t right_image;
    uint64_t producer_semaphore;
    uint64_t output_image;
    uint32_t queue_family;
    uint32_t left_layout;
    uint32_t right_layout;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t reserved[4];
} ApcvrGpuBridgeRequest;

#ifdef __cplusplus
}
#endif

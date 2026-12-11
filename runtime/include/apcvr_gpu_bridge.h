#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define APCVR_GPU_BRIDGE_VERSION 1u

/*
 * ALLOCATE_RGBA8 takes per-eye width/height and returns a side-by-side
 * AHardwareBuffer-backed VkImage plus an opaque broker ID. PUBLISH requires
 * the caller to have submitted work that signals producer_semaphore; the
 * Unix side exports the sync-file FD and transfers it to the broker. TRY_WAIT
 * polls consumer completion without blocking the XR frame loop. WAIT is a
 * bounded cleanup wait, and RELEASE is valid only after WAIT.
 * QUERY reports adapter capabilities, not a guarantee that a particular
 * Vulkan device/driver accepts the required external-memory extensions.
 */
enum ApcvrGpuBridgeOperation {
    APCVR_GPU_BRIDGE_QUERY = 1,
    APCVR_GPU_BRIDGE_ALLOCATE_RGBA8 = 2,
    APCVR_GPU_BRIDGE_PUBLISH = 3,
    APCVR_GPU_BRIDGE_WAIT = 4,
    APCVR_GPU_BRIDGE_RELEASE = 5,
    APCVR_GPU_BRIDGE_TRY_WAIT = 6
};

enum ApcvrGpuBridgeCapability {
    APCVR_GPU_BRIDGE_CAP_BROKER = 1u << 0,
    APCVR_GPU_BRIDGE_CAP_AHARDWAREBUFFER_VULKAN = 1u << 1,
    APCVR_GPU_BRIDGE_CAP_SYNC_FD = 1u << 2,
    APCVR_GPU_BRIDGE_CAP_FOREIGN_QUEUE = 1u << 3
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

#if defined(__cplusplus)
static_assert(sizeof(ApcvrGpuBridgeRequest) == 136,
              "APCVR PE/Unix GPU bridge ABI layout changed");
#else
_Static_assert(sizeof(ApcvrGpuBridgeRequest) == 136,
               "APCVR PE/Unix GPU bridge ABI layout changed");
#endif

#ifdef __cplusplus
}
#endif

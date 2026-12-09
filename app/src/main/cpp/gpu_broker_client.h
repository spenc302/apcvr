#pragma once

#include <android/hardware_buffer.h>
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ApcvrGpuBrokerClient ApcvrGpuBrokerClient;

// Connects to the private APCVR GPU broker and performs a version handshake.
// The caller owns the returned client and must disconnect it.
ApcvrGpuBrokerClient* apcvr_gpu_broker_connect(const char* socket_path);
// Convenience entry point for Wine/FEX Unix-side modules using the launcher env.
ApcvrGpuBrokerClient* apcvr_gpu_broker_connect_from_environment();
void apcvr_gpu_broker_disconnect(ApcvrGpuBrokerClient* client);

// Requests a GPU-sampleable RGBA8 AHardwareBuffer. On success, *out_buffer is
// an acquired reference owned by the caller and *buffer_id is the broker ID.
// The caller must AHardwareBuffer_release(*out_buffer) and release the broker
// ID after all imported GPU views and work have completed.
int apcvr_gpu_broker_allocate_rgba8(
    ApcvrGpuBrokerClient* client, uint32_t width, uint32_t height,
    uint64_t* buffer_id, AHardwareBuffer** out_buffer);
int apcvr_gpu_broker_import_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    AHardwareBuffer** out_buffer);
int apcvr_gpu_broker_publish_frame(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    uint64_t frame_id, int producer_fence_fd);
int apcvr_gpu_broker_acquire_frame(
    ApcvrGpuBrokerClient* client, uint64_t* buffer_id,
    uint64_t* frame_id, AHardwareBuffer** out_buffer, int* producer_fence_fd);
int apcvr_gpu_broker_release_frame(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    uint64_t frame_id, int consumer_fence_fd);
int apcvr_gpu_broker_wait_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id);
int apcvr_gpu_broker_release_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id);

#ifdef __cplusplus
}
#endif

#pragma once

#include <android/hardware_buffer.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ApcvrGpuBrokerClient ApcvrGpuBrokerClient;

// Connect to APCVR_GPU_BROKER_SOCKET or to an explicit Unix-domain socket.
ApcvrGpuBrokerClient* apcvr_gpu_broker_connect_from_environment(void);
ApcvrGpuBrokerClient* apcvr_gpu_broker_connect(const char* socket_path);
void apcvr_gpu_broker_disconnect(ApcvrGpuBrokerClient* client);

// Allocate a broker-owned RGBA8 image. The returned AHardwareBuffer reference
// belongs to the caller; release it with AHardwareBuffer_release.
int apcvr_gpu_broker_allocate_rgba8(
    ApcvrGpuBrokerClient* client, uint32_t width, uint32_t height,
    uint64_t* buffer_id, AHardwareBuffer** out_buffer);

// Import another client's allocation into this process.
int apcvr_gpu_broker_import_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    AHardwareBuffer** out_buffer);
int apcvr_gpu_broker_release_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id);

// Publish a completed GPU write. producer_fence_fd is a sync-file FD. The
// broker duplicates it over SCM_RIGHTS; the caller retains and must close it.
int apcvr_gpu_broker_publish_frame(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    uint64_t frame_id, int producer_fence_fd);

// Acquire the next frame. The returned AHardwareBuffer reference and fence FD
// are caller-owned. Wait on the producer fence before sampling the image.
int apcvr_gpu_broker_acquire_frame(
    ApcvrGpuBrokerClient* client, uint64_t* buffer_id,
    uint64_t* frame_id, AHardwareBuffer** out_buffer, int* producer_fence_fd);

// Return a consumed frame. The broker duplicates consumer_fence_fd; the caller
// retains and must close it. The producer can reuse the buffer after the fence
// signals and apcvr_gpu_broker_wait_buffer returns zero.
int apcvr_gpu_broker_release_frame(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    uint64_t frame_id, int consumer_fence_fd);

// Bounded wait (250 ms maximum). Returns -EAGAIN if the slot or queue is busy.
int apcvr_gpu_broker_wait_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id);
/* Nonblocking slot-reuse poll; returns -EAGAIN while the consumer owns it. */
int apcvr_gpu_broker_try_wait_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id);

#ifdef __cplusplus
}
#endif

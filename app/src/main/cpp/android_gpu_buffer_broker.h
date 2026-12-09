#pragma once

#include <android/hardware_buffer.h>
#include <cstdint>

// Returns an acquired reference to a process-local broker allocation.
// The caller must pair this with AHardwareBuffer_release().
extern "C" AHardwareBuffer* apcvr_gpu_buffer_acquire(int64_t handle);

// Transfers an AHardwareBuffer handle over an already-connected Unix-domain
// socket. The receiving side obtains its own acquired reference with
// apcvr_gpu_buffer_receive_from_socket().
extern "C" int apcvr_gpu_buffer_send_to_socket(int64_t handle, int socket_fd);
extern "C" int apcvr_gpu_buffer_receive_from_socket(
    int socket_fd, AHardwareBuffer** out_buffer);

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


// Exports a native EGL fence after all previously submitted GL commands.
// Returns a caller-owned sync-file FD, or -1 when native-fence sync is unavailable.
extern "C" int apcvr_gpu_buffer_export_egl_fence();

// Enqueues a server-side EGL wait for a received sync-file FD. On success EGL
// takes ownership of the FD; on failure this function closes it.
extern "C" int apcvr_gpu_buffer_wait_egl_fence(int fence_fd);

// Sends/receives a sync-file FD over an already-connected AF_UNIX socket using
// SCM_RIGHTS. The received descriptor is owned by the caller.
extern "C" int apcvr_gpu_buffer_send_fence_fd(int socket_fd, int fence_fd);
extern "C" int apcvr_gpu_buffer_receive_fence_fd(int socket_fd);

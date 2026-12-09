#pragma once

#include <android/hardware_buffer.h>
#include <cstdint>

// Returns an acquired reference to a process-local broker allocation.
// The caller must pair this with AHardwareBuffer_release(). This API does not
// transfer the allocation across processes; use Android's AHardwareBuffer
// socket-handle APIs for that separate transport boundary.
extern "C" AHardwareBuffer* apcvr_gpu_buffer_acquire(int64_t handle);

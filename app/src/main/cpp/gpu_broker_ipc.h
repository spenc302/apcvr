#pragma once

#include <cstdint>

struct AHardwareBuffer;

#if defined(__cplusplus)
extern "C" {
#endif

// APCVR local graphics broker wire protocol. The socket is private to the
// Android application UID (filesystem mode 0600). All integers are little-endian.
constexpr uint32_t APCVR_GPU_IPC_MAGIC = 0x42475041u; // "APGB"
constexpr uint16_t APCVR_GPU_IPC_VERSION = 1;

enum ApcvrGpuIpcType : uint16_t {
    APCVR_GPU_IPC_HELLO = 1,
    APCVR_GPU_IPC_ALLOCATE_RGBA8 = 2,
    APCVR_GPU_IPC_RELEASE_BUFFER = 3,
    APCVR_GPU_IPC_IMPORT_BUFFER = 4,
    APCVR_GPU_IPC_PUBLISH_FRAME = 5,
    APCVR_GPU_IPC_ACQUIRE_FRAME = 6,
    APCVR_GPU_IPC_RELEASE_FRAME = 7,
    APCVR_GPU_IPC_WAIT_BUFFER = 8,
    APCVR_GPU_IPC_TRY_WAIT_BUFFER = 9,
    APCVR_GPU_IPC_REPLY_BIT = 0x8000
};

struct ApcvrGpuIpcMessage {
    uint32_t magic;
    uint16_t version;
    uint16_t type;
    uint32_t payload_bytes;
    uint32_t request_id;
    uint32_t width;
    uint32_t height;
    int32_t status;
    uint32_t reserved;
    uint64_t buffer_id;
    uint64_t frame_id;
};
static_assert(sizeof(ApcvrGpuIpcMessage) == 48, "GPU IPC message ABI changed");

struct ApcvrGpuIpcHelloReply {
    uint32_t capabilities;
    uint32_t max_width;
    uint32_t max_height;
};

enum ApcvrGpuIpcCapabilities : uint32_t {
    APCVR_GPU_IPC_CAP_AHARDWAREBUFFER = 1u << 0,
    APCVR_GPU_IPC_CAP_SYNC_FILE_FD = 1u << 1
};

int64_t apcvr_gpu_buffer_allocate(uint32_t width, uint32_t height);
int apcvr_gpu_buffer_release(int64_t handle);
int apcvr_gpu_buffer_send_to_socket(int64_t handle, int socket_fd);
int apcvr_gpu_buffer_receive_from_socket(int socket_fd,
                                         struct AHardwareBuffer** out_buffer);

int apcvr_gpu_broker_server_start(const char* socket_path);
void apcvr_gpu_broker_server_stop();
const char* apcvr_gpu_broker_server_path();

#if defined(__cplusplus)
}
#endif

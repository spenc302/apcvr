#include "gpu_broker_client.h"
#include "gpu_broker_ipc.h"
#include "android_gpu_buffer_broker.h"

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <cstdlib>
#include <mutex>
#include <new>

struct ApcvrGpuBrokerClient {
    int fd = -1;
    uint32_t next_request_id = 1;
    std::mutex mutex;
};

namespace {
bool send_exact(int fd, const void* data, size_t size) {
    const auto* cursor = static_cast<const unsigned char*>(data);
    while (size) {
        const ssize_t sent = send(fd, cursor, size, MSG_NOSIGNAL);
        if (sent < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (!sent) return false;
        cursor += sent;
        size -= static_cast<size_t>(sent);
    }
    return true;
}

bool receive_exact(int fd, void* data, size_t size) {
    auto* cursor = static_cast<unsigned char*>(data);
    while (size) {
        const ssize_t received = recv(fd, cursor, size, 0);
        if (received < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (!received) return false;
        cursor += received;
        size -= static_cast<size_t>(received);
    }
    return true;
}

int transact(ApcvrGpuBrokerClient* client, ApcvrGpuIpcMessage& request,
             ApcvrGpuIpcMessage& reply, uint32_t expected_payload_bytes = 0) {
    if (!client || client->fd < 0) return -ENOTCONN;
    request.magic = APCVR_GPU_IPC_MAGIC;
    request.version = APCVR_GPU_IPC_VERSION;
    request.payload_bytes = 0;
    request.request_id = client->next_request_id++;
    if (!client->next_request_id) client->next_request_id = 1;
    if (!send_exact(client->fd, &request, sizeof(request)) ||
        !receive_exact(client->fd, &reply, sizeof(reply)))
        return -ECONNRESET;
    if (reply.magic != APCVR_GPU_IPC_MAGIC ||
        reply.version != APCVR_GPU_IPC_VERSION ||
        reply.type != static_cast<uint16_t>(request.type | APCVR_GPU_IPC_REPLY_BIT) ||
        reply.request_id != request.request_id ||
        reply.payload_bytes != expected_payload_bytes || reply.reserved != 0)
        return -EPROTO;
    return reply.status;
}
}

extern "C" ApcvrGpuBrokerClient* apcvr_gpu_broker_connect(const char* socket_path) {
    if (!socket_path || !socket_path[0] ||
        std::strlen(socket_path) >= sizeof(((sockaddr_un*)nullptr)->sun_path)) {
        errno = EINVAL;
        return nullptr;
    }
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return nullptr;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, socket_path, sizeof(address.sun_path) - 1);
    if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        const int error = errno;
        close(fd);
        errno = error;
        return nullptr;
    }
    auto* client = new (std::nothrow) ApcvrGpuBrokerClient();
    if (!client) {
        close(fd);
        errno = ENOMEM;
        return nullptr;
    }
    client->fd = fd;
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_HELLO;
    ApcvrGpuIpcMessage reply{};
    int result = transact(client, request, reply, sizeof(ApcvrGpuIpcHelloReply));
    if (result != 0) {
        apcvr_gpu_broker_disconnect(client);
        errno = -result;
        return nullptr;
    }
    ApcvrGpuIpcHelloReply capabilities{};
    if (reply.payload_bytes != sizeof(capabilities) ||
        !receive_exact(fd, &capabilities, sizeof(capabilities)) ||
        (capabilities.capabilities &
         (APCVR_GPU_IPC_CAP_AHARDWAREBUFFER | APCVR_GPU_IPC_CAP_SYNC_FILE_FD)) !=
         (APCVR_GPU_IPC_CAP_AHARDWAREBUFFER | APCVR_GPU_IPC_CAP_SYNC_FILE_FD)) {
        apcvr_gpu_broker_disconnect(client);
        errno = EPROTO;
        return nullptr;
    }
    return client;
}

extern "C" ApcvrGpuBrokerClient*
apcvr_gpu_broker_connect_from_environment() {
    const char* path = std::getenv("APCVR_GPU_BROKER_SOCKET");
    if (!path || !path[0]) {
        errno = ENOENT;
        return nullptr;
    }
    return apcvr_gpu_broker_connect(path);
}

extern "C" void apcvr_gpu_broker_disconnect(ApcvrGpuBrokerClient* client) {
    if (!client) return;
    if (client->fd >= 0) {
        shutdown(client->fd, SHUT_RDWR);
        close(client->fd);
    }
    delete client;
}

extern "C" int apcvr_gpu_broker_allocate_rgba8(
    ApcvrGpuBrokerClient* client, uint32_t width, uint32_t height,
    uint64_t* buffer_id, AHardwareBuffer** out_buffer) {
    if (!client || !buffer_id || !out_buffer || !width || !height ||
        width > 4096 || height > 4096 ||
        static_cast<uint64_t>(width) * height > 16777216u)
        return -EINVAL;
    *buffer_id = 0;
    *out_buffer = nullptr;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_ALLOCATE_RGBA8;
    request.width = width;
    request.height = height;
    ApcvrGpuIpcMessage reply{};
    int result = transact(client, request, reply);
    if (result != 0) return result;
    if (!reply.buffer_id || reply.width != width || reply.height != height)
        return -EPROTO;
    result = apcvr_gpu_buffer_receive_from_socket(client->fd, out_buffer);
    if (result != 0 || !*out_buffer) {
        ApcvrGpuIpcMessage cleanup{};
        cleanup.type = APCVR_GPU_IPC_RELEASE_BUFFER;
        cleanup.buffer_id = reply.buffer_id;
        ApcvrGpuIpcMessage ignored{};
        transact(client, cleanup, ignored);
        return result ? result : -EIO;
    }
    *buffer_id = reply.buffer_id;
    return 0;
}

extern "C" int apcvr_gpu_broker_import_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    AHardwareBuffer** out_buffer) {
    if (!client || !buffer_id || !out_buffer) return -EINVAL;
    *out_buffer = nullptr;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_IMPORT_BUFFER;
    request.buffer_id = buffer_id;
    ApcvrGpuIpcMessage reply{};
    const int result = transact(client, request, reply);
    if (result != 0) return result;
    const int received = apcvr_gpu_buffer_receive_from_socket(client->fd, out_buffer);
    if (received != 0 || !*out_buffer) {
        shutdown(client->fd, SHUT_RDWR);
        close(client->fd);
        client->fd = -1;
        return received ? received : -EIO;
    }
    return 0;
}

extern "C" int apcvr_gpu_broker_publish_frame(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    uint64_t frame_id, int producer_fence_fd) {
    if (!client || !buffer_id || !frame_id || producer_fence_fd < 0)
        return -EINVAL;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_PUBLISH_FRAME;
    request.buffer_id = buffer_id;
    request.frame_id = frame_id;
    request.magic = APCVR_GPU_IPC_MAGIC;
    request.version = APCVR_GPU_IPC_VERSION;
    request.request_id = client->next_request_id++;
    if (!client->next_request_id) client->next_request_id = 1;
    if (!send_exact(client->fd, &request, sizeof(request))) return -ECONNRESET;
    const int sent_fence = apcvr_gpu_buffer_send_fence_fd(
        client->fd, producer_fence_fd);
    if (sent_fence != 0) {
        const int error = errno ? errno : EIO;
        shutdown(client->fd, SHUT_RDWR);
        close(client->fd);
        client->fd = -1;
        return -error;
    }
    ApcvrGpuIpcMessage reply{};
    if (!receive_exact(client->fd, &reply, sizeof(reply))) return -ECONNRESET;
    if (reply.magic != APCVR_GPU_IPC_MAGIC ||
        reply.version != APCVR_GPU_IPC_VERSION ||
        reply.type != static_cast<uint16_t>(request.type | APCVR_GPU_IPC_REPLY_BIT) ||
        reply.request_id != request.request_id || reply.payload_bytes != 0 || reply.reserved != 0)
        return -EPROTO;
    return reply.status;
}

extern "C" int apcvr_gpu_broker_acquire_frame(
    ApcvrGpuBrokerClient* client, uint64_t* buffer_id,
    uint64_t* frame_id, AHardwareBuffer** out_buffer, int* producer_fence_fd) {
    if (!client || !buffer_id || !frame_id || !out_buffer || !producer_fence_fd)
        return -EINVAL;
    *buffer_id = 0;
    *frame_id = 0;
    *out_buffer = nullptr;
    *producer_fence_fd = -1;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_ACQUIRE_FRAME;
    ApcvrGpuIpcMessage reply{};
    const int status = transact(client, request, reply);
    if (status != 0) return status;
    if (!reply.buffer_id || !reply.frame_id) return -EPROTO;
    int result = apcvr_gpu_buffer_receive_from_socket(client->fd, out_buffer);
    if (result != 0 || !*out_buffer) {
        shutdown(client->fd, SHUT_RDWR);
        close(client->fd);
        client->fd = -1;
        return result ? result : -EIO;
    }
    const int fence = apcvr_gpu_buffer_receive_fence_fd(client->fd);
    if (fence < 0) {
        AHardwareBuffer_release(*out_buffer);
        *out_buffer = nullptr;
        shutdown(client->fd, SHUT_RDWR);
        close(client->fd);
        client->fd = -1;
        return -EPROTO;
    }
    *buffer_id = reply.buffer_id;
    *frame_id = reply.frame_id;
    *producer_fence_fd = fence;
    return 0;
}

extern "C" int apcvr_gpu_broker_release_frame(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id,
    uint64_t frame_id, int consumer_fence_fd) {
    if (!client || !buffer_id || !frame_id || consumer_fence_fd < 0)
        return -EINVAL;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_RELEASE_FRAME;
    request.buffer_id = buffer_id;
    request.frame_id = frame_id;
    request.magic = APCVR_GPU_IPC_MAGIC;
    request.version = APCVR_GPU_IPC_VERSION;
    request.request_id = client->next_request_id++;
    if (!client->next_request_id) client->next_request_id = 1;
    if (!send_exact(client->fd, &request, sizeof(request))) return -ECONNRESET;
    const int sent_fence = apcvr_gpu_buffer_send_fence_fd(
        client->fd, consumer_fence_fd);
    if (sent_fence != 0) {
        const int error = errno ? errno : EIO;
        shutdown(client->fd, SHUT_RDWR);
        close(client->fd);
        client->fd = -1;
        return -error;
    }
    ApcvrGpuIpcMessage reply{};
    if (!receive_exact(client->fd, &reply, sizeof(reply))) return -ECONNRESET;
    if (reply.magic != APCVR_GPU_IPC_MAGIC ||
        reply.version != APCVR_GPU_IPC_VERSION ||
        reply.type != static_cast<uint16_t>(request.type | APCVR_GPU_IPC_REPLY_BIT) ||
        reply.request_id != request.request_id || reply.payload_bytes != 0 || reply.reserved != 0)
        return -EPROTO;
    return reply.status;
}

extern "C" int apcvr_gpu_broker_wait_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id) {
    if (!client || !buffer_id) return -EINVAL;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_WAIT_BUFFER;
    request.buffer_id = buffer_id;
    ApcvrGpuIpcMessage reply{};
    return transact(client, request, reply);
}

extern "C" int apcvr_gpu_broker_try_wait_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id) {
    if (!client || !buffer_id) return -EINVAL;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_TRY_WAIT_BUFFER;
    request.buffer_id = buffer_id;
    ApcvrGpuIpcMessage reply{};
    return transact(client, request, reply);
}

extern "C" int apcvr_gpu_broker_release_buffer(
    ApcvrGpuBrokerClient* client, uint64_t buffer_id) {
    if (!client || !buffer_id) return -EINVAL;
    std::lock_guard<std::mutex> lock(client->mutex);
    ApcvrGpuIpcMessage request{};
    request.type = APCVR_GPU_IPC_RELEASE_BUFFER;
    request.buffer_id = buffer_id;
    ApcvrGpuIpcMessage reply{};
    return transact(client, request, reply);
}

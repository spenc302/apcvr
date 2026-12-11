#include "gpu_broker_ipc.h"
#include "android_gpu_buffer_broker.h"

#include <android/hardware_buffer.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <poll.h>
#include <condition_variable>
#include <deque>
#include <unordered_map>
#include <climits>
#include <chrono>
#include <unistd.h>
#include <cerrno>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>

namespace {
std::mutex g_server_mutex;
std::atomic<bool> g_running{false};
int g_listener = -1;
std::string g_path;
std::thread g_thread;
std::mutex g_clients_mutex;
std::vector<int> g_client_fds;
std::vector<std::thread> g_client_threads;
struct FrameSlot {
    uint64_t buffer_id = 0;
    uint64_t frame_id = 0;
    int producer_fence_fd = -1;
    int consumer_fence_fd = -1;
    int producer_client_fd = -1;
    int consumer_client_fd = -1;
    bool acquired = false;
    bool released = false;
};
std::mutex g_frames_mutex;
std::condition_variable g_frames_changed;
std::deque<FrameSlot> g_pending_frames;
std::unordered_map<uint64_t, FrameSlot> g_in_flight_frames;
constexpr size_t kMaxPendingFrames = 3;

bool read_exact(int fd, void* output, size_t bytes) {
    auto* cursor = static_cast<unsigned char*>(output);
    while (bytes) {
        struct pollfd ready { fd, POLLIN, 0 };
        const int polled = poll(&ready, 1, 2000);
        if (polled == 0) continue;
        if (polled < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        const ssize_t count = recv(fd, cursor, bytes, 0);
        if (count == 0) return false;
        if (count < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        cursor += count;
        bytes -= static_cast<size_t>(count);
    }
    return true;
}

bool write_exact(int fd, const void* input, size_t bytes) {
    const auto* cursor = static_cast<const unsigned char*>(input);
    while (bytes) {
        const ssize_t count = send(fd, cursor, bytes, MSG_NOSIGNAL);
        if (count < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (count == 0) return false;
        cursor += count;
        bytes -= static_cast<size_t>(count);
    }
    return true;
}

bool valid_peer(int fd) {
#if defined(SO_PEERCRED)
    struct {
        pid_t pid;
        uid_t uid;
        gid_t gid;
    } credentials {};
    socklen_t size = sizeof(credentials);
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) == 0 &&
           credentials.uid == getuid();
#else
    (void)fd;
    return false;
#endif
}

ApcvrGpuIpcMessage make_reply(const ApcvrGpuIpcMessage& request,
                              int32_t status) {
    ApcvrGpuIpcMessage reply{};
    reply.magic = APCVR_GPU_IPC_MAGIC;
    reply.version = APCVR_GPU_IPC_VERSION;
    reply.type = static_cast<uint16_t>(request.type | APCVR_GPU_IPC_REPLY_BIT);
    reply.request_id = request.request_id;
    reply.status = status;
    return reply;
}

bool frame_buffer_busy_locked(uint64_t buffer_id) {
    for (const auto& frame : g_pending_frames)
        if (frame.buffer_id == buffer_id) return true;
    return g_in_flight_frames.find(buffer_id) != g_in_flight_frames.end();
}

void drop_client_frames(int client, const std::vector<uint64_t>& owned_buffers) {
    std::lock_guard<std::mutex> lock(g_frames_mutex);
    for (auto it = g_pending_frames.begin(); it != g_pending_frames.end();) {
        const bool producer_owned = it->producer_client_fd == client;
        const bool consumer_owned = it->consumer_client_fd == client;
        if (producer_owned || consumer_owned) {
            if (it->producer_fence_fd >= 0) close(it->producer_fence_fd);
            if (it->consumer_fence_fd >= 0) close(it->consumer_fence_fd);
            it = g_pending_frames.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_in_flight_frames.begin(); it != g_in_flight_frames.end();) {
        const bool producer_owned = it->second.producer_client_fd == client;
        const bool consumer_owned = it->second.consumer_client_fd == client;
        if (producer_owned || consumer_owned) {
            if (it->second.producer_fence_fd >= 0) close(it->second.producer_fence_fd);
            if (it->second.consumer_fence_fd >= 0) close(it->second.consumer_fence_fd);
            it = g_in_flight_frames.erase(it);
        } else {
            ++it;
        }
    }
    (void)owned_buffers;
    g_frames_changed.notify_all();
}

int wait_until_buffer_reusable(uint64_t buffer_id) {
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::milliseconds(250);
    for (;;) {
        if (std::chrono::steady_clock::now() >= deadline) return -EAGAIN;
        int fence_to_wait = -1;
        uint64_t frame_id = 0;
        {
            std::unique_lock<std::mutex> lock(g_frames_mutex);
            if (!g_running.load(std::memory_order_acquire)) return -ECANCELED;
            bool pending = false;
            for (const auto& frame : g_pending_frames)
                if (frame.buffer_id == buffer_id) { pending = true; break; }
            if (pending || g_pending_frames.size() >= kMaxPendingFrames) {
                g_frames_changed.wait_for(lock, std::chrono::milliseconds(25));
                continue;
            }
            const auto it = g_in_flight_frames.find(buffer_id);
            if (it == g_in_flight_frames.end()) return 0;
            if (!it->second.released || it->second.consumer_fence_fd < 0) {
                g_frames_changed.wait_for(lock, std::chrono::milliseconds(250));
                continue;
            }
            fence_to_wait = dup(it->second.consumer_fence_fd);
            frame_id = it->second.frame_id;
            if (fence_to_wait < 0) return -errno;
        }

        struct pollfd descriptor { fence_to_wait, POLLIN, 0 };
        int ready = 0;
        while (g_running.load(std::memory_order_acquire)) {
            ready = poll(&descriptor, 1, 25);
            if (ready > 0 || (ready < 0 && errno != EINTR)) break;
        }
        const int poll_error = ready < 0 ? errno : 0;
        close(fence_to_wait);
        if (!g_running.load(std::memory_order_acquire)) return -ECANCELED;
        if (ready < 0) return -poll_error;
        if (ready == 0) continue;
        if (!(descriptor.revents & POLLIN)) return -EIO;

        std::lock_guard<std::mutex> lock(g_frames_mutex);
        const auto it = g_in_flight_frames.find(buffer_id);
        if (it != g_in_flight_frames.end() && it->second.frame_id == frame_id &&
            it->second.released) {
            if (it->second.consumer_fence_fd >= 0)
                close(it->second.consumer_fence_fd);
            g_in_flight_frames.erase(it);
            g_frames_changed.notify_all();
        }
        return 0;
    }
}


int try_wait_until_buffer_reusable(uint64_t buffer_id) {
    int fence_to_poll = -1;
    uint64_t frame_id = 0;
    {
        std::lock_guard<std::mutex> lock(g_frames_mutex);
        if (!g_running.load(std::memory_order_acquire)) return -ECANCELED;
        for (const auto& frame : g_pending_frames)
            if (frame.buffer_id == buffer_id) return -EAGAIN;
        if (g_pending_frames.size() >= kMaxPendingFrames) return -EAGAIN;
        const auto it = g_in_flight_frames.find(buffer_id);
        if (it == g_in_flight_frames.end()) return 0;
        if (!it->second.released || it->second.consumer_fence_fd < 0)
            return -EAGAIN;
        fence_to_poll = dup(it->second.consumer_fence_fd);
        frame_id = it->second.frame_id;
        if (fence_to_poll < 0) return -errno;
    }

    struct pollfd descriptor { fence_to_poll, POLLIN, 0 };
    int ready;
    do { ready = poll(&descriptor, 1, 0); }
    while (ready < 0 && errno == EINTR);
    const int poll_error = ready < 0 ? errno : 0;
    close(fence_to_poll);
    if (ready < 0) return -poll_error;
    if (ready == 0) return -EAGAIN;
    if (!(descriptor.revents & POLLIN)) return -EIO;

    std::lock_guard<std::mutex> lock(g_frames_mutex);
    const auto it = g_in_flight_frames.find(buffer_id);
    if (it == g_in_flight_frames.end()) return 0;
    if (it->second.frame_id != frame_id || !it->second.released)
        return -EAGAIN;
    if (it->second.consumer_fence_fd >= 0)
        close(it->second.consumer_fence_fd);
    g_in_flight_frames.erase(it);
    g_frames_changed.notify_all();
    return 0;
}

void serve_client(int client) {
    if (!valid_peer(client)) return;
    std::vector<uint64_t> owned_buffers;
    auto cleanup = [&] {
        drop_client_frames(client, owned_buffers);
        for (uint64_t id : owned_buffers)
            apcvr_gpu_buffer_release(static_cast<int64_t>(id));
        owned_buffers.clear();
    };
    while (g_running.load(std::memory_order_acquire)) {
        ApcvrGpuIpcMessage request{};
        if (!read_exact(client, &request, sizeof(request))) break;
        if (request.magic != APCVR_GPU_IPC_MAGIC ||
            request.version != APCVR_GPU_IPC_VERSION ||
            request.payload_bytes != 0 || request.reserved != 0) break;

        if (request.type == APCVR_GPU_IPC_HELLO) {
            ApcvrGpuIpcMessage reply = make_reply(request, 0);
            reply.payload_bytes = sizeof(ApcvrGpuIpcHelloReply);
            const ApcvrGpuIpcHelloReply capabilities{
                APCVR_GPU_IPC_CAP_AHARDWAREBUFFER |
                    APCVR_GPU_IPC_CAP_SYNC_FILE_FD,
                4096, 4096
            };
            if (!write_exact(client, &reply, sizeof(reply)) ||
                !write_exact(client, &capabilities, sizeof(capabilities))) break;
            continue;
        }

        if (request.type == APCVR_GPU_IPC_ALLOCATE_RGBA8) {
            if (!request.width || !request.height ||
                request.width > 4096 || request.height > 4096 ||
                static_cast<uint64_t>(request.width) * request.height > 16777216u) {
                const auto reply = make_reply(request, -EINVAL);
                if (!write_exact(client, &reply, sizeof(reply))) break;
                continue;
            }
            const int64_t id = apcvr_gpu_buffer_allocate(request.width, request.height);
            if (id <= 0) {
                const auto reply = make_reply(request, -ENOMEM);
                if (!write_exact(client, &reply, sizeof(reply))) break;
                continue;
            }
            ApcvrGpuIpcMessage reply = make_reply(request, 0);
            reply.width = request.width;
            reply.height = request.height;
            reply.buffer_id = static_cast<uint64_t>(id);
            if (!write_exact(client, &reply, sizeof(reply)) ||
                apcvr_gpu_buffer_send_to_socket(id, client) != 0) {
                apcvr_gpu_buffer_release(id);
                break;
            }
            owned_buffers.push_back(static_cast<uint64_t>(id));
            continue;
        }

        if (request.type == APCVR_GPU_IPC_IMPORT_BUFFER) {
            if (!request.buffer_id || request.buffer_id > INT64_MAX) {
                const auto reply = make_reply(request, -EINVAL);
                if (!write_exact(client, &reply, sizeof(reply))) break;
                continue;
            }
            AHardwareBuffer* hardware = apcvr_gpu_buffer_acquire(
                static_cast<int64_t>(request.buffer_id));
            if (!hardware) {
                const auto reply = make_reply(request, -ENOENT);
                if (!write_exact(client, &reply, sizeof(reply))) break;
                continue;
            }
            const auto reply = make_reply(request, 0);
            const bool sent_reply = write_exact(client, &reply, sizeof(reply));
            const int sent_handle = sent_reply
                ? AHardwareBuffer_sendHandleToUnixSocket(hardware, client) : -1;
            AHardwareBuffer_release(hardware);
            if (!sent_reply || sent_handle != 0) break;
            continue;
        }

        if (request.type == APCVR_GPU_IPC_RELEASE_BUFFER) {
            const auto owned = std::find(
                owned_buffers.begin(), owned_buffers.end(), request.buffer_id);
            int result = owned == owned_buffers.end() ? -EPERM : 0;
            if (result == 0 && request.buffer_id > INT64_MAX) result = -EINVAL;
            if (result == 0) {
                std::lock_guard<std::mutex> frames_lock(g_frames_mutex);
                if (frame_buffer_busy_locked(request.buffer_id)) result = -EBUSY;
            }
            if (result == 0)
                result = apcvr_gpu_buffer_release(static_cast<int64_t>(request.buffer_id));
            if (result == 0) owned_buffers.erase(owned);
            const auto reply = make_reply(request, result);
            if (!write_exact(client, &reply, sizeof(reply))) break;
            continue;
        }

        if (request.type == APCVR_GPU_IPC_PUBLISH_FRAME) {
            const int fence_fd = apcvr_gpu_buffer_receive_fence_fd(client);
            const bool owns = std::find(
                owned_buffers.begin(), owned_buffers.end(), request.buffer_id) !=
                owned_buffers.end();
            int status = 0;
            if (fence_fd < 0 || !owns || !request.frame_id) {
                if (fence_fd >= 0) close(fence_fd);
                status = owns ? -EINVAL : -EPERM;
            } else {
                std::lock_guard<std::mutex> lock(g_frames_mutex);
                if (g_pending_frames.size() >= kMaxPendingFrames ||
                    frame_buffer_busy_locked(request.buffer_id)) {
                    close(fence_fd);
                    status = -EAGAIN;
                } else {
                    FrameSlot frame{};
                    frame.buffer_id = request.buffer_id;
                    frame.frame_id = request.frame_id;
                    frame.producer_fence_fd = fence_fd;
                    frame.producer_client_fd = client;
                    g_pending_frames.push_back(frame);
                    g_frames_changed.notify_all();
                }
            }
            const auto reply = make_reply(request, status);
            if (!write_exact(client, &reply, sizeof(reply))) break;
            continue;
        }

        if (request.type == APCVR_GPU_IPC_ACQUIRE_FRAME) {
            FrameSlot frame{};
            {
                std::unique_lock<std::mutex> lock(g_frames_mutex);
                g_frames_changed.wait_for(lock, std::chrono::milliseconds(3), [] {
                    return !g_pending_frames.empty() ||
                           !g_running.load(std::memory_order_acquire);
                });
                if (g_pending_frames.empty()) {
                    const auto reply = make_reply(request, -EAGAIN);
                    lock.unlock();
                    if (!write_exact(client, &reply, sizeof(reply))) break;
                    continue;
                }
                frame = g_pending_frames.front();
                g_pending_frames.pop_front();
                frame.acquired = true;
                frame.consumer_client_fd = client;
                g_in_flight_frames[frame.buffer_id] = frame;
            }

            AHardwareBuffer* hardware =
                apcvr_gpu_buffer_acquire(static_cast<int64_t>(frame.buffer_id));
            if (!hardware) {
                {
                    std::lock_guard<std::mutex> lock(g_frames_mutex);
                    g_in_flight_frames.erase(frame.buffer_id);
                    g_frames_changed.notify_all();
                }
                if (frame.producer_fence_fd >= 0) close(frame.producer_fence_fd);
                const auto reply = make_reply(request, -ENOENT);
                if (!write_exact(client, &reply, sizeof(reply))) break;
                continue;
            }

            ApcvrGpuIpcMessage reply = make_reply(request, 0);
            reply.buffer_id = frame.buffer_id;
            reply.frame_id = frame.frame_id;
            const bool sent_reply = write_exact(client, &reply, sizeof(reply));
            const int sent_hardware = sent_reply
                ? AHardwareBuffer_sendHandleToUnixSocket(hardware, client) : -1;
            const int sent_fence = sent_hardware == 0 && frame.producer_fence_fd >= 0
                ? apcvr_gpu_buffer_send_fence_fd(client, frame.producer_fence_fd) : -1;
            AHardwareBuffer_release(hardware);
            if (frame.producer_fence_fd >= 0) close(frame.producer_fence_fd);
            {
                std::lock_guard<std::mutex> lock(g_frames_mutex);
                const auto it = g_in_flight_frames.find(frame.buffer_id);
                if (it != g_in_flight_frames.end() &&
                    it->second.frame_id == frame.frame_id)
                    it->second.producer_fence_fd = -1;
            }
            if (!sent_reply || sent_hardware != 0 || sent_fence != 0) {
                std::lock_guard<std::mutex> lock(g_frames_mutex);
                g_in_flight_frames.erase(frame.buffer_id);
                g_frames_changed.notify_all();
                break;
            }
            continue;
        }

        if (request.type == APCVR_GPU_IPC_RELEASE_FRAME) {
            const int fence_fd = apcvr_gpu_buffer_receive_fence_fd(client);
            int status = -ENOENT;
            if (fence_fd >= 0) {
                std::lock_guard<std::mutex> lock(g_frames_mutex);
                const auto it = g_in_flight_frames.find(request.buffer_id);
                if (it != g_in_flight_frames.end() &&
                    it->second.frame_id == request.frame_id &&
                    it->second.consumer_client_fd == client &&
                    !it->second.released) {
                    it->second.consumer_fence_fd = fence_fd;
                    it->second.released = true;
                    status = 0;
                    g_frames_changed.notify_all();
                } else {
                    close(fence_fd);
                }
            } else {
                status = -EPROTO;
            }
            const auto reply = make_reply(request, status);
            if (!write_exact(client, &reply, sizeof(reply))) break;
            continue;
        }

        if (request.type == APCVR_GPU_IPC_TRY_WAIT_BUFFER) {
            const bool owns = std::find(
                owned_buffers.begin(), owned_buffers.end(), request.buffer_id) !=
                owned_buffers.end();
            const int status = owns
                ? try_wait_until_buffer_reusable(request.buffer_id) : -EPERM;
            const auto reply = make_reply(request, status);
            if (!write_exact(client, &reply, sizeof(reply))) break;
            continue;
        }

        if (request.type == APCVR_GPU_IPC_WAIT_BUFFER) {
            const bool owns = std::find(
                owned_buffers.begin(), owned_buffers.end(), request.buffer_id) !=
                owned_buffers.end();
            const int status = owns
                ? wait_until_buffer_reusable(request.buffer_id) : -EPERM;
            const auto reply = make_reply(request, status);
            if (!write_exact(client, &reply, sizeof(reply))) break;
            continue;
        }

        const auto reply = make_reply(request, -ENOTSUP);
        if (!write_exact(client, &reply, sizeof(reply))) break;
    }
    cleanup();
}

void server_loop(int listener) {
    while (g_running.load(std::memory_order_acquire)) {
        struct pollfd descriptor { listener, POLLIN, 0 };
        const int ready = poll(&descriptor, 1, 250);
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0 || !(descriptor.revents & POLLIN)) continue;
        const int client = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (client < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            if (!g_running.load(std::memory_order_acquire)) break;
            continue;
        }
        {
            std::lock_guard<std::mutex> clients_lock(g_clients_mutex);
            if (g_client_threads.size() >= 64) {
                close(client);
                continue;
            }
            g_client_fds.push_back(client);
            try {
                g_client_threads.emplace_back([client] {
                    serve_client(client);
                    shutdown(client, SHUT_RDWR);
                    std::lock_guard<std::mutex> lock(g_clients_mutex);
                    g_client_fds.erase(
                        std::remove(g_client_fds.begin(), g_client_fds.end(), client),
                        g_client_fds.end());
                    close(client);
                });
            } catch (...) {
                g_client_fds.erase(
                    std::remove(g_client_fds.begin(), g_client_fds.end(), client),
                    g_client_fds.end());
                close(client);
            }
        }
    }
}
} // namespace

extern "C" int apcvr_gpu_broker_server_start(const char* socket_path) {
    if (!socket_path || !socket_path[0]) return -EINVAL;
    std::lock_guard<std::mutex> lock(g_server_mutex);
    if (g_running.load(std::memory_order_acquire)) {
        return g_path == socket_path ? 0 : -EBUSY;
    }
    if (std::strlen(socket_path) >= sizeof(((sockaddr_un*)nullptr)->sun_path)) return -ENAMETOOLONG;

    struct stat existing {};
    if (lstat(socket_path, &existing) == 0) {
        if (!S_ISSOCK(existing.st_mode) || existing.st_uid != getuid())
            return -EEXIST;
        const int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (probe < 0) return -errno;
        sockaddr_un probe_address{};
        probe_address.sun_family = AF_UNIX;
        std::strncpy(probe_address.sun_path, socket_path,
                     sizeof(probe_address.sun_path) - 1);
        const int connected = connect(
            probe, reinterpret_cast<sockaddr*>(&probe_address), sizeof(probe_address));
        const int connect_error = errno;
        close(probe);
        if (connected == 0) return -EADDRINUSE;
        if (connect_error != ECONNREFUSED && connect_error != ENOENT)
            return -connect_error;
        if (unlink(socket_path) != 0) return -errno;
    } else if (errno != ENOENT) {
        return -errno;
    }

    const int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0) return -errno;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, socket_path, sizeof(address.sun_path) - 1);
    if (bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
        const int error = errno;
        close(listener);
        return -error;
    }
    if (chmod(socket_path, 0600) != 0 || listen(listener, 4) != 0) {
        const int error = errno;
        close(listener);
        unlink(socket_path);
        return -error;
    }

    g_path = socket_path;
    g_listener = listener;
    g_running.store(true, std::memory_order_release);
    try {
        g_thread = std::thread(server_loop, listener);
    } catch (...) {
        g_running.store(false, std::memory_order_release);
        close(listener);
        g_listener = -1;
        unlink(socket_path);
        g_path.clear();
        return -EAGAIN;
    }
    return 0;
}

extern "C" void apcvr_gpu_broker_server_stop() {
    std::lock_guard<std::mutex> lock(g_server_mutex);
    if (!g_running.exchange(false, std::memory_order_acq_rel)) return;
    if (g_listener >= 0) shutdown(g_listener, SHUT_RDWR);
    {
        std::lock_guard<std::mutex> clients_lock(g_clients_mutex);
        for (int client : g_client_fds) shutdown(client, SHUT_RDWR);
    }
    if (g_thread.joinable()) g_thread.join();
    for (auto& worker : g_client_threads)
        if (worker.joinable()) worker.join();
    g_client_threads.clear();
    {
        std::lock_guard<std::mutex> clients_lock(g_clients_mutex);
        g_client_fds.clear();
    }
    if (g_listener >= 0) close(g_listener);
    g_listener = -1;
    if (!g_path.empty()) unlink(g_path.c_str());
    g_path.clear();
}

extern "C" const char* apcvr_gpu_broker_server_path() {
    std::lock_guard<std::mutex> lock(g_server_mutex);
    return g_path.empty() ? nullptr : g_path.c_str();
}

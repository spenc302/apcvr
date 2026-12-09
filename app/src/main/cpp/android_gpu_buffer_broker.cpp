#include <jni.h>
#include <android/hardware_buffer.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>

#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>

#include "android_gpu_buffer_broker.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {
constexpr char kTag[] = "APCVRGpuBroker";

using GetNativeClientBuffer = EGLClientBuffer (EGLAPIENTRYP)(
    const AHardwareBuffer*);
using CreateImage = EGLImageKHR (EGLAPIENTRYP)(
    EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint*);
using DestroyImage = EGLBoolean (EGLAPIENTRYP)(EGLDisplay, EGLImageKHR);
using ImageTargetTexture = void (GL_APIENTRYP)(GLenum, GLeglImageOES);

struct ImportedTexture {
    GLuint texture = 0;
    EGLImageKHR image = EGL_NO_IMAGE_KHR;
};

struct Buffer {
    AHardwareBuffer* hardware = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<ImportedTexture> textures;
};

std::mutex g_mutex;
std::unordered_map<int64_t, std::unique_ptr<Buffer>> g_buffers;
int64_t g_next_handle = 1;

void log_error(const char* message) {
    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", message);
}

Buffer* find_buffer(int64_t handle) {
    const auto it = g_buffers.find(handle);
    return it == g_buffers.end() ? nullptr : it->second.get();
}

void destroy_imports(Buffer& buffer, EGLDisplay display, DestroyImage destroy_image) {
    for (const auto& imported : buffer.textures) {
        if (imported.texture) glDeleteTextures(1, &imported.texture);
        if (imported.image != EGL_NO_IMAGE_KHR && destroy_image)
            destroy_image(display, imported.image);
    }
    buffer.textures.clear();
}
} // namespace

extern "C" int64_t apcvr_gpu_buffer_allocate(uint32_t width, uint32_t height) {
#if __ANDROID_API__ < 26
    (void)width; (void)height;
    return 0;
#else
    if (!width || !height || width > 8192 || height > 8192) return 0;
    AHardwareBuffer_Desc desc{};
    desc.width = width;
    desc.height = height;
    desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    desc.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                 AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT;
    auto buffer = std::make_unique<Buffer>();
    buffer->width = width;
    buffer->height = height;
    if (AHardwareBuffer_allocate(&desc, &buffer->hardware) != 0 ||
        !buffer->hardware) {
        log_error("AHardwareBuffer allocation failed");
        return 0;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    const int64_t handle = g_next_handle++;
    g_buffers.emplace(handle, std::move(buffer));
    return handle;
#endif
}

extern "C" int64_t apcvr_gpu_buffer_adopt(AHardwareBuffer* hardware_buffer) {
#if __ANDROID_API__ < 26
    (void)hardware_buffer;
    return 0;
#else
    if (!hardware_buffer) return 0;
    AHardwareBuffer_Desc desc{};
    AHardwareBuffer_describe(hardware_buffer, &desc);
    if (!desc.width || !desc.height || desc.layers != 1 ||
        desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM) return 0;
    auto buffer = std::make_unique<Buffer>();
    buffer->hardware = hardware_buffer;
    buffer->width = desc.width;
    buffer->height = desc.height;
    std::lock_guard<std::mutex> lock(g_mutex);
    const int64_t handle = g_next_handle++;
    g_buffers.emplace(handle, std::move(buffer));
    return handle;
#endif
}

extern "C" int apcvr_gpu_buffer_describe(
    int64_t handle, uint32_t* width, uint32_t* height) {
    if (!width || !height) return -EINVAL;
    std::lock_guard<std::mutex> lock(g_mutex);
    Buffer* buffer = find_buffer(handle);
    if (!buffer) return -ENOENT;
    *width = buffer->width;
    *height = buffer->height;
    return 0;
}

extern "C" int apcvr_gpu_buffer_release(int64_t handle) {
#if __ANDROID_API__ < 26
    (void)handle;
    return -ENOTSUP;
#else
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_buffers.find(handle);
    if (it == g_buffers.end()) return -ENOENT;
    if (!it->second->textures.empty()) return -EBUSY;
    if (it->second->hardware) AHardwareBuffer_release(it->second->hardware);
    g_buffers.erase(it);
    return 0;
#endif
}

extern "C" int apcvr_gpu_buffer_release_egl(int64_t handle) {
#if __ANDROID_API__ < 26
    (void)handle;
    return -ENOTSUP;
#else
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_buffers.find(handle);
    if (it == g_buffers.end()) return -ENOENT;
    const EGLDisplay display = eglGetCurrentDisplay();
    auto destroy_image = reinterpret_cast<DestroyImage>(
        eglGetProcAddress("eglDestroyImageKHR"));
    if (!it->second->textures.empty() &&
        (display == EGL_NO_DISPLAY || eglGetCurrentContext() == EGL_NO_CONTEXT))
        return -EPERM;
    destroy_imports(*it->second, display, destroy_image);
    if (it->second->hardware) AHardwareBuffer_release(it->second->hardware);
    g_buffers.erase(it);
    return 0;
#endif
}

extern "C" AHardwareBuffer* apcvr_gpu_buffer_acquire(int64_t handle) {
#if __ANDROID_API__ >= 26
    std::lock_guard<std::mutex> lock(g_mutex);
    Buffer* buffer = find_buffer(handle);
    if (!buffer || !buffer->hardware) return nullptr;
    AHardwareBuffer_acquire(buffer->hardware);
    return buffer->hardware;
#else
    (void)handle;
    return nullptr;
#endif
}


extern "C" int apcvr_gpu_buffer_send_to_socket(int64_t handle, int socket_fd) {
#if __ANDROID_API__ >= 26
    if (socket_fd < 0) return -1;
    std::lock_guard<std::mutex> lock(g_mutex);
    Buffer* buffer = find_buffer(handle);
    if (!buffer || !buffer->hardware) return -1;
    return AHardwareBuffer_sendHandleToUnixSocket(buffer->hardware, socket_fd);
#else
    (void)handle; (void)socket_fd;
    return -1;
#endif
}

extern "C" int apcvr_gpu_buffer_receive_from_socket(
    int socket_fd, AHardwareBuffer** out_buffer) {
#if __ANDROID_API__ >= 26
    if (socket_fd < 0 || !out_buffer) return -1;
    *out_buffer = nullptr;
    return AHardwareBuffer_recvHandleFromUnixSocket(socket_fd, out_buffer);
#else
    (void)socket_fd; (void)out_buffer;
    return -1;
#endif
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferBroker_nativeAllocate(
    JNIEnv*, jclass, jint width, jint height) {
    if (width <= 0 || height <= 0) return 0;
    return static_cast<jlong>(apcvr_gpu_buffer_allocate(
        static_cast<uint32_t>(width), static_cast<uint32_t>(height)));
}

extern "C" int apcvr_gpu_buffer_import_as_texture(int64_t handle) {
#if __ANDROID_API__ < 26
    (void)raw_handle;
    return 0;
#else
    std::lock_guard<std::mutex> lock(g_mutex);
    Buffer* buffer = find_buffer(handle);
    if (!buffer || !buffer->hardware) return 0;

    const EGLDisplay display = eglGetCurrentDisplay();
    if (display == EGL_NO_DISPLAY || eglGetCurrentContext() == EGL_NO_CONTEXT) {
        log_error("An EGL context must be current before importing an AHardwareBuffer");
        return 0;
    }

    auto get_client_buffer = reinterpret_cast<GetNativeClientBuffer>(
        eglGetProcAddress("eglGetNativeClientBufferANDROID"));
    auto create_image = reinterpret_cast<CreateImage>(
        eglGetProcAddress("eglCreateImageKHR"));
    auto destroy_image = reinterpret_cast<DestroyImage>(
        eglGetProcAddress("eglDestroyImageKHR"));
    auto image_target = reinterpret_cast<ImageTargetTexture>(
        eglGetProcAddress("glEGLImageTargetTexture2DOES"));
    if (!get_client_buffer || !create_image || !destroy_image || !image_target) {
        log_error("Required EGL Android native-buffer image extensions are unavailable");
        return 0;
    }

    EGLClientBuffer client_buffer = get_client_buffer(buffer->hardware);
    if (!client_buffer) {
        log_error("eglGetNativeClientBufferANDROID returned null");
        return 0;
    }
    const EGLint attributes[] = { EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE };
    EGLImageKHR image = create_image(
        display, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client_buffer, attributes);
    if (image == EGL_NO_IMAGE_KHR) {
        log_error("Could not create EGLImage from AHardwareBuffer");
        return 0;
    }

    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    image_target(GL_TEXTURE_2D, reinterpret_cast<GLeglImageOES>(image));
    const GLenum gl_error = glGetError();
    if (!texture || gl_error != GL_NO_ERROR) {
        if (texture) glDeleteTextures(1, &texture);
        destroy_image(display, image);
        log_error("OpenGL texture import of AHardwareBuffer failed");
        return 0;
    }

    buffer->textures.push_back({texture, image});
    return static_cast<jint>(texture);
#endif

}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferBroker_nativeImportAsTexture(
    JNIEnv*, jclass, jlong raw_handle) {
    return apcvr_gpu_buffer_import_as_texture(static_cast<int64_t>(raw_handle));
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferBroker_nativeRelease(
    JNIEnv*, jclass, jlong raw_handle) {
#if __ANDROID_API__ >= 26
    const int64_t handle = static_cast<int64_t>(raw_handle);
    std::lock_guard<std::mutex> lock(g_mutex);
    const auto it = g_buffers.find(handle);
    if (it == g_buffers.end()) return;

    Buffer& buffer = *it->second;
    const EGLDisplay display = eglGetCurrentDisplay();
    auto destroy_image = reinterpret_cast<DestroyImage>(
        eglGetProcAddress("eglDestroyImageKHR"));
    // Release must run on the EGL render thread while its context is current.
    destroy_imports(buffer, display, destroy_image);
    if (buffer.hardware) AHardwareBuffer_release(buffer.hardware);
    g_buffers.erase(it);
#else
    (void)raw_handle;
#endif
}


// Native-fence synchronization is deliberately separate from buffer-handle
// transfer. AHB handles and sync-file FDs must both cross the process boundary.
extern "C" int apcvr_gpu_buffer_export_egl_fence() {
    const EGLDisplay display = eglGetCurrentDisplay();
    if (display == EGL_NO_DISPLAY || eglGetCurrentContext() == EGL_NO_CONTEXT)
        return -1;
    auto create_sync = reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(
        eglGetProcAddress("eglCreateSyncKHR"));
    auto destroy_sync = reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(
        eglGetProcAddress("eglDestroySyncKHR"));
    auto dup_fence = reinterpret_cast<PFNEGLDUPNATIVEFENCEFDANDROIDPROC>(
        eglGetProcAddress("eglDupNativeFenceFDANDROID"));
    if (!create_sync || !destroy_sync || !dup_fence) return -1;

    glFlush();
    const EGLint attributes[] = {
        EGL_SYNC_NATIVE_FENCE_FD_ANDROID, EGL_NO_NATIVE_FENCE_FD_ANDROID,
        EGL_NONE
    };
    EGLSyncKHR sync = create_sync(
        display, EGL_SYNC_NATIVE_FENCE_ANDROID, attributes);
    if (sync == EGL_NO_SYNC_KHR) return -1;
    const int fd = dup_fence(display, sync);
    destroy_sync(display, sync);
    return fd;
}

extern "C" int apcvr_gpu_buffer_wait_egl_fence(int fence_fd) {
    if (fence_fd < 0) return -1;
    const EGLDisplay display = eglGetCurrentDisplay();
    if (display == EGL_NO_DISPLAY || eglGetCurrentContext() == EGL_NO_CONTEXT) {
        close(fence_fd);
        return -1;
    }
    auto create_sync = reinterpret_cast<PFNEGLCREATESYNCKHRPROC>(
        eglGetProcAddress("eglCreateSyncKHR"));
    auto destroy_sync = reinterpret_cast<PFNEGLDESTROYSYNCKHRPROC>(
        eglGetProcAddress("eglDestroySyncKHR"));
    auto wait_sync = reinterpret_cast<PFNEGLWAITSYNCKHRPROC>(
        eglGetProcAddress("eglWaitSyncKHR"));
    if (!create_sync || !destroy_sync || !wait_sync) {
        close(fence_fd);
        return -1;
    }
    const EGLint attributes[] = {
        EGL_SYNC_NATIVE_FENCE_FD_ANDROID, fence_fd, EGL_NONE
    };
    EGLSyncKHR sync = create_sync(
        display, EGL_SYNC_NATIVE_FENCE_ANDROID, attributes);
    if (sync == EGL_NO_SYNC_KHR) {
        close(fence_fd);
        return -1;
    }
    // Successful EGL sync creation transfers ownership of fence_fd to EGL.
    const EGLBoolean waited = wait_sync(display, sync, 0);
    destroy_sync(display, sync);
    return waited == EGL_TRUE ? 0 : -1;
}

extern "C" int apcvr_gpu_buffer_send_fence_fd(int socket_fd, int fence_fd) {
    if (socket_fd < 0 || fence_fd < 0) return -1;
    const char marker = 'F';
    struct iovec io { const_cast<char*>(&marker), sizeof(marker) };
    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    struct msghdr message{};
    message.msg_iov = &io;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&message);
    if (!cmsg) return -1;
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(cmsg), &fence_fd, sizeof(fence_fd));
    const ssize_t sent = sendmsg(socket_fd, &message, MSG_NOSIGNAL);
    return sent == 1 ? 0 : -1;
}

extern "C" int apcvr_gpu_buffer_receive_fence_fd(int socket_fd) {
    if (socket_fd < 0) return -1;
    char marker = 0;
    struct iovec io { &marker, sizeof(marker) };
    alignas(struct cmsghdr) char control[CMSG_SPACE(sizeof(int) * 4)]{};
    struct msghdr message{};
    message.msg_iov = &io;
    message.msg_iovlen = 1;
    message.msg_control = control;
    message.msg_controllen = sizeof(control);
    const ssize_t received = recvmsg(socket_fd, &message, MSG_CMSG_CLOEXEC);
    int received_fd = -1;
    bool invalid = received != 1 || marker != 'F' ||
        (message.msg_flags & (MSG_CTRUNC | MSG_TRUNC));
    for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&message);
         cmsg != nullptr; cmsg = CMSG_NXTHDR(&message, cmsg)) {
        if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS ||
            cmsg->cmsg_len < CMSG_LEN(sizeof(int))) {
            invalid = true;
            continue;
        }
        const size_t payload_bytes = cmsg->cmsg_len - CMSG_LEN(0);
        const size_t descriptor_count = payload_bytes / sizeof(int);
        const int* descriptors = reinterpret_cast<const int*>(CMSG_DATA(cmsg));
        for (size_t i = 0; i < descriptor_count; ++i) {
            if (!invalid && received_fd < 0 && i == 0) {
                received_fd = descriptors[i];
            } else {
                close(descriptors[i]);
                invalid = true;
            }
        }
    }
    if (invalid || received_fd < 0) {
        if (received_fd >= 0) close(received_fd);
        return -1;
    }
    return received_fd;
}


extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferBroker_nativeExportEglFence(
    JNIEnv*, jclass) {
    return apcvr_gpu_buffer_export_egl_fence();
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferBroker_nativeWaitEglFence(
    JNIEnv*, jclass, jint fence_fd) {
    return apcvr_gpu_buffer_wait_egl_fence(fence_fd);
}

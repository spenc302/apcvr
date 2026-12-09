#include <jni.h>
#include <android/hardware_buffer.h>

#include "gpu_broker_client.h"
#include "android_gpu_buffer_broker.h"
#include <unistd.h>

#include <cstdint>
#include <cerrno>
#include <string>

namespace {
class UtfChars {
public:
    UtfChars(JNIEnv* env, jstring value) : env_(env), value_(value) {
        if (value_) chars_ = env_->GetStringUTFChars(value_, nullptr);
    }
    ~UtfChars() {
        if (chars_) env_->ReleaseStringUTFChars(value_, chars_);
    }
    const char* get() const { return chars_; }
private:
    JNIEnv* env_;
    jstring value_;
    const char* chars_ = nullptr;
};
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeConnect(
    JNIEnv* env, jclass, jstring socket_path) {
    if (!socket_path) return 0;
    UtfChars path(env, socket_path);
    if (!path.get()) return 0;
    return reinterpret_cast<jlong>(apcvr_gpu_broker_connect(path.get()));
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeImportBuffer(
    JNIEnv* env, jclass, jlong raw_client, jlong raw_buffer_id) {
    auto* client = reinterpret_cast<ApcvrGpuBrokerClient*>(raw_client);
    if (!client || raw_buffer_id <= 0) return nullptr;
    AHardwareBuffer* hardware = nullptr;
    const int imported = apcvr_gpu_broker_import_buffer(
        client, static_cast<uint64_t>(raw_buffer_id), &hardware);
    if (imported != 0 || !hardware) return nullptr;

    const int64_t local_handle = apcvr_gpu_buffer_adopt(hardware);
    if (!local_handle) {
        AHardwareBuffer_release(hardware);
        return nullptr;
    }
    uint32_t width = 0, height = 0;
    if (apcvr_gpu_buffer_describe(local_handle, &width, &height) != 0) {
        apcvr_gpu_buffer_release(local_handle);
        return nullptr;
    }
    const jlong values[] = {
        static_cast<jlong>(local_handle),
        static_cast<jlong>(width),
        static_cast<jlong>(height)
    };
    jlongArray result = env->NewLongArray(3);
    if (result) env->SetLongArrayRegion(result, 0, 3, values);
    if (env->ExceptionCheck()) {
        apcvr_gpu_buffer_release(local_handle);
        return nullptr;
    }
    return result;
}

extern "C" JNIEXPORT jlongArray JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeAcquireFrame(
    JNIEnv* env, jclass, jlong raw_client) {
    auto* client = reinterpret_cast<ApcvrGpuBrokerClient*>(raw_client);
    if (!client) return nullptr;
    uint64_t buffer_id = 0, frame_id = 0;
    AHardwareBuffer* hardware = nullptr;
    int producer_fence_fd = -1;
    const int result = apcvr_gpu_broker_acquire_frame(
        client, &buffer_id, &frame_id, &hardware, &producer_fence_fd);
    if (result != 0) {
        const jlong status[] = { static_cast<jlong>(result) };
        jlongArray output = env->NewLongArray(1);
        if (output) env->SetLongArrayRegion(output, 0, 1, status);
        return output;
    }
    if (!hardware || producer_fence_fd < 0) return nullptr;

    const int64_t local_handle = apcvr_gpu_buffer_adopt(hardware);
    if (!local_handle) {
        AHardwareBuffer_release(hardware);
        apcvr_gpu_broker_release_frame(
            client, buffer_id, frame_id, producer_fence_fd);
        close(producer_fence_fd);
        return nullptr;
    }
    uint32_t width = 0, height = 0;
    if (apcvr_gpu_buffer_describe(local_handle, &width, &height) != 0) {
        apcvr_gpu_buffer_release(local_handle);
        apcvr_gpu_broker_release_frame(
            client, buffer_id, frame_id, producer_fence_fd);
        close(producer_fence_fd);
        return nullptr;
    }
    const jlong values[] = {
        static_cast<jlong>(buffer_id), static_cast<jlong>(frame_id),
        static_cast<jlong>(local_handle), static_cast<jlong>(producer_fence_fd),
        static_cast<jlong>(width), static_cast<jlong>(height)
    };
    jlongArray output = env->NewLongArray(6);
    if (output) env->SetLongArrayRegion(output, 0, 6, values);
    if (env->ExceptionCheck()) {
        apcvr_gpu_buffer_release(local_handle);
        apcvr_gpu_broker_release_frame(
            client, buffer_id, frame_id, producer_fence_fd);
        close(producer_fence_fd);
        return nullptr;
    }
    return output;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeWaitProducerFence(
    JNIEnv*, jclass, jint fence_fd) {
    return apcvr_gpu_buffer_wait_egl_fence(fence_fd);
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeExportCompletionFence(
    JNIEnv*, jclass) {
    return apcvr_gpu_buffer_export_egl_fence();
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeReleaseFrame(
    JNIEnv*, jclass, jlong raw_client, jlong buffer_id,
    jlong frame_id, jint consumer_fence_fd) {
    auto* client = reinterpret_cast<ApcvrGpuBrokerClient*>(raw_client);
    if (!client || consumer_fence_fd < 0) return -EINVAL;
    const int result = apcvr_gpu_broker_release_frame(
        client, static_cast<uint64_t>(buffer_id),
        static_cast<uint64_t>(frame_id), consumer_fence_fd);
    close(consumer_fence_fd);
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeWaitBuffer(
    JNIEnv*, jclass, jlong raw_client, jlong buffer_id) {
    auto* client = reinterpret_cast<ApcvrGpuBrokerClient*>(raw_client);
    if (!client) return -EINVAL;
    return apcvr_gpu_broker_wait_buffer(client, static_cast<uint64_t>(buffer_id));
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeImportAsTexture(
    JNIEnv*, jclass, jlong local_handle) {
    return apcvr_gpu_buffer_import_as_texture(static_cast<int64_t>(local_handle));
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeReleaseBuffer(
    JNIEnv*, jclass, jlong local_handle) {
    return apcvr_gpu_buffer_release_egl(static_cast<int64_t>(local_handle));
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_windows_AndroidGpuBufferClient_nativeDisconnect(
    JNIEnv*, jclass, jlong raw_client) {
    apcvr_gpu_broker_disconnect(
        reinterpret_cast<ApcvrGpuBrokerClient*>(raw_client));
}

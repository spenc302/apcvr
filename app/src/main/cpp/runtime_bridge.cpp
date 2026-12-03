#include <jni.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/log.h>

#include <cerrno>
#include <mutex>

namespace {
constexpr char kTag[] = "APCVRRuntime";
std::mutex g_surface_mutex;
ANativeWindow* g_encoder_window = nullptr;

void release_encoder_window() {
    std::lock_guard<std::mutex> lock(g_surface_mutex);
    if (g_encoder_window) {
        ANativeWindow_release(g_encoder_window);
        g_encoder_window = nullptr;
    }
}
}  // namespace

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeLaunchGame(
    JNIEnv* env, jobject /* thiz */, jstring game_path, jstring prefix_path) {
    if (game_path == nullptr || prefix_path == nullptr) {
        return -EINVAL;
    }

    // Deliberately fail closed until the ARM64EC Wine/FEX runtime and Android
    // host integration are packaged. Never fall back to the obsolete PE loader.
    __android_log_print(ANDROID_LOG_WARN, kTag,
                        "Game launch unavailable: Wine/FEX runtime is not packaged");
    return -ENOSYS;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeSetEncoderSurface(
    JNIEnv* env, jobject /* thiz */, jobject surface) {
    ANativeWindow* next = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    if (surface != nullptr && next == nullptr) {
        return JNI_FALSE;
    }

    std::lock_guard<std::mutex> lock(g_surface_mutex);
    if (g_encoder_window) {
        ANativeWindow_release(g_encoder_window);
    }
    g_encoder_window = next;
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeInjectHaptic(
    JNIEnv* /* env */, jobject /* thiz */, jstring /* session_id */,
    jint /* controller */, jfloat /* amplitude */, jlong /* duration_ms */) {
    // Controller/haptic transport is implemented by the Quest input service.
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeGetGameStatus(
    JNIEnv* env, jobject /* thiz */, jstring /* session_id */) {
    jclass status_class = env->FindClass(
        "com/androidvrhost/windows/Win32CoreBridge$GameStatus");
    if (status_class == nullptr) {
        return nullptr;
    }
    jmethodID constructor = env->GetMethodID(
        status_class, "<init>", "(ZIILjava/lang/String;)V");
    if (constructor == nullptr) {
        env->DeleteLocalRef(status_class);
        return nullptr;
    }
    jstring message = env->NewStringUTF(
        "ARM64EC Wine/FEX runtime is not packaged yet");
    jobject status = env->NewObject(
        status_class, constructor, JNI_FALSE, static_cast<jint>(-1),
        static_cast<jint>(-ENOSYS), message);
    env->DeleteLocalRef(message);
    env->DeleteLocalRef(status_class);
    return status;
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* /* vm */, void* /* reserved */) {
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL JNI_OnUnload(JavaVM* /* vm */, void* /* reserved */) {
    release_encoder_window();
}

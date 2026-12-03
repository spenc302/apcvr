#include <jni.h>
#include <cstdint>

extern "C" JNIEXPORT jlong JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeLaunchGame(
        JNIEnv *, jobject, jstring game_path, jstring prefix_path) {
    if (!game_path || !prefix_path) return 0;
    // No Windows process runtime is connected yet; zero means launch unavailable.
    return 0;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeInjectHaptic(
        JNIEnv *, jobject, jlong session_id, jint controller, jfloat amplitude, jint duration_ms) {
    (void)session_id; (void)controller; (void)amplitude; (void)duration_ms;
    return JNI_FALSE;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeGetGameStatus(
        JNIEnv *, jobject, jlong session_id) {
    (void)session_id;
    return 0; // idle/unavailable
}

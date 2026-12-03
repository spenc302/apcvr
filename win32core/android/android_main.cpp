#include <jni.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window_jni.h>
#include "wsi/wsi_android.h"
#include "../../loader/pe_loader.h"
#include "../../ntdll/ntdll_syscalls.h"
#include "../../handle/handle_table.h"
#include "../../kernel32/kernel32_file.c"  // For g_handle_table
#include "../../graphics/vulkan_icd/icd_swapchain.cpp"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Win32Core", __VA_ARGS__)

extern "C" {
    JavaVM* g_jvm = nullptr;
    jobject g_activity = nullptr;
    handle_table_t g_handle_table;

    JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
        g_jvm = vm;
        handle_table_init(&g_handle_table);
        ntdll_init(); // Initialize syscall layer
        return JNI_VERSION_1_6;
    }

    JNIEXPORT jint JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeLaunchGame(
        JNIEnv* env, jobject thiz, jstring gamePath, jstring prefixPath) {
        
        g_activity = env->NewGlobalRef(thiz);
        const char* game_path = env->GetStringUTFChars(gamePath, nullptr);
        const char* prefix_path = env->GetStringUTFChars(prefixPath, nullptr);
        
        LOGI("Launching: %s", game_path);
        
        // Load PE
        int fd = open(game_path, O_RDONLY);
        off_t size = lseek(fd, 0, SEEK_END);
        lseek(fd, 0, SEEK_SET);
        uint8_t* data = (uint8_t*)mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        
        pe_context_t ctx;
        pe_load(data, size, &ctx);
        
        // Map at preferred base (simplified)
        uint8_t* base = (uint8_t*)mmap((void*)ctx.image_base_full, ctx.size_of_image, 
                                       PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
        if (base == MAP_FAILED) base = (uint8_t*)mmap(nullptr, ctx.size_of_image, 
                                                      PROT_READ|PROT_WRITE|PROT_EXEC, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0);
        memcpy(base, data, ctx.size_of_headers);
        for (size_t i = 0; i < ctx.num_sections; i++) {
            memcpy(base + ctx.sections[i].virtual_address, ctx.sections[i].data, ctx.sections[i].size_of_raw_data);
        }
        pe_apply_relocations(&ctx, base);
        pe_resolve_imports(&ctx, [](const char* dll, const char* fn) {
            if (strcmp(dll, "kernel32.dll") == 0) return (void*)kernel32_get_export(fn);
            if (strcmp(dll, "ntdll.dll") == 0) return (void*)ntdll_get_export(fn);
            return nullptr;
        });
        pe_run_tls_callbacks(&ctx, base, 1); // DLL_PROCESS_ATTACH
        
        // Call entry
        typedef int (*entry_fn)(void*, uint32_t, void*);
        entry_fn entry = (entry_fn)(base + ctx.entry_point_rva);
        int result = entry(base, 1, nullptr);
        
        LOGI("Game exited: %d", result);
        
        pe_free(&ctx);
        munmap(data, size);
        munmap(base, ctx.size_of_image);
        env->ReleaseStringUTFChars(gamePath, game_path);
        env->ReleaseStringUTFChars(prefixPath, prefix_path);
        env->DeleteGlobalRef(g_activity);
        return result;
    }

    JNIEXPORT jboolean JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeSetEncoderSurface(
        JNIEnv* env, jobject, jobject surface) {
        ANativeWindow* window = nullptr;

        if (surface != nullptr) {
            window = ANativeWindow_fromSurface(env, surface);
            if (window == nullptr) {
                LOGI("Could not obtain ANativeWindow from encoder Surface");
                return JNI_FALSE;
            }
        }

        dxvk::wsi::setAndroidNativeWindow(window);

        if (window != nullptr)
            ANativeWindow_release(window);

        return JNI_TRUE;
    }

    JNIEXPORT void JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeInjectHaptic(
        JNIEnv*, jobject, jstring, jint, jfloat, jlong) {}
    JNIEXPORT jboolean JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeGetGameStatus(
        JNIEnv*, jobject, jstring) { return JNI_FALSE; }
}
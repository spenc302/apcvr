#include <jni.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window_jni.h>

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

#include "wsi/wsi_android.h"
#include "loader/pe_loader.h"
#include "loader/graphics_exports.h"
#include "ntdll/ntdll_syscalls.h"
#include "handle/handle_table.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "Win32Core", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Win32Core", __VA_ARGS__)

extern "C" {
    JavaVM* g_jvm = nullptr;
    jobject g_activity = nullptr;
    handle_table_t g_handle_table;

    void* kernel32_get_export(const char* name);
    void* ntdll_get_export(const char* name);

    JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
        g_jvm = vm;
        handle_table_init(&g_handle_table);
        /* Native syscall support is provided by the Android host layer. */
        return JNI_VERSION_1_6;
    }

    JNIEXPORT jint JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeLaunchGame(
        JNIEnv* env, jobject thiz, jstring gamePath, jstring prefixPath) {

        if (!gamePath || !prefixPath)
            return -1;

        g_activity = env->NewGlobalRef(thiz);
        const char* game_path = env->GetStringUTFChars(gamePath, nullptr);
        const char* prefix_path = env->GetStringUTFChars(prefixPath, nullptr);
        if (!game_path || !prefix_path) {
            if (game_path) env->ReleaseStringUTFChars(gamePath, game_path);
            if (prefix_path) env->ReleaseStringUTFChars(prefixPath, prefix_path);
            if (g_activity) env->DeleteGlobalRef(g_activity);
            g_activity = nullptr;
            return -1;
        }

        LOGI("Launching: %s", game_path);

        int result = -1;
        int fd = open(game_path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            LOGE("Could not open game executable");
            goto cleanup_strings;
        }

        {
            off_t file_size = lseek(fd, 0, SEEK_END);
            if (file_size <= 0 || lseek(fd, 0, SEEK_SET) < 0) {
                LOGE("Invalid game executable size");
                close(fd);
                goto cleanup_strings;
            }

            uint8_t* data = (uint8_t*)mmap(nullptr, (size_t)file_size,
                PROT_READ, MAP_PRIVATE, fd, 0);
            close(fd);
            if (data == MAP_FAILED) {
                LOGE("Could not map game executable");
                goto cleanup_strings;
            }

            pe_context_t ctx;
            if (pe_load(data, (size_t)file_size, &ctx) != 0) {
                LOGE("PE32+ image parsing failed");
                munmap(data, (size_t)file_size);
                goto cleanup_strings;
            }

            uint8_t* base = (uint8_t*)mmap(
                (void*)(uintptr_t)ctx.image_base_full,
                ctx.size_of_image,
                PROT_READ | PROT_WRITE | PROT_EXEC,
                MAP_PRIVATE | MAP_ANONYMOUS,
                -1, 0);

            if (base == MAP_FAILED) {
                base = (uint8_t*)mmap(nullptr, ctx.size_of_image,
                    PROT_READ | PROT_WRITE | PROT_EXEC,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            }

            if (base == MAP_FAILED) {
                LOGE("Could not allocate PE image memory");
                pe_free(&ctx);
                munmap(data, (size_t)file_size);
                goto cleanup_strings;
            }

            memset(base, 0, ctx.size_of_image);
            memcpy(base, data, ctx.size_of_headers);
            for (size_t i = 0; i < ctx.num_sections; i++) {
                const struct pe_section* section = &ctx.sections[i];
                if (section->size_of_raw_data) {
                    memcpy(base + section->virtual_address,
                        section->data, section->size_of_raw_data);
                }
            }

            ctx.mapped_base = base;

            if (pe_apply_relocations(&ctx, base) != 0) {
                LOGE("PE relocation failed or required relocations are absent");
                munmap(base, ctx.size_of_image);
                pe_free(&ctx);
                munmap(data, (size_t)file_size);
                goto cleanup_strings;
            }

            const int imports_result = pe_resolve_imports(
                &ctx,
                [](const char* dll, const char* function) -> void* {
                    if (!dll || !function)
                        return nullptr;

                    if (strcasecmp(dll, "dxgi.dll") == 0 ||
                        strcasecmp(dll, "d3d11.dll") == 0 ||
                        strcasecmp(dll, "d3d10core.dll") == 0) {
                        return dxvk_resolve_graphics_export(dll, function);
                    }

                    if (strcasecmp(dll, "kernel32.dll") == 0 ||
                        strcasecmp(dll, "kernelbase.dll") == 0) {
                        return kernel32_get_export(function);
                    }

                    if (strcasecmp(dll, "ntdll.dll") == 0) {
                        return ntdll_get_export(function);
                    }

                    return nullptr;
                });

            if (imports_result != 0) {
                LOGE("PE import resolution failed; refusing to enter image");
                munmap(base, ctx.size_of_image);
                pe_free(&ctx);
                munmap(data, (size_t)file_size);
                goto cleanup_strings;
            }

            pe_run_tls_callbacks(&ctx, base, 1);

            /* NOTE: This is only valid for native ARM64 PE images. An x64
             * Windows game still requires an x86-64 instruction translator.
             */
            typedef int (*entry_fn)(void*, uint32_t, void*);
            entry_fn entry = (entry_fn)(base + ctx.entry_point_rva);
            result = entry(base, 1, nullptr);

            LOGI("Game exited: %d", result);
            munmap(base, ctx.size_of_image);
            pe_free(&ctx);
            munmap(data, (size_t)file_size);
        }

cleanup_strings:
        env->ReleaseStringUTFChars(gamePath, game_path);
        env->ReleaseStringUTFChars(prefixPath, prefix_path);
        if (g_activity) {
            env->DeleteGlobalRef(g_activity);
            g_activity = nullptr;
        }
        return result;
    }

    JNIEXPORT jboolean JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeSetEncoderSurface(
        JNIEnv* env, jobject, jobject surface) {
        ANativeWindow* window = nullptr;

        if (surface != nullptr) {
            window = ANativeWindow_fromSurface(env, surface);
            if (window == nullptr) {
                LOGE("Could not obtain ANativeWindow from encoder Surface");
                return JNI_FALSE;
            }
        }

        dxvkSetAndroidNativeWindow(window);

        if (window != nullptr)
            ANativeWindow_release(window);

        return JNI_TRUE;
    }

    JNIEXPORT void JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeInjectHaptic(
        JNIEnv*, jobject, jstring, jint, jfloat, jlong) {}
    JNIEXPORT jboolean JNICALL Java_com_androidvrhost_windows_Win32CoreBridge_nativeGetGameStatus(
        JNIEnv*, jobject, jstring) { return JNI_FALSE; }
}

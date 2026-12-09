#!/usr/bin/env python3
"""Verify WineActivity's process-local Vulkan window ownership and host encoder IPC."""
from pathlib import Path
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: verify_wine_android_wsi.py REPOSITORY_ROOT WINE_SOURCE")

root = Path(sys.argv[1])
wine = Path(sys.argv[2])
files = {
    "wsi": wine / "dlls/wineandroid.drv/vulkan.c",
    "driver_makefile": wine / "dlls/wineandroid.drv/Makefile.in",
    "driver_init": wine / "dlls/wineandroid.drv/init.c",
    "wine_vulkan_header": wine / "include/wine/vulkan.h",
    "activity": root / "app/src/main/java/org/winehq/wine/WineActivity.java",
    "manifest": root / "app/src/main/AndroidManifest.xml",
    "bridge": root / "app/src/main/cpp/runtime_bridge.cpp",
    "encoder": root / "app/src/main/java/com/androidvrhost/windows/QuestVideoEncoder.kt",
    "renderer": root / "app/src/main/java/com/androidvrhost/windows/QuestStereoFrameRenderer.kt",
    "main": root / "app/src/main/java/com/androidvrhost/windows/MainActivity.kt",
    "wine_vulkan_makefile": wine / "dlls/winevulkan/Makefile.in",
    "wine_vulkan_thunks": wine / "dlls/winevulkan/vulkan_thunks.c",
    "wine_broker": wine / "dlls/winevulkan/apcvr_gpu_broker.c",
    "wine_broker_header": wine / "dlls/winevulkan/apcvr_wine_gpu_broker.h",
    "wine_vulkan_public_header": wine / "dlls/winevulkan/apcvr_gpu_vulkan.h",
    "public_broker_header": root / "runtime/include/apcvr_gpu_broker.h",
    "public_vulkan_header": root / "runtime/include/apcvr_gpu_vulkan.h",
}
for name, path in files.items():
    if not path.is_file():
        raise SystemExit(f"Wine Android WSI source is missing ({name}): {path}")
src = {name: path.read_text() for name, path in files.items()}

def require(name, fragments, label):
    missing = [item for item in fragments if item not in src[name]]
    if missing:
        raise SystemExit(
            f"Wine Android WSI contract is incomplete ({label}): " +
            ", ".join(repr(item) for item in missing)
        )

require("wsi", [
    "VK_KHR_android_surface", "vkCreateAndroidSurfaceKHR",
    "get_client_window(hwnd)", "release_ioctl_window(surface->window)",
    "ANDROID_VulkanInit", "p_vulkan_surface_create",
    "p_vkGetPhysicalDeviceQueueFamilyProperties", "VK_QUEUE_GRAPHICS_BIT",
    "has_client_surface(hwnd)", "nanosleep(&delay, NULL)", "#include <time.h>",
], "Wine Android Vulkan WSI")
require("driver_makefile", ["vulkan.c"], "driver source registration")
require("driver_init", [".pVulkanInit = ANDROID_VulkanInit"], "Wine Vulkan driver registration")
require("wine_vulkan_header", ["USE_VK_EXT(VK_KHR_android_surface)"], "Android surface extension")
require("activity", [
    "wine_surface_changed( hwnd, client_surface, true )",
    "wine_surface_changed( hwnd, window_surface, false )",
    "if (previous != null) previous.release();",
], "WineActivity Surface lifecycle")
require("manifest", ['android:process=":wine"'], "isolated Wine process")
require("bridge", [
    "Java_com_androidvrhost_windows_Win32CoreBridge_nativeOpenOpenXrFrameReader",
    "Java_com_androidvrhost_windows_Win32CoreBridge_nativeReadOpenXrFrame",
], "host-process shared-frame IPC")
require("encoder", ["createInputSurface()"], "host MediaCodec input Surface")
require("renderer", ["eglCreateWindowSurface", "eglSwapBuffers"], "host EGL compositor")
require("main", ["apcvr_quest_frame_file", "gpuBrokerSocket", "startStereoFrameInput("], "hybrid frame handoff")
require("wine_vulkan_makefile", ["apcvr_gpu_broker.c", "-ldl"], "Wine Vulkan broker source registration")
require("wine_vulkan_thunks", [
    "apcvr_wine_gpu_broker.h", "apcvr_wine_gpu_broker_init()",
    "apcvr_wine_gpu_broker_shutdown()", "apcvr_wine_gpu_broker_create_device()",
], "Wine Vulkan broker lifetime")
require("wine_broker", [
    'dlopen("libapcvr_gpu_broker.so"', "apcvr_gpu_broker_connect_from_environment",
    "apcvr_gpu_broker_disconnect", "apcvr_gpu_broker_publish_frame",
    "apcvr_import_hardware_buffer_to_vulkan", "VK_ANDROID_external_memory_android_hardware_buffer",
    "VK_KHR_external_semaphore_fd", "APCVR_GPU_BROKER_SOCKET",
], "Wine Unix-side broker client")
require("wine_broker_header", [
    "apcvr_wine_gpu_broker_client", "apcvr_wine_gpu_broker_publish_frame",
    "apcvr_wine_gpu_broker_import_vulkan", "apcvr_wine_gpu_broker_create_device",
], "Wine broker access API")
require("public_vulkan_header", [
    "apcvr_import_hardware_buffer_to_vulkan",
    "apcvr_destroy_vulkan_hardware_buffer",
], "public Vulkan AHardwareBuffer API")
require("wine_vulkan_public_header", [
    "apcvr_import_hardware_buffer_to_vulkan",
], "Wine Vulkan AHardwareBuffer declarations")
require("public_broker_header", [
    "apcvr_gpu_broker_publish_frame", "apcvr_gpu_broker_acquire_frame",
    "apcvr_gpu_broker_release_frame", "apcvr_gpu_broker_wait_buffer",
], "public broker producer/consumer API")

if "apcvr_acquire_encoder_window" in src["wsi"] or "nativeSetEncoderSurface" in src["bridge"]:
    raise SystemExit("A raw host-process encoder Surface/native pointer must not cross into WineActivity.")
if "ANativeWindow" in src["bridge"]:
    raise SystemExit("Host JNI bridge must not export a process-local ANativeWindow to Wine.")

print("Wine Vulkan loads the APCVR broker C ABI; the host compositor supports GPU frames with APCX fallback.")

#!/usr/bin/env python3
"""Verify Wine's Android WSI, GPU broker ABI, and host encoder IPC contract."""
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
    "gpu_ipc": root / "app/src/main/cpp/gpu_broker_ipc.h",
    "gpu_client": root / "app/src/main/cpp/gpu_broker_client.cpp",
    "gpu_server": root / "app/src/main/cpp/gpu_broker_server.cpp",
    "public_gpu_bridge_header": root / "runtime/include/apcvr_gpu_bridge.h",
    "wine_gpu_bridge_patch": root / "runtime/patches/patch_wine_gpu_bridge.py",
    "wine_gpu_bridge_export": wine / "dlls/winevulkan/loader.c",
    "wine_gpu_bridge_unix": wine / "dlls/winevulkan/vulkan.c",
    "wine_gpu_bridge_thunks": wine / "dlls/winevulkan/loader_thunks.h",
    "wine_gpu_bridge_table": wine / "dlls/winevulkan/vulkan_thunks.c",
    "wine_gpu_bridge_spec": wine / "dlls/winevulkan/winevulkan.spec",
    "android_vulkan_source": root / "app/src/main/cpp/android_gpu_buffer_vulkan.cpp",
    "android_vulkan_header": root / "app/src/main/cpp/android_gpu_buffer_vulkan.h",
    "openxr_provider": root / "runtime/openxr_provider/provider.cpp",
    "openxr_gpu_producer": root / "runtime/openxr_provider/gpu_frame_producer.inc",
    "dxvk_interop_header": root / "runtime/openxr_provider/dxvk_vulkan_interop.h",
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
    "#pragma makedep unix", 'dlopen("libapcvr_gpu_broker.so"', "apcvr_gpu_broker_connect_from_environment",
    "apcvr_gpu_broker_disconnect", "apcvr_gpu_broker_publish_frame",
    "apcvr_import_hardware_buffer_to_vulkan",
    "apcvr_vulkan_create_sync_fd_semaphore",
    "apcvr_vulkan_export_sync_fd", "apcvr_vulkan_import_sync_fd",
    "VK_ANDROID_external_memory_android_hardware_buffer",
    "VK_KHR_external_semaphore_fd", "VK_EXT_queue_family_foreign", "APCVR_GPU_BROKER_SOCKET", "apcvr_gpu_broker_try_wait_buffer",
], "Wine Unix-side broker client")
require("wine_gpu_bridge_patch", [
    "apcvrGpuBrokerCall", "unix_apcvr_gpu_broker_call",
    "APCVR_GPU_BRIDGE_ALLOCATE_RGBA8", "APCVR_GPU_BRIDGE_PUBLISH",
    "APCVR_GPU_BRIDGE_WAIT", "APCVR_GPU_BRIDGE_TRY_WAIT", "APCVR_GPU_BRIDGE_RELEASE", "APCVR_GPU_BRIDGE_CAP_FOREIGN_QUEUE",
], "Wine PE-to-Unix bridge patch")
require("public_gpu_bridge_header", [
    "APCVR_GPU_BRIDGE_VERSION", "ApcvrGpuBridgeRequest",
    "physical_device", "left_image", "right_image", "producer_semaphore",
    "output_image", "queue_family", "left_layout", "right_layout", "sizeof(ApcvrGpuBridgeRequest) == 136", "APCVR_GPU_BRIDGE_CAP_FOREIGN_QUEUE",
], "versioned PE/Unix bridge ABI")
require("wine_gpu_bridge_export", [
    "NTSTATUS WINAPI apcvrGpuBrokerCall", "UNIX_CALL(apcvr_gpu_broker_call",
], "ARM64EC PE export")
require("wine_gpu_bridge_unix", [
    "NTSTATUS apcvr_gpu_broker_call", "apcvr_wine_gpu_broker_allocate_target",
    "offsetof(struct apcvr_gpu_broker_call_params, physical_device)", "params->reserved[3]",
    "vulkan_physical_device_from_handle", "vulkan_device_from_handle",
    "vulkan_semaphore_from_handle", "host.physical_device", "host.device",
    "host.semaphore",
    "apcvr_wine_gpu_broker_publish_semaphore", "APCVR_GPU_BRIDGE_QUERY",
], "Wine Unix-side bridge dispatcher")
require("wine_gpu_bridge_thunks", [
    "unix_apcvr_gpu_broker_call", "struct apcvr_gpu_broker_call_params",
], "Wine unixlib call ID and fixed-width request")
require("wine_gpu_bridge_table", [
    "apcvr_gpu_broker_call,",
], "Wine Unix call table registration")
require("wine_gpu_bridge_spec", [
    "@ stdcall apcvrGpuBrokerCall(ptr)",
], "Wine PE export table")

require("openxr_provider", [
    "IID_IDXGIVkInteropDevice1", "GetVulkanHandles",
    "GetSubmissionQueue1", "publish_projection_gpu", "APCVR_GPU_BRIDGE_ALLOCATE_RGBA8",
    "publish_projection(session, projection)", "XR_KHR_D3D12_ENABLE_EXTENSION_NAME", "XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME",
    "xrGetD3D12GraphicsRequirementsKHR", "xrCreateVulkanInstanceKHR",
    "xrCreateVulkanDeviceKHR", "xrGetVulkanGraphicsDevice2KHR",
    "xrGetVulkanGraphicsRequirements2KHR", "copy_eye_d3d12", "copy_eye_vulkan",
    "publish_projection_gpu_vulkan",
    "release_gpu_resources(session)",
], "OpenXR D3D11 session Vulkan interop and fallback")
require("openxr_gpu_producer", [
    "GetVulkanImageInfo", "VK_IMAGE_USAGE_TRANSFER_SRC_BIT",
    "VK_QUEUE_FAMILY_FOREIGN_EXT", "vkCmdCopyImage",
    "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL",
    "APCVR_GPU_BRIDGE_PUBLISH", "APCVR_GPU_BRIDGE_TRY_WAIT",
], "DXVK stereo GPU frame producer")
require("dxvk_interop_header", [
    "IDXGIVkInteropSurface", "IDXGIVkInteropDevice1",
    "GetVulkanImageInfo", "LockSubmissionQueue",
], "DXVK interop COM ABI")
require("wine_broker_header", [
    "apcvr_wine_gpu_broker_allocate_rgba8", "apcvr_wine_gpu_broker_publish_frame",
    "apcvr_wine_gpu_broker_import_vulkan", "apcvr_wine_gpu_broker_create_device",
    "apcvr_wine_gpu_broker_create_sync_fd_semaphore",
    "apcvr_wine_gpu_broker_export_sync_fd",
    "apcvr_wine_gpu_broker_import_sync_fd",
    "apcvr_wine_gpu_broker_device_supports_external", "apcvr_wine_gpu_broker_try_wait_buffer",
], "Wine broker access API")
require("public_vulkan_header", [
    "apcvr_import_hardware_buffer_to_vulkan",
    "apcvr_vulkan_hardware_buffer_image",
    "apcvr_destroy_vulkan_hardware_buffer",
    "apcvr_vulkan_create_sync_fd_semaphore",
    "apcvr_vulkan_export_sync_fd",
    "apcvr_vulkan_import_sync_fd",
], "public Vulkan AHardwareBuffer and sync-file API")
require("gpu_ipc", [
    "APCVR_GPU_IPC_VERSION = 2", "APCVR_GPU_IPC_TRY_WAIT_BUFFER",
], "version-2 nonblocking broker IPC")
require("gpu_client", [
    "apcvr_gpu_broker_try_wait_buffer", "APCVR_GPU_IPC_TRY_WAIT_BUFFER",
], "nonblocking broker client")
require("gpu_server", [
    "try_wait_until_buffer_reusable", "APCVR_GPU_IPC_TRY_WAIT_BUFFER",
], "nonblocking broker server poll")
require("android_vulkan_source", [
    "VkImageUsageFlags usage",
    "apcvr_vulkan_hardware_buffer_image",
    "apcvr_destroy_vulkan_hardware_buffer",
    "VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT",
    "VK_SEMAPHORE_IMPORT_TEMPORARY_BIT",
], "Android Vulkan implementation")
require("android_vulkan_header", [
    "VkImageUsageFlags usage",
    "apcvr_vulkan_create_sync_fd_semaphore",
    "apcvr_vulkan_export_sync_fd",
    "apcvr_vulkan_import_sync_fd",
], "Android Vulkan declarations")
require("wine_vulkan_public_header", [
    "apcvr_import_hardware_buffer_to_vulkan",
    "apcvr_vulkan_export_sync_fd",
], "Wine Vulkan public declarations")
require("public_broker_header", [
    "apcvr_gpu_broker_publish_frame", "apcvr_gpu_broker_acquire_frame",
    "apcvr_gpu_broker_release_frame", "apcvr_gpu_broker_wait_buffer",
    "apcvr_gpu_broker_try_wait_buffer",
], "public broker producer/consumer API")

if "ANativeWindow" in src["bridge"]:
    raise SystemExit("Host JNI bridge must not export a process-local ANativeWindow to Wine.")

print("Wine Vulkan broker ABI exposes AHardwareBuffer imports and Vulkan sync-file semaphore helpers.")
print("D3D11 GPU-direct, D3D12 readback, and Vulkan 2 GPU-direct OpenXR source paths are integrated; device validation remains outstanding.")

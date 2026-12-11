#!/usr/bin/env python3
"""Check the phone OpenXR -> shared frame -> EGL -> MediaCodec source contract."""
from pathlib import Path
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: verify_openxr_presentation_contract.py REPOSITORY_ROOT")

root = Path(sys.argv[1])
files = {
    "provider": root / "runtime/openxr_provider/provider.cpp",
    "gpu_producer": root / "runtime/openxr_provider/gpu_frame_producer.inc",
    "dxvk_interop": root / "runtime/openxr_provider/dxvk_vulkan_interop.h",
    "gpu_bridge_header": root / "runtime/include/apcvr_gpu_bridge.h",
    "renderer": root / "app/src/main/java/com/androidvrhost/windows/QuestStereoFrameRenderer.kt",
    "encoder": root / "app/src/main/java/com/androidvrhost/windows/QuestVideoEncoder.kt",
    "bridge": root / "app/src/main/cpp/runtime_bridge.cpp",
    "activity": root / "app/src/main/java/com/androidvrhost/windows/MainActivity.kt",
    "wine_activity": root / "app/src/main/java/org/winehq/wine/WineActivity.java",
    "manifest": root / "runtime/openxr_provider/runtime.json",
}
for path in files.values():
    if not path.is_file():
        raise SystemExit(f"OpenXR presentation source is missing: {path}")
src = {name: path.read_text() for name, path in files.items()}

def require(name, fragments, label):
    missing = [fragment for fragment in fragments if fragment not in src[name]]
    if missing:
        raise SystemExit(
            f"OpenXR presentation contract is incomplete ({label}): " +
            ", ".join(repr(item) for item in missing)
        )

# GPU producer: actual DXVK D3D11 swapchain images are copied on the DXVK queue
# into broker-owned AHardwareBuffer images and published with sync-file fences.
require("gpu_producer", [
    "GetVulkanImageInfo", "GetSubmissionQueue", "LockSubmissionQueue",
    "VK_IMAGE_USAGE_TRANSFER_SRC_BIT", "VK_QUEUE_FAMILY_FOREIGN_EXT",
    "VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL", "vkCmdCopyImage",
    "APCVR_GPU_BRIDGE_PUBLISH", "APCVR_GPU_BRIDGE_TRY_WAIT", "producerSemaphore",
], "DXVK eye-image GPU producer")
require("dxvk_interop", [
    "IDXGIVkInteropSurface", "GetVulkanImageInfo",
    "IDXGIVkInteropDevice1", "LockSubmissionQueue",
], "pinned DXVK interop ABI")
require("gpu_producer", [
    "publish_projection_gpu_vulkan", "VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL",
    "VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL", "VK_QUEUE_FAMILY_FOREIGN_EXT",
    "APCVR_GPU_BRIDGE_TRY_WAIT", "completionFence", "wait_and_destroy_slot_fence",
], "Vulkan 2 GPU-direct producer")
require("provider", [
    "initialize_vk_swapchain_image", "vkCreateImage", "vkAllocateMemory",
    "vkCmdCopyImageToBuffer", "VK_MEMORY_PROPERTY_HOST_COHERENT_BIT",
    "copy_eye_d3d12", "D3D12_RESOURCE_STATE_COPY_SOURCE", "wait_for_swapchain_gpu_usage",
], "Vulkan swapchain allocation and D3D12 readback fallback")
require("gpu_bridge_header", [
    "APCVR_GPU_BRIDGE_VERSION", "ApcvrGpuBridgeRequest",
], "PE-to-Unix broker ABI")

# CPU fallback remains available if the interop path or target-device format
# requirements are unavailable.
require("provider", [
    "struct SharedFrameHeader", "static_assert(sizeof(SharedFrameHeader) == 40",
    "D3D11_USAGE_STAGING", "D3D11_CPU_ACCESS_READ", "CopySubresourceRegion",
    "D3D11_MAP_READ", "publish_projection", "InterlockedIncrement(&header->sequence)",
    "eyeWidth * 2", "info->arraySize > 2",
    "left.subImage.swapchain->session != session",
    "right.subImage.swapchain->session != session",
    "publish_projection(session", "APCVR_GPU_BRIDGE_ALLOCATE_RGBA8",
], "OpenXR D3D11 frame producer")

# Native reader: same header size, bounded copy and sequence recheck.
require("bridge", [
    "kOpenXrFrameHeaderBytes = 40", "nativeOpenOpenXrFrameReader",
    "nativeReadOpenXrFrame", "__atomic_load_n(&header->sequence",
    "header->frame_id", "GetDirectBufferCapacity",
], "shared frame JNI reader")

# EGL compositor and MediaCodec surface encoder.
require("renderer", [
    "FRAME_HEADER_BYTES = 40", "FILE_BYTES = FRAME_HEADER_BYTES + MAX_FRAME_BYTES",
    "eglCreateWindowSurface", "eglMakeCurrent", "eglBindAPI", "eglPresentationTimeANDROID", "glTexImage2D",
    "glTexSubImage2D", "eglSwapBuffers", "openOpenXrFrameReader",
    "closeOpenXrFrameReader",
], "EGL frame compositor")
require("encoder", [
    "COLOR_FormatSurface", "createInputSurface", "dequeueOutputBuffer",
    "onEncodedFrame",
], "MediaCodec encoder")
require("activity", [
    "QuestVideoEncoder.start(3664, 1920", "startStereoFrameInput(framePath)",
    "startWineActivity",
], "host startup order")
require("wine_activity", ["APCVR_QUEST_FRAME_FILE"], "Wine provider frame-file environment")
require("provider", [
    "XR_KHR_D3D11_ENABLE_EXTENSION_NAME", "XR_KHR_D3D12_ENABLE_EXTENSION_NAME",
    "XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME", "XR_TYPE_GRAPHICS_BINDING_D3D12_KHR",
    "XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR", "xrGetD3D12GraphicsRequirementsKHR",
    "xrCreateVulkanInstanceKHR", "xrCreateVulkanDeviceKHR",
    "xrGetVulkanGraphicsDevice2KHR", "xrGetVulkanGraphicsRequirements2KHR",
    "copy_eye_d3d12", "copy_eye_vulkan", "publish_projection_gpu_vulkan",
    "D3D12_RESOURCE_STATE_RENDER_TARGET", "VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL",
], "D3D11, D3D12 and Vulkan OpenXR bindings")
require("manifest", ['"library_path": "openxr_apcvr.dll"', '"api_version": "1.0"'], "OpenXR runtime manifest")

teardown = src["provider"].index("release_gpu_resources(session);")
swapchain_release = src["provider"].index("release_swapchain(swapchain);", teardown)
unload_bridge = src["provider"].index("unload_gpu_bridge(session);", swapchain_release)
if not teardown < swapchain_release < unload_bridge:
    raise SystemExit("OpenXR teardown must retire GPU frames before destroying swapchains and unloading Wine Vulkan")

if "ANativeWindow" in src["provider"] or "MediaCodec" in src["provider"]:
    raise SystemExit("OpenXR provider must not access the host-process MediaCodec/ANativeWindow.")
if "attachNativeWindow" in src["encoder"] or "nativeSetEncoderSurface" in src["bridge"]:
    raise SystemExit("Cross-process encoder-surface JNI ownership must remain removed.")

gpu_call = files["provider"].read_text().find("framePublished = publish_projection_gpu(session, projection)")
cpu_call = files["provider"].read_text().find("framePublished = publish_projection(session, projection)")
if gpu_call < 0 or cpu_call < 0 or gpu_call >= cpu_call:
    raise SystemExit("OpenXR xrEndFrame must attempt the GPU producer before APCX fallback")

producer_source = files["gpu_producer"].read_text()
if producer_source.count("FlushRenderingCommands()") < 3:
    raise SystemExit("DXVK command stream must be flushed around the external image copy")
if "const uint64_t frameId = ++session->gpuFrameId" not in producer_source:
    raise SystemExit("GPU ring must advance even when a slot is busy")

print("OpenXR D3D11, D3D12, and Vulkan 2 graphics binding source contracts are present.")
print("D3D12 uses a fenced readback fallback; Vulkan has a Vulkan 2 GPU-direct producer and staging fallback.")

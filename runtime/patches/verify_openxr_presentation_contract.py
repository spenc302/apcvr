#!/usr/bin/env python3
"""Check the phone OpenXR -> shared frame -> EGL -> MediaCodec source contract."""
from pathlib import Path
import re
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: verify_openxr_presentation_contract.py REPOSITORY_ROOT")

root = Path(sys.argv[1])
provider = root / "runtime/openxr_provider/provider.cpp"
renderer = root / "app/src/main/java/com/androidvrhost/windows/QuestStereoFrameRenderer.kt"
encoder = root / "app/src/main/java/com/androidvrhost/windows/QuestVideoEncoder.kt"
bridge = root / "app/src/main/cpp/runtime_bridge.cpp"
activity = root / "app/src/main/java/com/androidvrhost/windows/MainActivity.kt"
wine_activity = root / "app/src/main/java/org/winehq/wine/WineActivity.java"
manifest = root / "runtime/openxr_provider/runtime.json"

for path in (provider, renderer, encoder, bridge, activity, wine_activity, manifest):
    if not path.is_file():
        raise SystemExit(f"OpenXR presentation source is missing: {path}")

p = provider.read_text()
r = renderer.read_text()
e = encoder.read_text()
b = bridge.read_text()
a = activity.read_text()
w = wine_activity.read_text()
m = manifest.read_text()

def require(source, pattern, label, flags=0):
    if not re.search(pattern, source, flags):
        raise SystemExit(f"OpenXR presentation contract is incomplete: {label}")

# Producer: OpenXR D3D11 swapchains are copied into a bounded CPU-readable RGBA frame.
require(p, r"struct SharedFrameHeader\\s*\\{[^}]*sequence[^}]*magic[^}]*width[^}]*height[^}]*byteCount[^}]*frameId[^}]*\\}", "40-byte shared frame header")
require(p, r"static_assert\\(sizeof\\(SharedFrameHeader\\)\\s*==\\s*40", "shared frame header size")
require(p, r"D3D11_USAGE_STAGING", "D3D11 CPU staging texture")
require(p, r"D3D11_CPU_ACCESS_READ", "CPU-readable staging texture")
require(p, r"CopySubresourceRegion", "GPU-to-staging copy")
require(p, r"Map\\(\\s*staging", "staging texture readback")
require(p, r"publish_projection", "stereo projection publication")
require(p, r"InterlockedIncrement\\(&header->sequence\\)", "cross-process frame sequence protocol")
require(p, r"eyeWidth\\s*\\*\\s*2", "side-by-side stereo packing")
require(p, r"info->arraySize\\s*>\\s*2", "two-eye array-slice bound")

# Native reader: use the exact same 40-byte header and recheck sequence after copy.
require(b, r"kOpenXrFrameHeaderBytes\\s*=\\s*40", "native frame header size")
require(b, r"nativeOpenOpenXrFrameReader", "JNI shared-file reader open")
require(b, r"nativeReadOpenXrFrame", "JNI frame copy")
require(b, r"__atomic_load_n\\(&header->sequence", "native reader sequence acquire")
require(b, r"header->frame_id", "native reader frame ID")
require(b, r"GetDirectBufferCapacity", "direct-buffer capacity validation")

# EGL compositor: render the frame into the MediaCodec input surface.
require(r, r"eglCreateWindowSurface", "EGL window surface")
require(r, r"eglMakeCurrent", "EGL current context")
require(r, r"glTexImage2D", "first-frame texture upload")
require(r, r"glTexSubImage2D", "subsequent-frame texture upload")
require(r, r"eglSwapBuffers", "MediaCodec surface presentation")
require(r, r"openOpenXrFrameReader", "JNI frame-reader hookup")
require(r, r"closeOpenXrFrameReader", "JNI frame-reader cleanup")
require(e, r"COLOR_FormatSurface", "MediaCodec surface-input encoder")
require(e, r"createInputSurface", "MediaCodec input Surface creation")
require(e, r"dequeueOutputBuffer", "MediaCodec output drain")
require(e, r"onEncodedFrame", "encoded frame delivery")
require(a, r"QuestVideoEncoder\\.start\\(3664,\\s*1920", "stereo encoder startup")
require(a, r"startStereoFrameInput\\(framePath\\)", "EGL renderer startup")
require(a, r"startWineActivity", "Wine process starts after presentation setup")
require(w, r"APCVR_QUEST_FRAME_FILE", "Wine OpenXR provider frame-file environment")

# The current provider intentionally advertises D3D11 only. The Android
# MediaCodec surface remains owned by the host process, not WineActivity.
require(m, r"XR_KHR_D3D11_enable", "D3D11 runtime manifest")
require(p, r"XR_KHR_D3D11_ENABLE_EXTENSION_NAME", "D3D11 OpenXR binding")
if "ANativeWindow" in p or "MediaCodec" in p:
    raise SystemExit("OpenXR provider must not access the host process MediaCodec/ANativeWindow directly.")
if "attachNativeWindow" in e or "nativeSetEncoderSurface" in b:
    raise SystemExit("Cross-process encoder-surface JNI ownership must remain removed.")

print("OpenXR D3D11 -> shared RGBA frame -> EGL -> MediaCodec source contract is consistent.")
print("D3D12/Vulkan OpenXR graphics bindings remain separate future work.")

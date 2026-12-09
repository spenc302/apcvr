#!/usr/bin/env python3
"""Verify APCVR runtime bundle, Wine prefix and loader paths agree."""
from pathlib import Path
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: verify_runtime_layout.py REPOSITORY_ROOT")

root = Path(sys.argv[1])
paths = {
    "bundle": root / "runtime/build_runtime_bundle.sh",
    "prefix_script": root / "runtime/configure_prefix_arm64ec.sh",
    "bridge": root / "app/src/main/cpp/runtime_bridge.cpp",
    "main": root / "app/src/main/java/com/androidvrhost/windows/MainActivity.kt",
    "wine_activity": root / "app/src/main/java/org/winehq/wine/WineActivity.java",
    "bridge_api": root / "app/src/main/java/com/androidvrhost/windows/Win32CoreBridge.kt",
    "wine_build": root / "runtime/build_android_bionic_wine.sh",
    "fex_build": root / "runtime/build_fex_modules.sh",
    "dxvk_build": root / "runtime/build_dxvk_arm64ec.sh",
    "vkd3d_build": root / "runtime/build_vkd3d_arm64ec.sh",
    "gpu_broker": root / "app/src/main/cpp/android_gpu_buffer_broker.cpp",
    "gpu_broker_header": root / "app/src/main/cpp/android_gpu_buffer_broker.h",
    "gpu_broker_api": root / "app/src/main/java/com/androidvrhost/windows/AndroidGpuBufferBroker.kt",
    "openxr_provider": root / "runtime/openxr_provider/provider.cpp",
    "gpu_ipc": root / "app/src/main/cpp/gpu_broker_ipc.h",
    "gpu_server": root / "app/src/main/cpp/gpu_broker_server.cpp",
    "gpu_client": root / "app/src/main/cpp/gpu_broker_client.cpp",
    "gpu_cmake": root / "app/src/main/cpp/CMakeLists.txt",
    "gpu_client_jni": root / "app/src/main/cpp/gpu_broker_client_jni.cpp",
    "gpu_client_api": root / "app/src/main/cpp/gpu_broker_client.h",
    "gpu_client_kotlin": root / "app/src/main/java/com/androidvrhost/windows/AndroidGpuBufferClient.kt",
    "gpu_renderer": root / "app/src/main/java/com/androidvrhost/windows/QuestGpuFrameRenderer.kt",
    "stereo_renderer": root / "app/src/main/java/com/androidvrhost/windows/QuestStereoFrameRenderer.kt",
    "video_encoder": root / "app/src/main/java/com/androidvrhost/windows/QuestVideoEncoder.kt",
}
for name, path in paths.items():
    if not path.is_file():
        raise SystemExit(f"Runtime layout source is missing ({name}): {path}")
src = {name: path.read_text() for name, path in paths.items() if name != "fex_loader_patch"}

required_dlls = (
    "libarm64ecfex.dll", "libwow64fex.dll",
    "dxgi.dll", "d3d8.dll", "d3d9.dll", "d3d10.dll",
    "d3d10core.dll", "d3d11.dll", "d3d12.dll", "d3d12core.dll",
    "openxr_apcvr.dll", "openxr_apcvr.json",
)
for name in ("bundle", "prefix_script", "bridge", "main"):
    content = src[name]
    missing = [dll for dll in required_dlls if dll not in content]
    if missing:
        raise SystemExit(f"{name} is missing runtime DLL entries: " + ", ".join(missing))

# The runtime archive stores PE DLLs in one importable directory. Prefix
# initialization copies that directory to system32, where Wine's ARM64EC
# loader explicitly requests the FEX BT module.
for label, fragment in (
    ("bridge_api", "nativeSetNativeLibraryDirectory"),
    ("bridge_api", "context.applicationInfo.nativeLibraryDir"),
    ("bridge", "nativeSetNativeLibraryDirectory"),
    ("bridge", "g_app_native_library_dir"),
    ("wine_activity", "nativeLibraryPath"),
    ("wine_activity", "inheritedLibraryPath"),
    ("bundle", ' "$BUNDLE/lib/apcvr-dlls"'),
    ("bundle", '"format": 2'),
    ("bundle", '"runtime_layout": {'),
    ("bundle", 'verify_runtime_bundle.py'),
    ("main", 'JSONObject(manifestFile.readText())'),
    ("main", 'manifest.optString("windows_abi") == "ARM64EC"'),
    ("main", 'manifest.getJSONArray("required_files")'),
    ("main", 'apcvr-runtime-backup'),
    ("wine_activity", 'requiredPrefixModules'),
    ("wine_activity", '"libarm64ecfex.dll"'),
    ("bridge", 'std::getenv("LD_LIBRARY_PATH")'),
    ("bundle", 'copy_dll "$FEX/build-arm64ec" libarm64ecfex.dll'),
    ("bundle", 'copy_dll "$FEX/build-wow64" libwow64fex.dll'),
    ("bridge", '/ "lib" / "apcvr-dlls"'),
    ("bridge", '/ "windows" / "system32"'),
    ("bridge", '"HKEY_LOCAL_MACHINE\\\\Software\\\\Microsoft\\\\Wow64\\\\amd64"'),
    ("bridge", '"libarm64ecfex.dll"'),
    ("bridge", '"WINEDLLPATH"'),
    ("bridge", 'std::tolower(static_cast<unsigned char>(value))'),
    ("main", '"lib/apcvr-dlls/libarm64ecfex.dll"'),
    ("main", '"lib/apcvr-dlls/libwow64fex.dll"'),
    ("main", 'File(prefixSystem32, it).isFile'),
    ("prefix_script", 'SYSTEM32="$PREFIX/drive_c/windows/system32"'),
    ("prefix_script", 'libarm64ecfex.dll'),
    ("prefix_script", 'libwow64fex.dll'),
    ("prefix_script", 'install_all_dlls "$DXVK_ROOT"'),
    ("prefix_script", 'install_all_dlls "$VKD3D_ROOT"'),
    ("prefix_script", r'HKEY_LOCAL_MACHINE\Software\Microsoft\Wow64\amd64'),
    ("wine_activity", 'new File( getFilesDir(), "apcvr-runtime" )'),
    ("wine_activity", 'new File( dlldir, "aarch64-windows")'),
    ("wine_activity", 'env.put( "WINEDLLPATH"'),
    ("wine_build", 'return "/aarch64-windows";'),
    ("fex_build", 'build-arm64ec/usr/lib/wine/aarch64-windows'),
    ("dxvk_build", '--libdir=lib/wine/aarch64-windows'),
    ("vkd3d_build", '--libdir=lib/wine/aarch64-windows'),
    ("gpu_broker", "AHardwareBuffer_sendHandleToUnixSocket"),
    ("gpu_broker", "AHardwareBuffer_recvHandleFromUnixSocket"),
    ("gpu_broker", "eglCreateSyncKHR"),
    ("gpu_broker", "eglDupNativeFenceFDANDROID"),
    ("gpu_broker", "SCM_RIGHTS"),
    ("gpu_broker", "eglWaitSyncKHR"),
    ("gpu_broker_header", "apcvr_gpu_buffer_export_egl_fence"),
    ("gpu_broker_header", "apcvr_gpu_buffer_send_fence_fd"),
    ("gpu_broker_api", "exportCompletionFence"),
    ("gpu_broker_api", "waitForProducerFence"),
    ("openxr_provider", "XR_KHR_D3D11_ENABLE_EXTENSION_NAME"),
    ("openxr_provider", "D3D11_USAGE_STAGING"),
    ("openxr_provider", "D3D11_MAP_READ"),
    ("openxr_provider", "layerName[0] != "),
    ("gpu_ipc", "APCVR_GPU_IPC_VERSION = 1"),
    ("gpu_ipc", "APCVR_GPU_IPC_ALLOCATE_RGBA8"),
    ("gpu_ipc", "APCVR_GPU_IPC_PUBLISH_FRAME"),
    ("gpu_ipc", "APCVR_GPU_IPC_ACQUIRE_FRAME"),
    ("gpu_ipc", "APCVR_GPU_IPC_RELEASE_FRAME"),
    ("gpu_ipc", "APCVR_GPU_IPC_WAIT_BUFFER"),
    ("gpu_ipc", "sizeof(ApcvrGpuIpcMessage) == 48"),
    ("gpu_server", "SO_PEERCRED"),
    ("gpu_server", "apcvr_gpu_buffer_send_to_socket"),
    ("gpu_server", "APCVR_GPU_IPC_RELEASE_BUFFER"),
    ("gpu_server", "APCVR_GPU_IPC_IMPORT_BUFFER"),
    ("gpu_server", "g_client_threads"),
    ("gpu_server", "wait_until_buffer_reusable"),
    ("gpu_server", "consumer_fence_fd"),
    ("gpu_client", "apcvr_gpu_buffer_receive_from_socket"),
    ("gpu_client", "apcvr_gpu_broker_allocate_rgba8"),
    ("gpu_client", "apcvr_gpu_broker_import_buffer"),
    ("gpu_client", "apcvr_gpu_broker_publish_frame"),
    ("gpu_client", "apcvr_gpu_broker_acquire_frame"),
    ("gpu_client", "apcvr_gpu_broker_release_frame"),
    ("gpu_client", "apcvr_gpu_broker_wait_buffer"),
    ("gpu_cmake", "gpu_broker_server.cpp"),
    ("gpu_cmake", "gpu_broker_client.cpp"),
    ("gpu_cmake", "gpu_broker_client_jni.cpp"),
    ("gpu_client_jni", "apcvr_gpu_broker_import_buffer"),
    ("gpu_client_jni", "apcvr_gpu_buffer_adopt"),
    ("gpu_client_jni", "apcvr_gpu_buffer_import_as_texture"),
    ("gpu_client_jni", "apcvr_gpu_buffer_release_egl"),
    ("gpu_client_kotlin", "nativeImportBuffer"),
    ("gpu_client_kotlin", "nativeImportAsTexture"),
    ("gpu_client_kotlin", "EGL context-owning render thread"),
    ("gpu_client_kotlin", "releaseToProducer"),
    ("gpu_renderer", "eglSwapBuffers"),
    ("gpu_renderer", "waitForProducer"),
    ("gpu_renderer", "releaseToProducer"),
    ("stereo_renderer", "gpuSocketPath"),
    ("stereo_renderer", "gpuClient?.acquireFrame()"),
    ("stereo_renderer", "frame.waitForProducer()"),
    ("stereo_renderer", "APCX"),
    ("main", "gpuBrokerSocket"),
    ("main", "startStereoFrameInput"),
    ("video_encoder", "startGpuFrameInput"),
    ("gpu_client_api", "apcvr_gpu_broker_import_buffer"),
    ("bridge", "apcvr_gpu_broker_server_start"),
    ("bridge", "APCVR_GPU_BROKER_SOCKET"),
    ("wine_activity", "nativeStartGpuBroker"),
    ("wine_activity", "nativeStopGpuBroker"),
    ("wine_activity", '"APCVR_GPU_BROKER_SOCKET"'),
    ("gpu_client", "apcvr_gpu_broker_connect_from_environment"),
    ("gpu_server", "credentials.uid == getuid()"),
    ("gpu_server", "owned_buffers"),
):
    if fragment not in src[label]:
        raise SystemExit(f"Runtime path contract missing in {label}: {fragment}")

print("Runtime bundle, Wine prefix, ARM64EC loader and graphics DLL paths agree.")

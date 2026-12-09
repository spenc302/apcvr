# APCVR runtime integration contract

This document describes the source-level contract shared by the Android app,
Bionic Wine, FEX ARM64EC, graphics DLLs, and the phone-side OpenXR provider.

## ABI boundaries

| Layer | Required format | Loader |
|---|---|---|
| Android host, JNI bridge, Wine Unix side | Android ELF, AArch64, Bionic | Android dynamic linker |
| Windows game | x86-64 PE | Wine PE loader plus FEX ARM64EC |
| FEX translation module | Windows PE, ARM64EC | Wine ARM64EC loader |
| Wine Android driver | Windows PE, AArch64 | Wine's ARM64 Windows module path |
| DXVK, VKD3D-Proton, phone OpenXR provider | Windows PE, ARM64EC | Wine PE loader |
| Quest client | Android ELF / OpenXR | Quest Android runtime |

ARM64EC is not interchangeable with AArch64 PE or Android ELF. The experimental
WoW64 module is a separate AArch64 PE artifact and is not evidence of 32-bit
Windows compatibility.

## Canonical runtime paths

The bundle manifest (format 2) is the canonical layout declaration:

- `lib/wine/aarch64-unix`: Wine Unix/ELF modules.
- `lib/wine/aarch64-windows`: Wine's built-in Windows PE modules.
- `lib/apcvr-dlls`: project-provided Windows PE modules in the runtime ZIP.
- `drive_c/windows/system32`: installed native Windows DLLs in the prefix.

The prefix initializer copies FEX, graphics and OpenXR PE modules from
`lib/apcvr-dlls` into `system32`. Wine's ARM64EC loader selects
`libarm64ecfex.dll` through the AMD64 emulator registry value and resolves
that module from the prefix's Windows system directory.

## Environment contract

Both native prefix/helper launches and WineActivity use the same runtime root,
prefix root, Wine Unix/Windows module directories, and APK native-library
directory. `WINEDLLPATH` is for Wine module discovery; `LD_LIBRARY_PATH`
is for Android ELF dependencies. A Windows PE DLL must never be loaded with
Android `dlopen()`, and an Android ELF shared object must never be treated as
a Windows PE module.

The APK native-library directory is passed from `Win32CoreBridge.initialize()`
to the native bridge and retained alongside the inherited Android linker
search path. This prevents the native Wine helper processes from silently
losing APK-provided ELF dependencies when the bridge constructs a clean
environment.

## Graphics and headset path

The current game-facing Windows OpenXR provider is an ARM64EC DLL and
advertises `XR_KHR_D3D11_enable`. The current production path remains:

1. Game D3D11 calls enter the Wine-loaded ARM64EC graphics DLLs.
2. The phone-side OpenXR provider creates D3D11 stereo swapchains.
3. The provider copies released eye images into the APCX shared-frame file.
4. The Android EGL renderer consumes the side-by-side frame and submits it to
   the MediaCodec encoder input.
5. Encoded video is transported to the Quest client, which composes the two
   halves into its eye swapchains.

This is the implemented source design, not a claim of successful device
execution. The provider remains D3D11-only and uses CPU readback.

## Android GPU-buffer broker milestone

The Android app now has an initial native allocation/import primitive:

- `AndroidGpuBufferBroker.kt` owns a broker allocation and exposes an EGL
  texture import operation on the caller's current EGL context.
- `android_gpu_buffer_broker.cpp` allocates RGBA Android Hardware Buffers
  with GPU sampling and color-output usage, imports them as EGLImages, exposes
  a process-local acquired `AHardwareBuffer*` reference, and can transfer the
  buffer handle over an already-connected Unix-domain socket.
- `android_gpu_buffer_vulkan.cpp` imports the same allocation into an Android
  Vulkan device using `VK_ANDROID_external_memory_android_hardware_buffer` and
  dedicated image memory. The Vulkan device must have that extension enabled.
- The native library links Android EGL, GLESv2, and Vulkan.

The broker now also exposes EGL native-fence synchronization primitives:
- Export a completion fence after queued GL work as a sync-file FD.
- Import a received sync-file FD and enqueue an EGL server-side wait.
- Transfer fence FDs over an already-connected Unix-domain socket with
  `SCM_RIGHTS`, separately from AHardwareBuffer handle transfer.
- Kotlin exposes explicit producer-wait and completion-fence methods.

The Android launcher now owns a private Unix-domain socket at
`$TMPDIR/apcvr-gpu.sock`, mode 0600 and restricted to peers with the same
Android UID. Both the native `Win32CoreBridge` launch path and the Java
`WineActivity` launch path start and stop this service with the Wine session,
and pass its location as `APCVR_GPU_BROKER_SOCKET`.

The version-1 control protocol supports a hello/capability handshake,
RGBA8 AHardwareBuffer allocation, cross-client import by broker ID, and
per-client buffer release. The native client API can connect using the
launcher environment variable, request an allocation, receive its
AHardwareBuffer handle through Android's NDK Unix-socket handle transfer, and
release the allocation. A second client can import the same broker allocation
into the host process, adopt its acquired reference, and create an EGLImage / GL
texture on the host render thread. The service accepts concurrent producer and
consumer clients, tracks allocation ownership per producer, and reclaims
unreleased allocations when a client disconnects. Requests are bounded and
validated; one client cannot release another client's allocation. The client C ABI is exported by the standalone
`libapcvr_gpu_broker.so`, separate from the JNI launcher library. The APK native
library directory is already included in Wine's `LD_LIBRARY_PATH`, so a
Wine/FEX Unix-side module can `dlopen` this library or link against it. Stable
public headers are in `runtime/include/apcvr_gpu_broker.h` and
`runtime/include/apcvr_gpu_vulkan.h`.

The pinned Wine build now patches `dlls/winevulkan` to load
`libapcvr_gpu_broker.so` when a Vulkan instance is created, connect using
`APCVR_GPU_BROKER_SOCKET`, and release the client when the instance is
destroyed. When the broker is present, Wine also attempts to enable Android
AHardwareBuffer external memory and sync-file semaphore extensions on the host
Vulkan device; if the host rejects them, it retries the original device request
unchanged. Wine's adapter exposes broker allocation, frame publication,
buffer-reuse waits, and Vulkan AHardwareBuffer import helpers to the Unix-side
Vulkan module. The swapchain producer hook is still outstanding, so it does not
yet allocate or publish game swapchain frames.

The service now implements a three-entry pending-frame queue with
producer-completion fence handoff, host frame acquisition, consumer-completion
fence return, and bounded producer back-pressure before a buffer can be reused.
The producer wait returns `-EAGAIN` rather than stalling a game indefinitely
when the consumer is absent or behind. The
host-side `QuestStereoFrameRenderer` prefers acquired broker AHardwareBuffers,
waits on the producer fence in EGL, imports each buffer as a GL texture,
composites it into the MediaCodec input Surface, and returns a completion
fence to the producer. It retains the APCX CPU frame-file renderer as fallback. This avoids CPU pixel readback in the consumer path; the GLES
composition into the encoder Surface remains a GPU pass, so it is not literal
zero-copy.

The remaining gap is now the producer: the Windows OpenXR/DXVK/VKD3D graphics
path does not yet allocate or publish its rendered images through this client
protocol. The current OpenXR provider still publishes CPU-readback APCX frames,
so the new GPU consumer will remain idle until a graphics backend publishes
broker frames. The Android Vulkan importer remains a separate helper and is
not yet connected to DXVK/VKD3D. The EGL import requires the render thread's
EGL context to be current, and imported GL views must be destroyed on that
context-owning thread before their local reference is released.

## Remaining graphics work

The following are still required before claiming GPU-direct streaming:

1. Connect the Wine Vulkan broker client to the actual DXVK/VKD3D swapchain
   producer. Wine now loads and holds the C ABI client, but no graphics backend
   yet allocates broker images or publishes rendered frames.
2. Import the same allocation into the Vulkan device used by DXVK/VKD3D using
   `VK_ANDROID_external_memory_android_hardware_buffer`, with verified
   format/usage support on the Adreno driver.
3. Connect the existing frame-slot protocol to the actual Windows graphics
   producer, and add Vulkan external-semaphore import/export for Vulkan queues.
   The broker currently uses sync-file FDs for EGL/GL queues; do not treat that
   as Vulkan queue synchronization.
4. Implement and advertise `XR_KHR_D3D12_enable` only after a real D3D12
   device/queue/resource path can supply frames to the broker.
5. Implement and advertise `XR_KHR_vulkan_enable2` only after the Vulkan
   graphics binding, queue ownership, image lifetime, and synchronization
   paths are complete.
6. Retain the current D3D11 CPU readback route as an explicit compatibility
   fallback until its GPU export/import path is implemented and validated.
7. The host MediaCodec compositor is now wired to consume broker frames. The
   remaining task is to make the Windows graphics producer publish frames and
   verify the complete producer-to-Quest path.

No D3D12 or Vulkan OpenXR graphics extension is advertised by the current
provider. This is intentional: reporting an extension without implementing
its complete graphics binding would cause applications to select an unusable
path.

## Build-time enforcement

`build_runtime_bundle.sh` now creates a format-2 manifest and runs
`verify_runtime_bundle.py` before archiving. The verifier checks required
bundle files, canonical layout, OpenXR manifest-relative DLL discovery,
executable bits, and PE machine types. The source contract verifier also checks
that the Java and native launch paths retain the same runtime ABI settings.

These checks are static/package checks only. They do not replace the required
runtime smoke test that launches a minimal x86-64 Windows program and confirms
Wine actually loads FEX, followed by graphics/OpenXR and Quest end-to-end
validation.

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

These are synchronization building blocks, not yet an active frame protocol.
No socket is created by the broker, no frame-slot ownership protocol exists,
and neither the Windows graphics producer nor MediaCodec consumer currently
calls these APIs. The Android Vulkan importer also does not yet import or signal
external Vulkan semaphores; the EGL native-fence path applies only to EGL/GL
queues. The receiver must use a compatible sync-file FD and the platform must
support `EGL_ANDROID_native_fence_sync` and `EGL_KHR_wait_sync`.

This is a real Android-side GPU resource primitive. The native broker can now
transfer an AHardwareBuffer handle over an already-connected Unix-domain
socket using Android's NDK handle-transfer APIs, and the receiving native side
can obtain its own buffer reference. The socket connection lifecycle and the
Wine/FEX graphics-side client are not yet wired into the runtime. The broker
also does not yet import the allocation into the Windows Vulkan device,
provide producer/consumer fence handoff, or replace the APCX CPU frame-file
path. The EGL import requires the render thread's EGL context to be current,
and broker release must occur on that same context-owning thread.

## Remaining graphics work

The following are still required before claiming GPU-direct streaming:

1. Create and own the Unix-domain socket lifecycle and connect the existing
   AHardwareBuffer/SCM_RIGHTS transfer APIs to the Wine/FEX graphics process,
   with explicit ownership, authentication, reconnection, and lifetime rules.
2. Import the same allocation into the Vulkan device used by DXVK/VKD3D using
   `VK_ANDROID_external_memory_android_hardware_buffer`, with verified
   format/usage support on the Adreno driver.
3. Wire the EGL native-fence FD primitives into a defined producer/consumer
   frame-slot protocol, including back-pressure, ownership, and teardown. Add
   Vulkan external-semaphore import/export for Vulkan queues. Do not rely on
   CPU polling or implicit synchronization as a substitute.
4. Implement and advertise `XR_KHR_D3D12_enable` only after a real D3D12
   device/queue/resource path can supply frames to the broker.
5. Implement and advertise `XR_KHR_vulkan_enable2` only after the Vulkan
   graphics binding, queue ownership, image lifetime, and synchronization
   paths are complete.
6. Retain the current D3D11 CPU readback route as an explicit compatibility
   fallback until its GPU export/import path is implemented and validated.
7. Route broker-backed images into the MediaCodec input compositor. A GPU
   shader pass into the encoder surface may still be required; that avoids
   CPU readback but is not literal zero GPU-copy.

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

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

## OpenXR swapchain producer boundary (source inspection)

The provider currently creates three D3D11 textures per OpenXR swapchain in
`xrCreateSwapchain`, returns those textures through
`xrEnumerateSwapchainImages`, records the released image index in
`xrReleaseSwapchainImage`, and consumes the projection sub-images in
`xrEndFrame`. Its existing `copy_eye` path creates D3D11 staging textures,
maps them for CPU reads, and writes the side-by-side APCX frame. This remains
the compatibility path.

The GPU producer must operate on those exact released OpenXR eye textures,
not on a desktop/window mirror. DXVK's Vulkan interop surface/device interfaces
are the candidate for retrieving the backing Vulkan image, current layout,
device, and submission queue. The implementation must first verify that the
actual texture supports the expected interop interface and that the image
belongs to the same Vulkan device/queue used by the producer. A failed query
must leave the APCX path available.

The provider is a Windows PE ARM64EC module; the broker adapter is an Android
Bionic ELF module on Wine's Unix side. They cannot share an
`AHardwareBuffer*`, Unix file descriptor, or ordinary C function call by
casting pointers or loading the ELF library from the PE module.

A first real PE-to-Unix bridge is now installed by
`patch_wine_gpu_bridge.py` against the pinned GameNative Wine revision. It
exports `apcvrGpuBrokerCall` from `winevulkan.dll`, then routes the request
through Wine's `UNIX_CALL` dispatcher and the registered
`unix_apcvr_gpu_broker_call` entry. The fixed-width, version-1
`ApcvrGpuBridgeRequest` contains no native pointers or file descriptors.
Vulkan handles are transported as opaque 64-bit values and interpreted only
on the Unix side. The current operations cover capability query, RGBA8 target
allocation/import, producer sync-file publication, consumer wait, and target
release. The Unix adapter retains the imported AHardwareBuffer-backed Vulkan
image and its broker ID; it does not return an AHardwareBuffer pointer or FD
to the PE caller.

This completes the ABI transport and broker-resource control boundary, not the
game-frame producer. The OpenXR provider does not yet call this export from
`xrEndFrame`, and the Unix bridge does not yet record the eye-image copy.

The first GPU milestone should copy the actual two released eye images into a
broker-owned AHardwareBuffer-backed Vulkan image on the same GPU, then publish
that image with a producer sync-file fence. The consumer-completion fence must
be imported/waited before reuse. This is GPU-direct image transfer, but it is
not literal zero-copy because the stereo image copy and host encoder
composition remain. Do not advertise zero-copy until both are removed and
verified. No such producer bridge is implemented yet.

## Android GPU-buffer broker milestone

The Android app now has an initial native allocation/import primitive:

- `AndroidGpuBufferBroker.kt` owns a broker allocation and exposes an EGL
  texture import operation on the caller's current EGL context.
- `android_gpu_buffer_broker.cpp` allocates RGBA Android Hardware Buffers
  with GPU sampling and color-output usage, imports them as EGLImages, exposes
  a process-local acquired `AHardwareBuffer*` reference, and can transfer the
  buffer handle over an already-connected Unix-domain socket.
- `android_gpu_buffer_vulkan.cpp` imports the same allocation into an Android
  Vulkan device using `VK_ANDROID_external_memory_android_hardware_buffer`
  and dedicated image memory. Its public C ABI now uses one consistent set of
  function names and matching signatures across the app, runtime headers, and
  Wine adapter. The caller supplies the intended `VkImageUsageFlags`, and
  importability is queried for that exact usage before creating the image.
- The native library links Android EGL, GLESv2, and Vulkan.

The Vulkan broker layer now also provides binary semaphore helpers for
`VK_KHR_external_semaphore_fd`:
- Create an exportable binary semaphore using
  `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT`.
- Export a signaled Vulkan semaphore payload to a sync-file FD.
- Import a sync-file FD as a temporary Vulkan semaphore payload. On successful
  import Vulkan owns the FD; on failure the caller retains it.
- The producer must submit work that signals the exportable semaphore before
  exporting its sync-file FD. The host broker's frame publication still takes
  ownership only by duplicating the caller's FD over `SCM_RIGHTS`; callers
  close their original FD after publication.

These helpers establish the Vulkan-to-broker synchronization primitive, not a
complete graphics producer. Queue submission, image layout transitions,
queue-family ownership, semaphore lifetime, and frame-slot reuse must still
be wired into DXVK/VKD3D before a frame can be published safely.

The broker protocol uses a private Unix-domain socket at
`$TMPDIR/apcvr-gpu.sock`, mode 0600 and restricted to peers with the same
Android UID. Both native launcher paths start and stop this service with the
Wine session and pass its location as `APCVR_GPU_BROKER_SOCKET`.

The version-1 control protocol supports a hello/capability handshake,
RGBA8 AHardwareBuffer allocation, cross-client import by broker ID, and
per-client buffer release. It also supports a three-entry pending-frame queue
with producer-completion fence handoff, host frame acquisition,
consumer-completion fence return, and bounded producer back-pressure before a
buffer can be reused. The producer wait returns `-EAGAIN` rather than stalling
a game indefinitely when the consumer is absent or behind.

The host-side `QuestStereoFrameRenderer` prefers acquired broker
AHardwareBuffers, waits on the producer fence in EGL, imports each buffer as a
GL texture, composites it into the MediaCodec input Surface, and returns a
completion fence to the producer. It retains the APCX CPU frame-file renderer
as fallback. This avoids CPU pixel readback in the consumer path; the GLES
composition into the encoder Surface remains a GPU pass, so it is not literal
zero-copy.

The pinned Wine build patches `dlls/winevulkan` to load
`libapcvr_gpu_broker.so` when a Vulkan instance is created, connect using
`APCVR_GPU_BROKER_SOCKET`, and release the client when the instance is
destroyed. When the broker is present, Wine attempts to enable Android
AHardwareBuffer external memory and sync-file semaphore extensions on the
host Vulkan device; if the host rejects them, it retries the original device
request unchanged. The Wine adapter now resolves a consistent AHardwareBuffer
import ABI and exposes the Vulkan sync-file semaphore create/export/import
helpers to the Unix-side graphics code.

Broker calls and dynamic-library teardown are serialized by the adapter mutex.
The adapter no longer exports a borrowed raw client pointer: each operation
holds the lifetime lock while invoking the resolved function, so instance
shutdown cannot disconnect the client or unload the ELF library underneath an
in-flight graphics call. This protects the adapter boundary; it does not yet
provide a complete DXVK producer hook.

## Remaining graphics work

The following are still required before claiming GPU-direct streaming:

1. Connect the Wine Vulkan broker client to the actual DXVK/VKD3D swapchain
   producer. Wine now exposes allocation, image import, publication, bounded
   buffer reuse, and Vulkan sync-file semaphore helpers, but no graphics
   backend yet allocates or publishes game frames.
2. Import broker allocations into the Vulkan device used by DXVK/VKD3D using
   `VK_ANDROID_external_memory_android_hardware_buffer`, with verified
   format/usage support on the Adreno driver.
3. Wire producer queue submissions to signal the exportable semaphore, export
   its sync-file FD, publish the frame, import consumer completion, and wait
   before reusing the buffer. Explicit Vulkan image layout and queue ownership
   transitions are required; an FD alone does not perform those transitions.
4. Implement and advertise `XR_KHR_D3D12_enable` only after a real D3D12
   device/queue/resource path can supply frames to the broker.
5. Implement and advertise `XR_KHR_vulkan_enable2` only after the Vulkan
   graphics binding, queue ownership, image lifetime, and synchronization
   paths are complete.
6. Retain the current D3D11 CPU readback route as an explicit compatibility
   fallback until its GPU export/import path is implemented and validated.
7. Verify the complete producer-to-Quest path on the target Adreno device.
   No end-to-end zero-copy claim is made at this source stage.

No D3D12 or Vulkan OpenXR graphics extension is advertised by the current
provider. This is intentional: reporting an extension without implementing
its complete graphics binding would cause applications to select an unusable
path.

## Build-time enforcement

`build_runtime_bundle.sh` creates a format-2 manifest and runs
`verify_runtime_bundle.py` before archiving. The verifier checks required
bundle files, canonical layout, OpenXR manifest-relative DLL discovery,
executable bits, and PE machine types. Source contract verifiers check that the
Java and native launch paths retain the same runtime ABI settings.

These checks are static/package checks only. They do not replace the required
runtime smoke test that launches a minimal x86-64 Windows program and confirms
Wine actually loads FEX, followed by graphics/OpenXR and Quest end-to-end
validation.

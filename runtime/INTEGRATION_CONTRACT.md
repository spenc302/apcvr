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
advertises `XR_KHR_D3D11_enable`, `XR_KHR_D3D12_enable`, and
`XR_KHR_vulkan_enable2`. These are experimental source paths, not device-validated production support:

1. D3D11 games use DXVK, D3D12 games use VKD3D-Proton, and Vulkan games use
   Wine's Vulkan loader.
2. The OpenXR provider creates API-specific stereo swapchains for D3D11,
   D3D12, or Vulkan 2.
3. D3D11 and Vulkan attempt a GPU copy into broker-owned AHardwareBuffers;
   D3D12 and compatibility fallbacks use CPU readback into APCX.
4. The Android EGL renderer consumes the broker image or APCX side-by-side frame
   and submits it to the MediaCodec encoder input.
5. Encoded video is transported to the Quest client, which composes the two
   halves into its eye swapchains.

This is the source design, not a claim of successful device execution. D3D11
attempts a GPU-direct DXVK-to-Vulkan copy through the Wine broker bridge, with
APCX CPU readback fallback. D3D12 creates D3D12 swapchain resources and uses a
queue-fenced CPU readback path. Vulkan 2 creates Vulkan swapchain images and
uses a Vulkan queue copy into the broker AHardwareBuffer ring, with a staging
readback fallback.

## OpenXR swapchain producer boundary (source inspection)

The provider creates three swapchain images per graphics binding: D3D11
textures, D3D12 render-target resources, or Vulkan images with device-local
memory. It returns the matching OpenXR image structure and records the released
image index. D3D11 retains its staging-texture APCX fallback; D3D12 uses a
queue-fenced readback buffer; Vulkan uses a host-visible staging buffer. These
are compatibility paths when GPU-direct publication is unavailable.

The GPU producer operates on those exact released OpenXR eye textures, not on
a desktop/window mirror. The provider queries DXVK's Vulkan interop surface
for each released texture and verifies the physical device, logical device,
queue family, image format, transfer-source usage, sample count, array layer,
and image bounds before attempting a copy. Any failed query leaves the APCX
path available.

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

The provider requires Vulkan 1.1. The device-create helper adds supported
AHardwareBuffer, sync-file semaphore, and foreign-queue extensions. Vulkan 1.1
core supplies the promoted external-memory, external-semaphore,
dedicated-allocation, memory-requirements2, and sampler-YCbCr dependencies.
The Wine adapter enables the three remaining extension names as one
capability group. If the host driver rejects
that group, the adapter retries the original game device creation without the
broker extensions and refuses GPU target allocation. The current capability
flag assumes one DXVK Vulkan device per Wine process; multi-device tracking is
a later ABI revision.

The provider now calls the Wine export from its `xrEndFrame` projection path.
It allocates a three-slot ring of broker-owned AHardwareBuffer-backed Vulkan
images, records two eye-image copies on DXVK's graphics queue, acquires and
releases the target image through `VK_QUEUE_FAMILY_FOREIGN_EXT`, signals an
exportable sync-file semaphore, and publishes the frame through the Unix
adapter. It polls the consumer-completion fence without blocking the XR frame
loop; busy slots are skipped in favor of APCX fallback. The bounded 250 ms
wait is reserved for session teardown and explicit cleanup.
The Wine Unix dispatcher translates Wine's PE-side physical-device, device,
and semaphore wrappers into native host Vulkan handles; VkImage remains an
unwrapped handle in the pinned Wine revision.

This is GPU-direct image transfer, not literal zero-copy: the stereo image copy
and host encoder composition remain. The APCX CPU readback path remains the
fallback whenever interop, format, allocation, semaphore export, or queue
validation fails. None of this source path has been compiled or device-tested.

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

The OpenXR provider now uses these helpers through the Wine PE-to-Unix bridge.
Its D3D11 path records the two-eye Vulkan copy, explicit FOREIGN queue-family
ownership barriers, exportable producer semaphore, frame publication, and
consumer-completion wait. This source integration still requires compilation
and device validation before it can be considered operational.

The broker protocol uses a private Unix-domain socket at
`$TMPDIR/apcvr-gpu.sock`, mode 0600 and restricted to peers with the same
Android UID. Both native launcher paths start and stop this service with the
Wine session and pass its location as `APCVR_GPU_BROKER_SOCKET`.

The version-2 control protocol supports a hello/capability handshake,
RGBA8 AHardwareBuffer allocation, cross-client import by broker ID, and
per-client buffer release. It also supports a three-entry pending-frame queue
with producer-completion fence handoff, host frame acquisition,
consumer-completion fence return, and bounded producer back-pressure before a
buffer can be reused. The XR frame path uses a nonblocking `TRY_WAIT_BUFFER`
poll and falls back to APCX immediately when a slot is busy; the 250 ms wait
is reserved for teardown and explicit cleanup.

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
in-flight graphics call. This protects the adapter boundary. The D3D11 DXVK producer is now source
integrated through the PE-to-Unix bridge; it still requires compilation and
target-device validation. D3D12 uses CPU readback; Vulkan 2 has a GPU-direct producer with CPU staging fallback.

## Remaining graphics work

The following remain before the combined graphics path can be considered
build-test ready:

1. Compile the provider and pinned Wine patches, then reconcile any compiler
   or ABI differences found by the actual ARM64EC toolchain. No builds have
   been run in this source-first phase.
2. Validate AHardwareBuffer importability for the selected Adreno format and
   transfer-destination/sampled usage. The importer performs runtime
   capability checks and the provider falls back to APCX when allocation fails.
3. Validate the exact external queue-family ownership transitions and
   sync-file semaphore export/import behavior on the target Android driver.
   The source now records both eye copies, the FOREIGN acquire/release barriers,
   and consumer-fence wait; runtime validation is still required.
4. Validate slot lifetime and shutdown behavior under normal session exit,
   host-renderer stalls, and broker disconnects. The bounded wait must not
   become an unbounded game-thread stall.
5. Implement and advertise `XR_KHR_D3D12_enable` only after a real D3D12
   device/queue/resource path can supply frames to the broker.
6. Implement and advertise `XR_KHR_vulkan_enable2` only after the Vulkan
   graphics binding, queue ownership, image lifetime, and synchronization
   paths are complete.
7. Retain APCX as a compatibility fallback. No literal zero-copy claim is
   made: the GPU copy and host encoder composition remain.

The provider now advertises D3D11, D3D12, and Vulkan 2 bindings at source level.
They remain experimental until compilation and target-device validation confirm
the exact ABI, queue synchronization, and frame delivery behavior.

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

# ARM64 Wine + FEX runtime

## Selected execution model

The primary 64-bit Windows game path is **native Android/Bionic AArch64 Wine + FEX ARM64EC**.
The preferred Wine source is the pinned GameNative Android/Bionic branch, built
with the Android NDK and Termux sysroot. The older ARM64 Linux/glibc scaffold
remains as a reference only. FEX supplies
the ARM64EC CPU-emulation module that executes x86-64 Windows application code while allowing compatible
ARM64 Windows libraries to participate in the same process.

This is distinct from:
- Box64 + x86-64 Linux Wine;
- ordinary Linux FEX user-mode emulation of an x86-64 Linux root filesystem;
- the legacy APCVR custom PE loader.

Wine owns Windows PE/DLL loading, process and thread semantics, NT APIs,
registry, synchronization, exceptions, and the Windows API environment. FEX is
the CPU compatibility backend, not a replacement for Wine.

## Upstream components

| Component | Source | Role |
|---|---|---|
| FEX | https://github.com/FEX-Emu/FEX | x86-64 Windows instruction translation through ARM64EC |
| Android/Bionic ARM64EC Wine | https://github.com/GameNative/wine/tree/wine-11.3 | Android/Bionic Wine host with ARM64EC PE support |
| Glibc ARM64EC Wine reference | https://github.com/bylaws/wine/tree/upstream-arm64ec | Linux/glibc reference build only |
| DXVK | https://github.com/spenc302/dxvk | D3D9/10/11 to Vulkan; project fork, Windows ARM64EC build still required |
| VKD3D-Proton | https://github.com/HansKristian-Work/vkd3d-proton | D3D12 to Vulkan; Windows ARM64EC build still required |
| Wine upstream reference | https://gitlab.winehq.org/wine/wine | API/runtime baseline and upstream comparison |

## Source pins and build

The current candidate source revisions are recorded in
[sources.lock.json](sources.lock.json). FEX is pinned to the FEX-2611.1 release.
The Android/Bionic Wine fork is pinned to the GameNative `wine-11.3` commit;
the glibc fork remains a separate reference pin. These are reproducible
candidate pins, **not yet a verified compatible pair**.

See [BUILDING.md](BUILDING.md) for the Android/Bionic and FEX cloud builds,
[build_android_bionic_wine.sh](build_android_bionic_wine.sh) for Bionic Wine,
[build_fex_modules.sh](build_fex_modules.sh) for the FEX PE modules, and
[build_arm64ec.sh](build_arm64ec.sh) for the older glibc reference, plus
[GRAPHICS_BUILD.md](GRAPHICS_BUILD.md) for the DXVK/VKD3D-Proton ARM64EC DLL builds.

The FEX guide builds two Windows modules:
- ARM64EC module for x86-64 Windows applications.
- AArch64 WoW64 module for 32-bit x86 applications.

The initial APCVR target is x86-64 Windows games. The 32-bit WoW64 module is
staged as experimental only; 32-bit Windows execution is not considered
supported until it is independently validated with Wine/FEX.

## Graphics loading

Windows games import Windows DLL names such as `dxgi.dll` and `d3d11.dll`.
Wine loads the Windows-format ARM64EC DXVK DLLs through its normal DLL loading
and override rules. VKD3D-Proton is the corresponding D3D12 path.

The project's DXVK Android WSI work remains prototype code; the intended
Windows ARM64EC graphics path is through Wine's Android Vulkan user driver.
APCVR includes source patches to acquire the MediaCodec encoder window from
the JNI host library, but the Wine driver and MediaCodec/Vulkan presentation
have not been compiled or device-validated. Android ELF DXVK libraries and
Windows ARM64EC DXVK DLLs are different artifacts and must never be
interchanged or loaded through the old custom import resolver.

## Windows OpenXR runtime provider

The repository includes an initial Windows ARM64EC OpenXR runtime under
`openxr_provider/`. Its runtime manifest is installed into the Wine prefix
and registered at
`HKLM\\Software\\Khronos\\OpenXR\\1\\ActiveRuntime`. The provider
negotiates with the Windows OpenXR loader and advertises
`XR_KHR_D3D11_enable` and `XR_KHR_D3D12_enable`.

The first graphics binding creates D3D11 stereo swapchain textures. At
`xrEndFrame`, the provider attempts to query DXVK's Vulkan interop interfaces
and copy the two released eye images on the DXVK graphics queue into a
broker-owned AHardwareBuffer ring. It publishes each frame with a sync-file
fence through the Wine PE-to-Unix bridge. If interop, format, allocation, or
synchronization requirements are unavailable, it falls back to the existing
APCX CPU readback/shared-frame path. The Android EGL renderer consumes the
broker image or APCX frame and submits it to the MediaCodec input surface.

This is an experimental D3D11/D3D12 implementation, not a complete production
runtime. D3D11 attempts a DXVK GPU-direct copy with APCX fallback; D3D12 currently
uses a fenced D3D12 readback path into APCX and does not yet have a GPU-direct
producer. Vulkan OpenXR uses the Vulkan 2 binding and a GPU-direct AHardwareBuffer producer
with staging readback fallback. The provider and Android frame consumer have
not been compiled or device-validated. The ARM64EC provider build is
`runtime/build_openxr_provider.sh`; the Colab and manual full-build
orchestration include it before runtime packaging.

## Android host boundary

Wine should run as native Android/Bionic ARM64 code. The repository now pins
a Bionic Wine source and includes a cloud build scaffold; the Bionic runtime
has not yet been built or validated. The glibc process plus Android broker is
retained only as a fallback. The app must not load Android
Bionic Vulkan or media libraries directly into an incompatible glibc process.
Define a narrow host bridge for:
- Vulkan instance/device and surface/presentation integration;
- Android native-window ownership and lifecycle;
- MediaCodec encoder surface and encoded access-unit delivery;
- Quest transport, controller input, and haptics;
- filesystem/prefix paths, process lifecycle, and logs.

The Quest Android client has its own OpenXR session and per-eye swapchains. It
receives the phone's encoded side-by-side stream and samples the left/right
halves into the corresponding eye images. The phone-side Windows provider
supplies the game-facing OpenXR API; these are separate runtime roles.

The bridge must respect Android ABI and synchronization/lifetime rules. The
Bionic-versus-glibc runtime strategy is selected in favor of Bionic Wine; the
remaining gate is compiling and validating the chosen source path. A MediaCodec
`createInputSurface()` is not automatically Vulkan-presentable: query
presentation support and implement a tested intermediate image-copy or
EGL/GLES bridge if direct presentation is unsupported. The Quest client implements OpenXR stereo composition, headset/controller
tracking, and haptic return. The Windows game-facing provider has a source-integrated D3D11 GPU-direct
producer: it queries DXVK interop for the released eye images, copies them on
the DXVK graphics queue into a broker-owned AHardwareBuffer ring, and publishes
sync-file fences through the Wine PE-to-Unix bridge. Slot reuse is polled
without blocking the XR frame loop; busy slots fall back to APCX CPU readback. Vulkan OpenXR binding, source compilation, and
device validation remain outstanding.

## Runtime ownership rules

- Wine is the only Windows process and PE/DLL loader.
- FEX ARM64EC translates x86-64 Windows application instructions.
- FEX WoW64 is a separate, experimental 32-bit compatibility target.
- DXVK/VKD3D are loaded by Wine as Windows-format DLLs.
- Do not dlopen Android-built `libdxvk_*.so` from a Windows import resolver.
- Do not call a PE entry point as a native C function.
- Do not maintain handcrafted `kernel32`, `ntdll`, DXGI, or D3D
  implementations as the primary runtime.
- Keep `win32core/` out of the application build. Review individual reusable
  utilities before porting them behind the Wine host boundary.

## Current limitations

No completed Wine/FEX runtime package or Windows-format DXVK/VKD3D package is
currently produced by this repository. Source implementations exist for the
Android Wine host, the Windows ARM64EC OpenXR D3D11/D3D12/Vulkan provider, the D3D11
swapchain-to-EGL shared-frame bridge, Vulkan-to-encoder native-window handoff,
and Quest stereo transport. None has been built or device-validated. No build
or device test is claimed.

# ARM64 Wine + FEX runtime

## Decision

The primary execution path is **native AArch64 Wine with FEX's ARM64EC and WoW64 modules**. This is not Box64 + x86-64 Linux Wine and not the ordinary Linux FEX user-mode emulator running an x86-64 root filesystem.

FEX's ARM64EC integration is designed to be loaded by Wine. The ARM64EC module handles x86-64 Windows application code; Wine's ARM64EC ABI and Unix-side calls provide the transition to native AArch64 Wine and native AArch64 libraries. The WoW64 module covers 32-bit x86 applications. FEX's ARM64EC development notes describe building FEX twice (ARM64EC and AArch64 targets) and using a Wine fork with ARM64EC support.

## Upstream components

| Component | Source | Role |
|---|---|---|
| FEX | https://github.com/FEX-Emu/FEX | x86-64/ARM64EC and x86/WoW64 CPU compatibility |
| FEX ARM64EC Wine fork | https://github.com/bylaws/wine/tree/upstream-arm64ec | Wine changes required by FEX ARM64EC |
| DXVK | https://github.com/spenc302/dxvk | D3D9/10/11 to Vulkan; existing project fork |
| VKD3D-Proton | https://github.com/HansKristian-Work/vkd3d-proton | D3D12 to Vulkan |
| Wine upstream reference | https://gitlab.winehq.org/wine/wine | API/runtime baseline and upstream comparison |

Do not silently substitute an arbitrary Wine release or assume upstream Wine has all FEX ARM64EC integration. Track the exact FEX and Wine commits together once the build pipeline is established. The FEX wiki currently notes that its Wine fork has changes not yet present upstream.

## Build-host requirements

The ARM64EC toolchain/Wine instructions currently expect an ARM64 Linux build host. The project can still be edited on the Android phone and built remotely, but CI must provide an ARM64 Linux worker (or a verified cross-build arrangement). Do not assume a generic x86-64 runner can execute the documented native build sequence unchanged.

The FEX ARM64EC instructions describe:
- Wine configured with `--enable-archs=arm64ec,aarch64,i386`, Clang MinGW support, and the FEX-compatible Wine fork.
- One FEX build for `arm64ec-w64-mingw32`.
- A second FEX build for `aarch64-w64-mingw32` for the WoW64 side.
- DXVK and VKD3D-Proton built for the ARM64EC Windows ABI, using the FEX-provided ARM64EC toolchain.

These instructions are a starting point, not an Android-ready build recipe. Dependency availability, host sysroot, NDK interaction, and installation layout must be validated before a reproducible CI workflow is committed.

## Android integration boundary

Wine/FEX must run as a native ARM64 Linux-side runtime packaged for Android. The app must not try to load Android Bionic Vulkan or media libraries directly into an incompatible glibc process. Define a narrow host bridge for:
- Vulkan instance/device and surface/presentation integration.
- Android native-window ownership and lifecycle.
- MediaCodec encoder surface and encoded access-unit delivery.
- Quest transport, controller input, and haptics.
- Filesystem/prefix paths, process lifecycle, and logs.

The bridge must respect the actual Android ABI and synchronization/lifetime rules. A MediaCodec `createInputSurface()` is not automatically a Vulkan-presentable surface: query presentation support and implement a tested intermediate image-copy or EGL/GLES bridge if direct presentation is unsupported.

## Runtime ownership rules

- Wine is the only Windows process and PE/DLL loader.
- FEX is only the CPU compatibility backend; it is not a replacement for Wine.
- DXVK/VKD3D are loaded by Wine as Windows-format DLLs using Wine's normal loader/override mechanism.
- Do not dlopen Android-built `libdxvk_*.so` from a Windows game import resolver.
- Do not call a PE entry point as a native C function.
- Do not maintain parallel handcrafted `kernel32`, `ntdll`, DXGI, or D3D implementations as the primary runtime.
- Keep the legacy `win32core/` tree out of the application build until individual reusable utilities are reviewed and ported behind the Wine host boundary.

## References

- FEX project: https://github.com/FEX-Emu/FEX
- FEX ARM64EC development/build notes: https://wiki.fex-emu.com/index.php/Development:ARM64EC

# ARM64EC graphics DLL builds

The Windows graphics layer must be built as **Windows PE ARM64EC DLLs**. Do not
use the Android ELF cross file that was previously stored at
`third_party/dxvk_android_cross.txt`: it targeted Android-native DXVK and is
not the ABI loaded by the ARM64EC Wine process.

## DXVK (Direct3D 8/9/10/11 + DXGI)

The project fork is pinned in `sources.lock.json` and is already a Git
submodule at `third_party/dxvk`. Its Android WSI changes are retained as
prototype work, but the ARM64EC Windows build uses the Windows WSI path.

On an ARM64 Linux worker with the ARM64EC llvm-mingw toolchain, Meson, Ninja,
pkg-config, and DXVK's build dependencies installed:

```bash
export LLVM_MINGW_BIN=/opt/llvm-mingw/bin
git submodule update --init third_party/dxvk
bash runtime/build_dxvk_arm64ec.sh
```

The cross files use the ARM64EC-prefixed llvm-mingw Clang/Clang++ drivers,
`ar`, and resource tools. They deliberately do not require GCC/G++ binaries;
this matches the FEX ARM64EC toolchain's actual compiler wrappers.
The output is staged under `runtime/stage/dxvk-arm64ec`.

## VKD3D-Proton (Direct3D 12)

VKD3D-Proton is pinned separately and cloned with its required submodules:

```bash
export LLVM_MINGW_BIN=/opt/llvm-mingw/bin
bash runtime/build_vkd3d_arm64ec.sh
```

The build uses a dedicated ARM64EC Meson cross file and stages its DLLs under
`runtime/stage/vkd3d-arm64ec`. The selected upstream source pin and Meson
configuration still need validation on the ARM64 build worker.

## Wine prefix installation target

The target layout for 64-bit ARM64EC game processes is:

```text
<prefix>/drive_c/windows/system32/
  libarm64ecfex.dll (or Wine-selected emulator module name)
  dxgi.dll
  d3d8.dll
  d3d9.dll
  d3d10core.dll
  d3d11.dll
  d3d12.dll
  d3d12core.dll
```

This is a staging layout, not yet a generated prefix or verified DLL set.
Wine's emulator-module selection and native DLL overrides must be configured
using the exact behavior of the selected Wine fork. Do not copy Android ELF
libraries into this directory.

## Validation gates

Before these DLLs can be included in an APK/runtime bundle:

1. Build both graphics projects successfully from their pinned commits.
2. Inspect PE headers and confirm ARM64EC-compatible output, not x86-64,
   AArch64-only, or Android ELF.
3. Confirm imports resolve against the ARM64EC Wine environment.
4. Start a minimal D3D11 test and a D3D12 test under Wine/FEX.
5. Confirm Vulkan instance/device creation and surface presentation.
6. Confirm the Android encoder surface can be consumed through the host bridge.

A successful Meson build alone does not prove Wine loading or Android GPU
presentation.

## Configure a test Wine prefix

After all three build stages have completed, set `WINE`, `WINEBOOT`, and
`WINEPREFIX` to the ARM64 Wine runtime and a disposable 64-bit prefix, then
run:

```bash
export WINE=/path/to/arm64-wine/bin/wine
export WINEBOOT=/path/to/arm64-wine/bin/wineboot
export WINEPREFIX=/path/to/apcvr-test-prefix
bash runtime/configure_prefix_arm64ec.sh
```

The script copies the ARM64EC FEX, DXVK, and VKD3D-Proton DLLs into
`system32`, selects the FEX amd64 emulator module in the registry, and sets
native Direct3D DLL overrides. It is a prefix-configuration helper only; it
does not prove that the FEX module loads or that any graphics API works.
Use a disposable prefix until compatibility is confirmed.

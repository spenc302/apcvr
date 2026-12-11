## Full runtime build

From the repository root, after initializing the pinned DXVK checkout and
installing the host prerequisites described below, run:

```bash
bash runtime/build_all_runtime.sh
```

The orchestrator builds the Android/Bionic Wine host, FEX ARM64EC and WOW64
modules, DXVK, VKD3D-Proton, the APCVR OpenXR provider, and finally packages the
runtime bundle. On x86_64 Colab/Linux it reuses the llvm-mingw toolchain
provisioned by the Wine build. To use another installed toolchain, set
`LLVM_MINGW_BIN` to its `bin` directory before invoking the script.

The script stops at the first failed stage and preserves the completed stage
outputs for inspection. It does not run Quest/phone device tests and does not
claim game compatibility.

# Building the ARM64EC Wine/FEX runtime

The repository keeps a separate ARM64 Linux/glibc build scaffold for FEX/Wine research. It is not the preferred Android host path and does not produce an Android APK or complete Android runtime.

## Preferred Android/Bionic build

The Android runtime should use native Bionic Wine, not the glibc reference
build below. The source pin is `wine_android_bionic` in
`sources.lock.json`. It follows GameNative's Android/ARM64EC build scripts
and uses Android NDK r27d, the pinned ARM64EC llvm-mingw toolchain, and the
pinned Termux sysroot.

Run on an Ubuntu 24.04 x86-64 cloud worker (the repository includes a manual
GitHub Actions workflow at `.github/workflows/android-bionic-wine.yml`):

```bash
bash runtime/build_android_bionic_wine.sh
```

The script downloads and unpacks the pinned build inputs, builds Wine's host
tools, cross-builds the Android/Bionic Wine Unix side and PE architectures,
and stages the result in `runtime/stage/android-bionic-wine`. The Termux
sysroot archive is large (about 1.2 GB), so allow substantial disk space and
download time.

The APCVR patch re-enables Wine's `wineandroid.drv` and adds a
`VK_KHR_android_surface` implementation that can acquire the encoder window
through the app's JNI bridge. The build also replaces the upstream
Termux-specific absolute RPATH with relocatable paths. These changes are
source-level only and still need to compile and be validated together on
Android. The build does not include FEX, DXVK, VKD3D-Proton, or the complete
dependency closure, and it does not yet make game launch functional.

## FEX ARM64EC module build

FEX's Windows PE modules are cross-compiled on x86_64 or ARM64 Linux using
the matching pinned llvm-mingw host package. The scripts select the x86_64
toolchain on Google Colab and the ARM64-hosted toolchain on ARM64 workers:

```bash
bash runtime/build_fex_modules.sh
```

The manual workflow is `.github/workflows/fex-arm64ec.yml`. The Colab pipeline
runs the same script locally. It stages the
ARM64EC module (required for x86-64 Windows code) and the separate AArch64
WoW64 module (experimental). The ARM64EC module must be installed into the
Bionic Wine prefix and verified by actually launching a minimal x86-64 Windows
program; successful compilation alone is not runtime validation.

## Windows OpenXR provider (ARM64EC)

The phone-side Windows OpenXR runtime is built as a Windows ARM64EC DLL
against the pinned Khronos OpenXR SDK headers. It requires the same
host-matched llvm-mingw toolchain used by the FEX ARM64EC build.

After `runtime/build_fex_modules.sh` has unpacked the toolchain, run:

```bash
export LLVM_MINGW_BIN="$PWD/runtime/work/fex-arm64ec/llvm-mingw-20250920-ucrt-ubuntu-22.04-x86_64/bin"
bash runtime/build_openxr_provider.sh
```

The provider script checks out the exact OpenXR SDK and Vulkan-Headers commits
in `sources.lock.json`, verifies that its DXVK interop declarations match the
pinned DXVK commit, cross-compiles `openxr_apcvr.dll`, checks its PE machine
type, and stages the DLL plus runtime manifest under
`runtime/stage/openxr-apcvr/lib/apcvr-dlls`. It also stages the OpenXR SDK,
Vulkan-Headers, and DXVK interop license notices for the final runtime bundle.

The runtime manifest is copied into the Wine prefix beside the DLL and
registered as the active Windows OpenXR runtime. The provider advertises `XR_KHR_D3D11_enable` and creates D3D11 stereo
swapchains. Its GPU-direct path queries DXVK interop for the released Vulkan
eye images, records a side-by-side copy into broker-owned AHardwareBuffer
images, and publishes an exportable sync-file fence through Wine's PE-to-Unix
bridge. Consumer-fence polling is nonblocking in the XR frame loop; a busy
ring slot immediately falls back to APCX CPU readback. The APCX path also
remains available when interop, format, external-memory, or synchronization
requirements are not met. D3D12/Vulkan
OpenXR graphics bindings remain unimplemented.
No provider build or runtime validation has been performed yet.

## Glibc reference build (not the Android target)

## Pinned source inputs

See [sources.lock.json](sources.lock.json). FEX is pinned to release
`FEX-2611.1`. The Wine ARM64EC fork is pinned to the observed
`upstream-arm64ec` branch commit. These are reproducible source references,
not a claim that the pair has passed integration testing. The pair must be
built and smoke-tested together before being promoted to a supported runtime.

## Host prerequisites

- x86_64 or ARM64 Linux for the Windows PE cross-compilation steps
- CMake, Ninja, Make, Git, Python 3
- Wine build dependencies for the selected distribution
- A host-matched `llvm-mingw` toolchain with ARM64EC and AArch64 Windows
  targets and the prefixed Clang/Clang++ plus binutils drivers; set
  `LLVM_MINGW_BIN` to its `bin` directory
- The generic `clang` and `clang++` drivers from that toolchain must also be
  on `PATH`; Wine's documented `--with-mingw=clang` configure mode uses them
  to target each enabled PE architecture
- Enough disk space for two FEX build trees and a Wine build tree

## Run

From the repository root:

```bash
export LLVM_MINGW_BIN=/opt/llvm-mingw/bin
bash runtime/build_arm64ec.sh
```

Optional working/staging paths:

```bash
APCVR_RUNTIME_WORK=/path/to/work \
APCVR_RUNTIME_STAGE=/path/to/stage \
LLVM_MINGW_BIN=/opt/llvm-mingw/bin \
bash runtime/build_arm64ec.sh
```

The script checks out exact commits from the lock file, builds FEX's ARM64EC
module and separate AArch64 WoW64 module, then configures and builds the Wine
fork for ARM64EC/AArch64/i386. The WoW64 module is staged for investigation
only; 32-bit Windows application support is not part of the initial x86-64
game target and must not be advertised as working.

## Important limits

- The build script has not been run in this environment.
- FEX and Wine pin compatibility is not yet proven.
- The script does not build the Windows-format DXVK/VKD3D DLLs.
- It does not implement Wine's Android Unix-side host integration.
- It does not bridge Bionic Android Vulkan/MediaCodec APIs into the Wine host.
- It does not package a root filesystem, Wine prefix, or installable APK.

The next milestone is to run the source build pipeline from the Colab notebook,
resolve any compile and packaging issues, verify Wine loads `libarm64ecfex.dll`,
and validate a minimal x86-64 Windows program before moving to device testing.

## Google Colab build

Open [APCVR_Colab_Build.ipynb](https://colab.research.google.com/github/spenc302/apcvr/blob/main/colab/APCVR_Colab_Build.ipynb) in Google Colab. The notebook clones the repository with submodules and runs `colab/build_apcvr.sh`, which builds both APKs and the runtime ZIP. The pipeline requires substantial disk space and a long-lived Colab session. It does not run device tests.

## Upstream build reference

The build flags follow the [FEX ARM64EC development guide](https://wiki.fex-emu.com/index.php/Development:ARM64EC).

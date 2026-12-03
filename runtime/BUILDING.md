# Building the ARM64EC Wine/FEX runtime

This is the first source-build milestone for APCVR. It builds the upstream
compatibility components on an **ARM64 Linux build host** and stages their
outputs separately. It does not yet produce an Android APK or a complete
Android runtime.

## Pinned source inputs

See [sources.lock.json](sources.lock.json). FEX is pinned to release
`FEX-2611.1`. The Wine ARM64EC fork is pinned to the observed
`upstream-arm64ec` branch commit. These are reproducible source references,
not a claim that the pair has passed integration testing. The pair must be
built and smoke-tested together before being promoted to a supported runtime.

## Host prerequisites

- ARM64 Linux (the upstream ARM64EC build notes require an ARM64 host)
- CMake, Ninja, Make, Git, Python 3
- Wine build dependencies for the selected distribution
- An ARM64-hosted `llvm-mingw` toolchain with ARM64EC and AArch64 Windows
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

The next milestone is to run this on an ARM64 Linux worker, fix any upstream
build issues, verify Wine loads `libarm64ecfex.dll`, and add a minimal x86-64
Windows test executable before starting Android graphics integration.

## Upstream build reference

The build flags follow the [FEX ARM64EC development guide](https://wiki.fex-emu.com/index.php/Development:ARM64EC).

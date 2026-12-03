# AP-CVR

AP-CVR is an Android-hosted Windows PCVR runtime for a Meta Quest headset. The Android phone is the compute host; the Quest is the headset, controller/tracking endpoint, and encoded-video receiver. The project is designed to be developed and built from a phone using cloud/remote build infrastructure—no Windows PC is part of the runtime architecture.

## Selected execution architecture

**Native Android/Bionic ARM64 Wine + FEX's ARM64EC compatibility backend.**

- Wine's Unix side is targeted as native Android/Bionic AArch64 code using the pinned GameNative Android Wine fork and Android NDK build path.
- FEX supplies the x86-64 (ARM64EC) and 32-bit x86 (WoW64) CPU compatibility modules integrated with Wine.
- Wine owns Windows process, PE/DLL loading, NT, registry, threading, synchronization, and Win32 API semantics.
- DXVK and VKD3D-Proton provide Direct3D translation through Wine's graphics/DLL loading path.
- Android-specific host integration must connect Wine's native ARM64 Vulkan path to the phone GPU, MediaCodec encoder, and Quest transport.
- The app is the launcher/configuration/controller/transport frontend; it is not a replacement Windows kernel or a second PE loader.

This direction deliberately does **not** use Box64 + x86-64 Linux Wine, an x86-64 Linux root filesystem, or the custom in-process PE loader as the game execution engine. FEX's ARM64EC/WoW64 Wine integration is distinct from the ordinary Linux FEX emulator mode.

## Repository map

- `app/`: Android application shell and Quest video-encoder integration.
- `runtime/`: architecture, dependency sources, build requirements, and porting status for Wine/FEX.
- `third_party/dxvk/`: the project's DXVK fork/submodule; its Android WSI work is a prototype and still needs a Wine-compatible Android presentation bridge.
- `win32core/`: **legacy prototype only**. Its PE loader, handcrafted Win32/NT stubs, and direct DXVK export resolver are not the selected game runtime and are excluded from the Android app build.

## Important status

The repository has been realigned to the ARM64 Wine + FEX design, but this is not yet a runnable Windows game runtime. The Android/Bionic Wine build, FEX ARM64EC module, Windows-format DXVK/VKD3D components, runtime dependency closure, and end-to-end graphics/encoder bridge still need to be built and integrated. No build or device test is claimed by this documentation change.

Start with [runtime/README.md](runtime/README.md), then see [runtime/BUILDING.md](runtime/BUILDING.md), [runtime/architecture.md](runtime/architecture.md), and [runtime/PORTING_STATUS.md](runtime/PORTING_STATUS.md).

## Build the Android shell

The Android app now builds a small `libapcvr_runtime.so` JNI host bridge from `app/src/main/cpp/`. This bridge owns the Android encoder-window reference and exposes the Kotlin JNI methods, but deliberately returns `-ENOSYS` for game launch until Wine/FEX is packaged. It does not execute games. The legacy `win32core` CMake target remains excluded.

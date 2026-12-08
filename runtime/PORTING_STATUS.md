# Porting status

Last repository reconciliation: 2026-12-08.

## Direction selected

- [x] Phone is the runtime host; Quest is the headset/output endpoint.
- [x] Select native ARM64 Wine + FEX ARM64EC for x86-64 Windows games.
- [x] Retire the custom PE loader/direct-entrypoint path as the primary execution mechanism.
- [x] Stop building the old handcrafted `win32core` target as part of the Android app.
- [x] Add candidate pinned FEX and ARM64EC Wine source revisions.
- [x] Add an ARM64 Linux/glibc reference build script for Wine and FEX modules.
- [x] Pin the GameNative Android/Bionic Wine source and its NDK, llvm-mingw, and Termux sysroot build inputs.
- [x] Add an Android/Bionic Wine build scaffold using the upstream ARM64EC build scripts.
- [x] Add a separate ARM64 cloud build script and manual workflow for FEX PE modules.
- [x] Add a minimal Android JNI host library, encoder-window ownership boundary, basic launcher UI, and WineActivity integration.
- [x] Add JNI Wine process launch/stop/status lifecycle and prefix initialization (requires a complete runtime bundle; game launch remains unvalidated).
- [x] Add an experimental Wine Android Vulkan WSI source patch mapping Win32 surfaces to Android native windows.
- [x] Add candidate DXVK and VKD3D-Proton ARM64EC cross files and build scripts.
- [x] Add a Wine-prefix setup helper for the FEX ARM64EC module and graphics DLL overrides.
- [x] Add CI structural checks for source pins, cross files, and shell-script syntax.

## Quest video transport

- [x] Add the phone-side H.264 MediaCodec encoder and encoded-output callbacks.
- [x] Add a first-pass UDP H.264 sender with a 26-byte APCV packet header and fragmentation.
- [x] Add a Quest-side UDP receiver, packet reassembly, H.264 decoder, and SurfaceView display.
- [x] Register the Quest receiver as a standalone Android application module.
- [x] Add INTERNET permissions to the phone and Quest manifests.
- [x] Extend Android CI to build both the phone APK and Quest receiver APK.
- [ ] Confirm both APK builds pass after the Quest module was added.
- [ ] Wire phone UI controls to configure the Quest address and start/stop the UDP sender and encoder.
- [ ] Add an explicit test-pattern source and verify phone-to-Quest decoding independently of Wine.
- [ ] Improve UDP resilience (bounded reassembly lifetime, loss handling, and frame/keyframe recovery).
- [ ] Connect Wine/DXVK Vulkan presentation to the encoder surface; the current JNI only retains an `ANativeWindow` reference.
- [ ] Replace the 2D receiver with stereo/OpenXR presentation and add headset tracking and controller transport.

## Runtime and graphics validation still outstanding

- [ ] Validate the candidate FEX/Wine pair on an ARM64 Linux worker.
- [ ] Verify Wine loads FEX's ARM64EC module and execute a minimal x86-64 Windows test program.
- [ ] Validate the 32-bit WoW64 module separately; it is experimental and not part of the initial game target.
- [ ] Execute the Android/Bionic Wine build on a cloud worker and validate its outputs.
- [ ] Build FEX and both graphics components from their pinned sources and validate their PE/ARM64EC outputs.
- [ ] Build/test the Android Vulkan WSI patch and WineActivity/JVM execution together; the Android driver has not been compiled or exercised.
- [ ] Implement and validate Vulkan presentation to the MediaCodec encoder path.
- [ ] Package runtime files, Wine prefix template, licenses, and runtime configuration.
- [ ] Validate game launch, logging, process lifecycle, controller mapping, and Quest transport together.

## Explicitly not complete

The repository contains implementation scaffolding for Android/Bionic Wine, FEX ARM64EC, graphics DLL builds, WineActivity, Android Vulkan WSI, and a first-pass 2D UDP video path. It does not yet contain a validated complete runtime bundle or a device-tested Windows game session. The candidate FEX/Wine pair has not been proven compatible. The Android Vulkan driver patch has not been compiled and the JNI bridge does not route Wine/DXVK rendering to the MediaCodec encoder surface. The Quest receiver is a 2D SurfaceView prototype, not a stereo/OpenXR client. The old PE loader does not make x86-64 Windows games executable on ARM64 and is not a fallback.

## Next implementation order

1. Confirm the new phone and Quest APK builds.
2. Wire phone-side stream controls and the encoder/UDP transport lifecycle.
3. Add a test-pattern source and prove phone-to-Quest H.264 decoding independently of Wine.
4. Implement and validate the Android Vulkan-to-encoder presentation bridge.
5. Build and validate Bionic Wine, FEX ARM64EC, DXVK, and VKD3D-Proton from their pinned sources.
6. Validate a minimal Windows game before adding stereo/OpenXR, tracking, and controller support.

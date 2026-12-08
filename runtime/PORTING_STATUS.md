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
- [x] Add a separate x86_64/ARM64 cross-build script and manual workflow for FEX PE modules.
- [x] Add a minimal Android JNI host library, encoder-window ownership boundary, basic launcher UI, and WineActivity integration.
- [x] Add JNI Wine process launch/stop/status lifecycle and prefix initialization (requires a complete runtime bundle; game launch remains unvalidated).
- [x] Add an experimental Wine Android Vulkan WSI source patch mapping Win32 surfaces to Android native windows.
- [x] Add candidate DXVK and VKD3D-Proton ARM64EC cross files and build scripts.
- [x] Add a Wine-prefix setup helper for the FEX ARM64EC module and graphics DLL overrides.
- [x] Keep DXVK's `d3d10.dll` in the runtime bundle, Wine prefix copy list, and native/legacy DLL override registration.
- [x] Add CI structural checks for source pins, cross files, and shell-script syntax (manual-only during implementation).
- [x] Add a Google Colab notebook and x86_64 build orchestrator for the phone APK, Quest APK, Bionic Wine, FEX, graphics DLLs, and runtime bundle.

## Quest video transport

- [x] Add the phone-side H.264 MediaCodec encoder and encoded-output callbacks.
- [x] Add a first-pass UDP H.264 sender with a 26-byte APCV packet header and fragmentation.
- [x] Add a Quest-side UDP receiver, packet reassembly, H.264 decoder, and SurfaceView display.
- [x] Register the Quest receiver as a standalone Android application module.
- [x] Add INTERNET permissions to the phone and Quest manifests.
- [x] Extend Android CI to build both the phone APK and Quest receiver APK.
- [ ] Confirm both APK builds pass after the Quest module was added.
- [x] Add phone UI controls for Quest IP/port and start/stop the UDP sender and encoder.
- [x] Add an independent EGL/GLES test-pattern renderer targeting the MediaCodec input surface (source implementation only; not yet device-verified).
- [x] Make the Quest receiver UDP port configurable so it can match the phone host's port setting.
- [x] Serialize decoder reconfiguration, frame submission, and release across the receiver and surface lifecycle threads.
- [x] Skip standalone codec-configuration output buffers because SPS/PPS are already carried in the codec-format message.
- [x] Force keyframe recovery when packet assembly conflicts or video assemblies are evicted.
- [x] Bound Quest UDP packet sizes, in-flight frame assemblies, and stale assembly lifetime.
- [x] Add a source-level Wine Vulkan WSI route that acquires the encoder `ANativeWindow` through the native bridge.
- [x] Stop advertising Win32/FD external-memory, semaphore, and fence interoperability until handle conversion is implemented.
- [x] Set explicit Wine Unix/Windows DLL search paths in the Android Wine activity.
- [x] Add a phone launcher path that starts the encoder/transport before starting a Wine game session.
- [ ] Complete and verify WineActivity/JNI ownership, Wine process lifecycle, encoder-window symbol visibility across Android linker namespaces, and Vulkan presentation to a MediaCodec-compatible surface.
- [x] Add receiver-side keyframe gating and recovery after incomplete/dropped access units (periodic encoder keyframes are used; no reverse keyframe-request channel yet).
- [ ] Add audio transport from the phone host to the Quest, including Android playback capture permission flow, encoded audio framing, and Quest AudioTrack playback.
- [ ] Replace the 2D receiver with a real Quest OpenXR session and stereo swapchains; submit decoded left/right eye images, acquire headset/controller poses and button states, send controller input to the phone, and return haptic commands.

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

The repository contains source implementations for Android/Bionic Wine, FEX ARM64EC, graphics DLL builds, WineActivity, an experimental Android Vulkan WSI-to-encoder-window handoff, phone-side H.264/UDP streaming, and a 2D Quest receiver. It does not yet contain a validated complete runtime bundle or a device-tested Windows game session. The candidate FEX/Wine pair has not been proven compatible. The Android Vulkan driver patch has not been compiled, and the MediaCodec input surface has not been proven Vulkan-presentable. The Quest receiver is a 2D SurfaceView prototype, not a stereo/OpenXR client. The old PE loader does not make x86-64 Windows games executable on ARM64 and is not a fallback.

## Next implementation order

1. Finish WineActivity/JNI process, surface, and lifecycle integration; resolve remaining Bionic Wine runtime mismatches.
2. Reconcile FEX, DXVK, and VKD3D-Proton pinned sources and make the build scripts/package layout internally consistent.
3. Complete Quest audio, stereo/OpenXR rendering, tracking, controller input, and haptics.
4. Finish source-level runtime packaging and Google Colab build orchestration.
5. Only after source implementation is complete, perform the first builds and device validation.

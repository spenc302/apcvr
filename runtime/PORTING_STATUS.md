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
- [x] Make Wine source integration fail early when a required pinned patch cannot be applied, while recognizing APCVR's equivalent ARM64EC PE-path fix.
- [x] Add a separate x86_64/ARM64 cross-build script and manual workflow for FEX PE modules.
- [x] Add a pinned-source Wine/FEX ABI guard that compares Wine's ARM64EC BT callback exports and function-pointer return types against FEX BTInterface, the Wine syscall-dispatcher contract, ARM64EC/WoW64 module names, loader patches, and architecture flags (source check authored; not executed).
- [x] Add a minimal Android JNI host library, shared-frame IPC boundary, basic launcher UI, and isolated WineActivity integration.
- [x] Add JNI Wine process launch/stop/status lifecycle and prefix initialization (requires a complete runtime bundle; game launch remains unvalidated).
- [x] Add an experimental Wine Android Vulkan WSI source patch mapping Win32 surfaces to Android native windows.
- [x] Add candidate DXVK and VKD3D-Proton ARM64EC cross files and build scripts.
- [x] Verify DXVK and VKD3D-Proton build outputs are ARM64EC PE files before staging; reset pinned VKD3D source and rebuild from a clean Meson directory.
- [x] Clean component staging directories before copying build outputs and collect DXVK/VKD3D-Proton license files for the runtime bundle.
- [x] Require Wine, FEX, OpenXR SDK, DXVK, and VKD3D-Proton license files before assembling the runtime archive.
- [x] Add a build-time Android ELF dependency-closure and app-relative RUNPATH check; stage nested Termux shared libraries beside the Wine runtime to satisfy Bionic loading (not executed here).
- [x] Reject incomplete runtime archives before installation by checking Wine tools, Android driver components, FEX, DXVK, VKD3D-Proton, and OpenXR files.
- [x] Add a Wine-prefix setup helper for the FEX ARM64EC module and graphics DLL overrides.
- [x] Fix the native prefix initializer's environment-builder call so it matches the Quest IPC-aware environment contract.
- [x] Install the APCVR OpenXR provider DLL/manifest and register its ActiveRuntime path in the native prefix initializer.
- [x] Bundle both Wine-selected FEX modules (libarm64ecfex.dll and the experimental libwow64fex.dll) and all staged DXVK/VKD3D-Proton helper DLLs; install them into the Wine system32 prefix.
- [x] Route prefix creation, FEX/DXVK/VKD3D installation, and OpenXR registry registration through the native helper rather than repeatedly entering Wine through the Android Activity.
- [x] Isolate each interactive Wine session in a dedicated Android process and publish its PID/state through an app-private session marker so the host can monitor and retire it.
- [x] Replace Activity-result-dependent Wine teardown with an app-private session marker and host-side monitoring of the isolated `:wine` process, accounting for Wine's native `exit()` path.
- [x] Trace and document the pinned ARM64 Wine startup sequence: `start_main_thread`, per-thread signal-stack setup, wineserver handshake, `signal_start_thread`, and pthread-backed Windows thread creation. No separate ARM64 signal thread is required by this Wine implementation.
- [x] Add a pinned-source lifecycle guard for the ARM64 Wine startup ordering and initialize the Android JNI entry point's return-error buffer.
- [x] Remove the invalid cross-process encoder `ANativeWindow` lookup from Wine's `:wine` WSI; use the WineActivity-owned window and the host-side shared-frame EGL renderer instead.
- [x] Keep native prefix setup, wineserver shutdown, and WineActivity on the same app HOME/TMPDIR/WINEDLLPATH contract.
- [x] Add opt-in Wine debug logging through the app-private `winedebug` configuration file and `apcvr-wine.log` output.
- [x] Include DXVK D3D10 and D3D10Core consistently in the standalone prefix setup helper.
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
- [x] Periodically resend the H.264 codec configuration over the video channel and avoid resetting an already configured Quest decoder for identical format packets.
- [x] Release the MediaCodec encoder before releasing its input Surface, and release partially initialized Quest decoders when setup fails.
- [x] Add a source-level Wine Vulkan WSI route that uses the WineActivity-owned Android native window inside the isolated `:wine` process.
- [x] Stop advertising Win32/FD external-memory, semaphore, and fence interoperability until handle conversion is implemented.
- [x] Set explicit Wine Unix/Windows DLL search paths in the Android Wine activity.
- [x] Set an explicit `WINESERVER` executable in the isolated WineActivity environment.
- [x] Add a phone launcher path that starts the encoder/transport before starting a Wine game session.
- [x] Make phone-side Quest test/game stream startup transactional: catch transport, input-bind, encoder, and frame-renderer startup failures and stop partially initialized services instead of leaving a half-started stream.
- [x] Make Quest control-socket startup transactional and join the phone-side controller receiver thread during shutdown/restart.
- [x] Keep the phone-side encoder and Quest UDP transports in a connected-device foreground-service lifetime while the isolated Wine Activity is foreground.
- [x] Complete source integration for WineActivity/JNI ownership, isolated Wine process lifecycle, Vulkan WSI to the WineActivity-owned window, and the OpenXR shared-frame-to-EGL-to-MediaCodec path (source only; build/device verification remains outstanding).
- [x] Release replaced WineActivity Java Surface wrappers only after the native ANativeWindow handoff, preserving process-local WSI references.
- [x] Add a Wine Android WSI source guard for the Vulkan Android-surface mapping, graphics queue-family query, isolated process, and host encoder IPC boundary.
- [x] Wait for WineActivity's asynchronous client TextureView Surface registration before creating a Vulkan Android surface; return surface-lost rather than passing an unready window to the Vulkan loader.
- [x] Validate OpenXR projection swapchains belong to the submitting session and reject array sizes that exceed the two-eye compositor contract.
- [x] Add EGL OpenGL ES API binding and monotonic presentation timestamps before MediaCodec input-surface swaps.
- [x] Add receiver-side keyframe gating and recovery after incomplete/dropped access units (periodic encoder keyframes are used; no reverse keyframe-request channel yet).
- [x] Add a user-consented Android playback-capture foreground service, AAC encoder/UDP packet sender, Quest AAC decoder, and AudioTrack playback (source only; Android capture policy may exclude Wine game audio and the path is not device-verified).
- [x] Add the Khronos OpenXR Android loader, Quest immersive-HMD manifest category, native HMD discovery, an OpenXR session, and separate per-eye GLES swapchains with compositor frame submission (source only; not built or device-verified).
- [x] Add a bidirectional Quest control datagram channel for OpenXR Touch buttons, sticks, triggers, headset pose, left/right controller poses, and haptic commands (source only; not device-verified).
- [x] Align the phone-side XInput button mask with the Quest OpenXR Touch action bit layout, including menu/start and thumbstick clicks.
- [x] Connect the H.264 decoder to a SurfaceTexture-backed MediaCodec surface and composite it into both OpenXR eye swapchains (source only; not built or device-verified).
- [x] Add optional side-by-side stereo stream metadata, per-eye UV selection, and dynamic SurfaceTexture sizing in the Quest compositor; mono remains the default unless the phone announces SBS layout (phone-side D3D11 OpenXR producer now exists in source; not built or verified).
- [x] Add OpenXR Touch controller action bindings, tracked hand pose spaces, headset orientation and position, and controller haptic actions.
- [x] Extend Quest tracking telemetry through UDP, the phone JNI bridge, and the Wine XInput adapter to include headset position as well as controller poses (29-float state; source only; not built or verified).
- [x] Replace the invalid post-exec JNI symbol lookup with a shared mmap tracking-state file and a direct Wine-process UDP haptics return path; pass IPC configuration through the Wine process environment (source only; not built or verified).
- [x] Add a pinned Wine XInput 1.3/1.4 Unixlib patch that reads Quest state from shared memory and maps XInput rumble to Quest haptic UDP packets (source only; not built or verified).
- [x] Add a Windows ARM64EC OpenXR runtime provider with loader negotiation, `XR_KHR_D3D11_enable`, HMD/system/view/session lifecycle, D3D11 swapchain images, reference spaces, action state, and haptics (source only; not built or verified).
- [x] Pace the phone-side OpenXR `xrWaitFrame` loop against the remote headset's 72 Hz target without adding catch-up latency after missed deadlines.
- [x] Correct the provider's global extension enumeration signature and reject only non-empty API-layer names; keep extension discovery aligned with the OpenXR loader contract.
- [x] Add D3D11 eye-image readback at `xrEndFrame` and publish left/right views as side-by-side RGBA into a fixed shared-frame file (source only; CPU readback performance unverified).
- [x] Add an Android EGL consumer for the shared side-by-side frame file and route it into the existing MediaCodec encoder input surface (source only; not built or device-verified).
- [x] Replace unsynchronized Kotlin mmap polling with a native acquire-ordered APCX frame reader that copies stable frames into a direct ByteBuffer before EGL upload.
- [x] Reuse D3D11 staging readback textures per swapchain image/array slice and validate the OpenXR D3D11 device against the advertised DXGI adapter.
- [x] Pin Khronos OpenXR SDK headers, add an ARM64EC provider cross-build script, include the DLL/manifest in runtime packaging, and register the runtime manifest in the Wine prefix (build pipeline authored; not run).

## Runtime and graphics validation still outstanding

- [x] Add a pinned-source Wine/FEX ARM64EC ABI verifier for Wine BT callbacks, FEX export definitions, Wine syscall-dispatcher discovery, ARM64EC PE lookup and loader module selection.
- [x] Add a post-link FEX PE verifier for the actual ARM64EC machine type and complete export table (not yet run; first build remains deferred).
- [ ] Validate the candidate FEX/Wine pair on an ARM64 Linux worker.
- [ ] Verify Wine loads FEX's ARM64EC module and execute a minimal x86-64 Windows test program.
- [ ] Validate the 32-bit WoW64 module separately; it is experimental and not part of the initial game target.
- [ ] Execute the Android/Bionic Wine build on a cloud worker and validate its outputs.
- [ ] Build FEX and both graphics components from their pinned sources and validate their PE/ARM64EC outputs.
- [ ] Validate the complete PE import closure and Android ELF shared-library dependency closure after the first runtime build.
- [ ] Build/test the Android Vulkan WSI patch and WineActivity/JVM execution together; the Android driver has not been compiled or exercised.
- [ ] Validate Wine Vulkan presentation to the WineActivity window and the separate shared-frame EGL/MediaCodec path; do not assume direct Vulkan presentation to MediaCodec without explicit interop.
- [x] Author runtime bundle packaging, Wine prefix DLL/manifest installation, license collection, and active-runtime registry configuration (source only; package not built or validated).
- [x] Reconcile the FEX ARM64EC/WoW64 module paths across build staging, runtime archive, Wine prefix installation, and Wine's system32 ARM64EC loader path.
- [x] Add source-level runtime-layout checks covering the archive, prefix installers, Wine DLL search paths, and DXVK/VKD3D output directories.
- [x] Add source-level OpenXR presentation checks covering the D3D11 readback header, native frame reader, EGL renderer, MediaCodec input Surface, and Wine process environment.
- [ ] Validate game launch, logging, process lifecycle, controller mapping, and Quest transport together.

## Explicitly not complete

The repository now contains source for both the Quest Android OpenXR client and an initial phone-side Windows ARM64EC OpenXR provider. The Windows provider advertises D3D11, exposes stereo swapchains, maps Quest tracking/actions/haptics, and copies the two released eye images into a side-by-side shared frame file consumed by an Android EGL renderer feeding MediaCodec. This is a first graphics binding only: D3D12 and Vulkan OpenXR bindings are not implemented, D3D11 CPU readback may be a major performance bottleneck, and additional OpenXR core/extension commands may be needed by individual games. The provider, Wine XInput IPC, native APCX frame reader, Quest frame bridge, Wine Android Vulkan patch, AAC audio path, and runtime packaging have not been built or device-verified. Android playback capture may exclude Wine game audio depending on Android audio usage and capture policy. No complete runtime bundle or device-tested Windows game session exists. A source-level FEX/Wine ABI guard now checks the expected BT callback exports and Wine syscall-dispatcher contract, but the candidate pair has not been proven binary-compatible until built and smoke-tested. The old PE loader does not make x86-64 Windows games executable on ARM64 and is not a fallback.

## Next implementation order

1. Finish static source review of the Wine Android Vulkan WSI and the OpenXR-to-EGL-to-MediaCodec handoff; resolve any remaining source defects without running builds.
2. Review the pinned DXVK/VKD3D-Proton source options, PE import closure and Wine native overrides as one graphics runtime.
3. Complete any game-required OpenXR core commands/extensions; the current phone provider is D3D11-only and the CPU readback path remains a performance limitation.
4. Finish Colab/runtime orchestration and documentation while keeping all builds and tests deferred.
5. Only after source implementation is declared complete, perform the first builds and device validation.

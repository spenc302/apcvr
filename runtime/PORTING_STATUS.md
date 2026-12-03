# Porting status

Last architecture/build-scaffold update: 2026-12-03.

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
- [x] Add a minimal Android JNI host library, encoder-window ownership boundary, and basic launcher UI.
- [x] Add an Android NDK CI workflow to compile the ARM64 JNI bridge (workflow run still pending).
- [x] Add JNI Wine process launch/stop/status lifecycle and prefix initialization (requires a complete runtime bundle; game launch remains unvalidated).
- [x] Add an experimental Wine Android Vulkan WSI source patch mapping Win32 surfaces to Android native windows.
- [ ] Validate the candidate FEX/Wine pair on an ARM64 Linux worker.
- [ ] Verify Wine loads FEX's ARM64EC module and execute a minimal x86-64 Windows test program.
- [ ] Validate the 32-bit WoW64 module separately; it is experimental and not part of the initial game target.
- [x] Add a pinned DXVK ARM64EC Meson cross file and build script.
- [x] Add a pinned VKD3D-Proton ARM64EC Meson cross file and build script.
- [x] Add a Wine-prefix setup helper for the FEX ARM64EC module and graphics DLL overrides.
- [x] Add CI structural checks for source pins, cross files, and shell-script syntax.
- [ ] Execute the Bionic Wine build on a cloud worker, build FEX and both graphics components, and validate their outputs.
- [ ] Run and validate the Android/Bionic Wine build and FEX ARM64EC module builds on cloud workers; the separate glibc broker path is retained only as fallback.
- [ ] Define and implement the Android/Wine Unix-side host bridge.
- [ ] Build/test the Android Vulkan WSI patch and integrate WineActivity/JVM execution; the current JNI child-process launcher cannot use the Android driver's Java window callbacks.
- [ ] Implement and validate Vulkan presentation to the MediaCodec encoder path; the current JNI only retains the encoder `ANativeWindow`.
- [ ] Package runtime files, Wine prefix template, licenses, and runtime configuration.
- [ ] Add ARM64 Linux CI build and artifact verification.
- [ ] Complete game launch lifecycle, logging, controller mapping, and Quest transport integration.

## Explicitly not complete

The repository now contains candidate source pins, cloud build workflows, and process lifecycle code, but
no validated complete runtime bundle, device-tested Wine prefix, or complete Android Vulkan/MediaCodec bridge has been produced. The
candidate FEX/Wine pair has not been proven compatible. The old PE loader does
not make x86-64 Windows games executable on ARM64 and is not a fallback.

## Immediate implementation sequence

1. Run `runtime/build_arm64ec.sh` on an ARM64 Linux worker with llvm-mingw.
2. Resolve any upstream build or FEX/Wine integration issues; verify the
   ARM64EC module loads in Wine.
3. Execute a minimal x86-64 Windows test program before graphics work.
4. Cross-build DXVK and VKD3D-Proton for the ARM64EC Windows ABI.
5. Implement Android integration behind Wine's Unix-side boundary.
6. Validate Vulkan presentation/encoder interop, then package the runtime.

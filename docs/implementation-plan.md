# AP-CVR implementation plan

This plan records the work implied by the design discussion. It is ordered to avoid building a partial duplicate of an existing Windows runtime.

## 1. Establish the real application baseline

- [ ] Add/identify the Android application module and package namespace.
- [ ] Confirm the actual Gradle, Android Gradle Plugin, NDK, CMake, and minimum API versions.
- [ ] Inventory runtime assets already present or intended to be included: Wine, Box64, DXVK, Vulkan loader/driver interfaces, and related libraries.
- [ ] Identify the actual launch path and ownership of the Windows process/runtime.
- [ ] Confirm the VR runtime/session API and controller input source.

## 2. Define win32core's scope

- [ ] Map each proposed API area to an existing runtime implementation or a genuine AP-CVR-specific gap.
- [ ] Define the native ABI and exported symbols.
- [ ] Define ownership and lifetime for game sessions, handles, and Android objects.
- [ ] Specify error reporting and game-status states.
- [ ] Keep unsupported APIs explicit; do not return fake success for unimplemented behavior.

## 3. Native library

- [ ] Create the CMake project for `libwin32core.so`.
- [ ] Add the core integration interfaces.
- [ ] Add graphics integration only at the boundary required by the selected runtime.
- [ ] Add controller/XInput and haptic routing.
- [ ] Add audio/runtime API integration only where the runtime does not already provide it.
- [ ] Add the export map and verify the exported ABI.

## 4. Android/JNI integration

- [ ] Add the Kotlin JNI bridge in the AP-CVR app's actual namespace.
- [ ] Load the native library from the application.
- [ ] Connect launch, status, and haptic calls to the real native implementation.
- [ ] Handle Android activity and VR-session lifecycle safely.
- [ ] Package the native library under `jniLibs/arm64-v8a` or use the configured native build output.

## 5. Build integration

- [ ] Add `externalNativeBuild`/CMake integration to the real app module.
- [ ] Add a reproducible NDK build script.
- [ ] Ensure the script resolves the Android SDK/NDK paths from the build environment instead of assuming a developer-specific path.
- [ ] Verify the produced library ABI and exported symbols.
- [ ] Integrate the library into the APK packaging process.

## 6. Validation (deferred until implementation is complete)

- [ ] Build the native library.
- [ ] Build/package the Android application.
- [ ] Verify JNI loading and symbol resolution.
- [ ] Verify runtime launch/status handling.
- [ ] Verify controller input and haptic routing.
- [ ] Verify graphics and audio integration against the actual runtime.

## Completion criteria

The work is not complete merely because `libwin32core.so` compiles. Completion requires a working integration with the actual Windows runtime and Android/VR application, with real implementations behind every advertised JNI/API operation.

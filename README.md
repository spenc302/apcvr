# AP-CVR

Project workspace for the Android/Windows VR runtime integration described in the local AI design conversation.

The initial layout follows the proposal as provided, including the `com.androidvrhost.windows` Kotlin package, `app/src/main` application paths, `win32core` native source tree, and the NDK build script.

## Native target

- Library: `libwin32core.so`
- ABI: `arm64-v8a`
- Android API: 30
- NDK: 28.2.13676358
- Build: CMake

## Current implementation boundary

The repository contains the requested project structure, JNI surface, build integration, and native module scaffolding. The named low-level runtime source artifacts from the local AI conversation were not supplied as source files in the material available here, so their implementations are explicitly marked as stubs rather than falsely represented as copied or complete Windows compatibility code. A functional Windows game runtime still requires the actual loader, syscall/API, graphics, and runtime integration implementations.

# AP-CVR integration notes

## Proposed Android bridge

The earlier design discussion proposed a Kotlin JNI bridge with these native operations:

```kotlin
nativeLaunchGame(gamePath: String, prefixPath: String)
nativeInjectHaptic(
    sessionId: Long,
    controller: Int,
    amplitude: Float,
    durationMs: Int
)
nativeGetGameStatus(sessionId: Long)
```

These are proposed interface shapes only. Return types, nullability, threading, session ownership, error representation, and exact JNI symbol names must be finalized alongside the native implementation. The declarations must not be wired into the application until the corresponding native functions exist.

## Proposed build script parameters

The example build setup in the discussion used:

- NDK: `28.2.13676358`
- Android API: `30`
- ABI: `arm64-v8a`
- Build system: CMake
- Output: `libwin32core.so`

The proposed packaging destination was:

```text
app/src/main/jniLibs/arm64-v8a/libwin32core.so
```

The actual module path and namespace must be taken from AP-CVR's application structure when it is added. The repository currently has no app module, so this destination is a proposal rather than a verified path.

## Referenced source files not present in the imported discussion

The discussion referred to implementation material with names including:

- `ntdll_syscalls.h`
- `handle_table.h`
- `pe_loader.h`
- `kernel32_file.c`
- `d3d11_device.cpp`
- `icd_swapchain.cpp`
- `android_main.cpp`
- CMake configuration and linker/export map files

The actual contents of these files were not included in the material available for this repository import. They have not been fabricated or represented as implemented. They should be added from the original source material when available.

## Integration rules

1. Keep one authoritative implementation of each runtime responsibility.
2. Reuse Wine/Box64/DXVK functionality when it already covers the required behavior.
3. Keep Android/VR-specific integration in the AP-CVR boundary.
4. Do not advertise arbitrary Windows game compatibility based on a loader stub or a successful native-library build.
5. Make unsupported functionality fail clearly rather than silently behaving as if it worked.

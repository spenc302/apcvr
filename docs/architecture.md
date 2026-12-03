# AP-CVR architecture proposal

## Goal

Create an Android-native integration layer for the AP-CVR application that connects the Windows-game runtime environment with Android and VR-specific services. The proposal calls this custom native component **win32core**, built as `libwin32core.so`.

The component is intended to provide AP-CVR-specific glue and selected native interfaces. It is not intended to replace a full Windows compatibility stack.

## Proposed source layout

```text
win32core/
├── CMakeLists.txt
├── core/
│   ├── ntdll/
│   ├── kernel32/
│   ├── loader/
│   ├── handle/
│   ├── tls/
│   └── sync/
├── graphics/
│   ├── dxgi/
│   ├── d3d11/
│   └── vulkan_icd/
├── input/
│   └── xinput/
├── audio/
│   └── xaudio2/
├── runtime/
│   ├── advapi32/
│   ├── shell32/
│   └── winhttp/
├── android/
└── exports.map
```

This is the proposed organization from the design discussion. Directories are responsibility boundaries, not a claim that each API has already been implemented.

## Responsibility boundaries

### Core and loader

- Windows process/module loading integration.
- Selected `ntdll` and `kernel32` compatibility interfaces needed by the runtime.
- Handle, thread-local-storage, and synchronization support.
- Keep the boundary explicit with the existing Windows runtime rather than creating a second, partial implementation of the same services.

### Graphics

- DXGI/D3D11-facing integration points.
- Vulkan-facing Android graphics integration.
- Coordinate with the existing graphics translation layer where one is already supplied by the runtime.
- Do not implement a second DXVK-like translation stack under a different name.

### Input and haptics

- XInput-compatible controller interface where required.
- Route VR controller state and haptic requests through the Android/VR host interface.

### Audio and runtime APIs

- XAudio2 integration points.
- Selected runtime-facing APIs such as `advapi32`, `shell32`, and `winhttp`.
- Implement only the surface required by the chosen runtime and target applications.

### Android boundary

- JNI entry points and Android-specific lifecycle integration.
- Native library loading and status reporting.
- VR session/controller integration.

## Existing runtime components

The design discussion identifies Wine, Box64, and DXVK as existing runtime components/fallback layers:

- **Wine** supplies the substantial Windows API compatibility environment.
- **Box64** supplies x86-64 userspace CPU translation on ARM64.
- **DXVK** translates supported Direct3D interfaces to Vulkan.

Their exact role and packaging in AP-CVR must be established from the actual repository/runtime assets before implementation. AP-CVR should integrate with these components rather than casually duplicating them.

## Runtime limitation

A custom PE loader, syscall declarations, and a small set of Win32 stubs cannot run arbitrary Windows games. Compatibility requires a coherent implementation of the Windows API and process/runtime environment, CPU translation where architectures differ, graphics translation, and the necessary Android/VR integration. The custom library must be scoped accordingly.

## Build target proposed in the discussion

- Android NDK build.
- ABI: `arm64-v8a`.
- Native output: `libwin32core.so`.
- Proposed NDK version in the example: `28.2.13676358`.
- Proposed Android API level in the example: `30`.
- CMake-based native build.

These are imported proposal values, not yet verified against the AP-CVR Gradle project or target device requirements.

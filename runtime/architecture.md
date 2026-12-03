# Runtime architecture

## Process and ABI model

```text
Android app (ARM64 / Kotlin)
  ├─ launch/configure runtime prefix
  ├─ Quest controller + tracking input
  ├─ MediaCodec video encoder + Quest transport
  └─ narrow JNI/native host bridge
       |
       v
Native ARM64 Wine runtime (Android/Linux host ABI)
  ├─ Wine server + ntdll + ARM64 Unix libraries
  ├─ Wine ARM64EC Windows libraries
  ├─ FEX ARM64EC module  <--- x86-64 Windows game instructions
  ├─ Wine WoW64 support
  ├─ FEX AArch64 WoW64 module <--- 32-bit x86 Windows instructions
  └─ Wine DLL loader / registry / process / thread / exception model
       |
       v
Windows-format graphics DLLs loaded by Wine
  ├─ DXVK (DXGI + D3D10/11; ARM64EC build)
  └─ VKD3D-Proton (D3D12; ARM64EC build)
       |
       v
Wine-native ARM64 Vulkan implementation
       |
       v
Android host bridge -> phone GPU -> encoder -> Quest
```

## Why ARM64EC

ARM64EC is the ABI boundary that permits translated x86-64 code to call compatible ARM64 system libraries. FEX provides the CPU translation module; Wine supplies the Windows API/process environment and the ABI transitions. This avoids running an entire x86-64 Linux Wine distribution under a second Linux emulator.

The WoW64 side is a separate build target for 32-bit Windows applications. It must not be conflated with ARM64EC's 64-bit x86-64 support.

## Graphics loading

The game imports Windows DLL names such as `dxgi.dll` and `d3d11.dll`. Wine loads the ARM64EC Windows-format DXVK DLLs through its standard DLL loading and override rules. The Windows-format DXVK code then reaches the native ARM64 Wine/Vulkan side through supported Wine interfaces.

The Android-native WSI work in the DXVK fork is not yet the complete integration. It must be reconciled with Wine's WSI/Unix-driver boundary and Android's Vulkan surface rules. Android ELF DXVK builds and Windows ARM64EC DXVK DLL builds are different artifacts and must not be interchanged.

## Android host boundary

Keep Android-specific operations behind a small native host layer. The preferred boundary is a Wine Unix-side driver/library plus a JNI-facing Android service. Avoid exposing Bionic-only pointers or objects directly to glibc-built code unless the runtime is deliberately built against the Android/Bionic ABI.

The encoder surface must be treated as an external producer surface with explicit ownership. Verify Vulkan surface support. If direct presentation is unavailable, use a GPU copy/interop stage into a Vulkan-presentable Android surface or a GLES/EGL path. Never assume that creating a MediaCodec input surface makes it a valid Vulkan swapchain target.

## Legacy implementation

`win32core/core/loader/pe_loader.c`, `graphics_exports.cpp`, handcrafted API stubs, and direct PE entrypoint invocation are not part of this architecture. They remain in the repository as historical prototype code only and are no longer included by the Android Gradle build.

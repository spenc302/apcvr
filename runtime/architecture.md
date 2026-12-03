# Runtime architecture

## Process and ABI model

```text
Android app (ARM64 / Kotlin)
  ├─ launch/configure runtime prefix
  ├─ Quest controller + tracking input
  ├─ MediaCodec video encoder + Quest transport
  └─ narrow JNI-facing Android host service
       |
       v
Native AArch64 Wine runtime
  ├─ wineserver + ntdll + ARM64 Unix libraries
  ├─ ARM64EC Windows libraries / Windows ABI support
  └─ Wine DLL loader, process/thread/exception/registry model
       |
       +------------------------------+
       |                              |
       v                              v
FEX ARM64EC module              Native ARM64 Windows DLLs
  x86-64 game code                ARM64/ARM64EC-compatible APIs
       |                              |
       +---------------+--------------+
                       |
                       v
Windows-format graphics DLLs loaded by Wine
  ├─ DXVK ARM64EC (DXGI + D3D10/11)
  └─ VKD3D-Proton ARM64EC (D3D12)
                       |
                       v
Wine-native ARM64 Vulkan implementation
                       |
                       v
Android host bridge -> phone GPU -> encoder -> Quest
```

## Why ARM64EC

ARM64EC is the Windows ABI boundary that permits translated x86-64 code to
interoperate with compatible ARM64 Windows libraries. FEX provides the
ARM64EC CPU translation module; Wine supplies the Windows API/process
environment and ABI transitions. This avoids running an entire x86-64 Linux
Wine distribution under a second Linux emulator.

The AArch64 WoW64 module is a distinct 32-bit x86 compatibility path. It is
not required for the initial x86-64 game target and is treated as experimental
until a real 32-bit application is validated end-to-end.

## Graphics loading

The game imports Windows DLL names such as `dxgi.dll` and `d3d11.dll`. Wine
loads the Windows-format ARM64EC DXVK DLLs through its standard DLL loading and
override rules. The Windows-format DXVK code reaches the native ARM64
Wine/Vulkan side through supported Wine interfaces.

The Android-native WSI work in the DXVK fork is not yet the complete
integration. It must be reconciled with Wine's WSI/Unix-driver boundary and
Android's Vulkan surface rules. Android ELF DXVK builds and Windows ARM64EC
DXVK DLL builds are different artifacts.

## Android host boundary — unresolved runtime ABI gate

The current Wine/FEX build scaffold targets **ARM64 Linux with a glibc
userspace**, following the upstream FEX ARM64EC build model. It does not yet
produce Android-Bionic Wine binaries. This distinction is critical: an
Android app cannot safely load Bionic `libvulkan.so`, `libandroid.so`, or
MediaCodec libraries into a glibc Wine process as though they shared one ABI.

Before packaging, choose and validate one of these host strategies:

1. **Native Android/Bionic Wine port:** build the Wine Unix side and required
   native libraries for Android's Bionic ABI, retaining the ARM64EC Windows
   DLL/FEX module integration. This is the preferred end state if the selected
   Wine fork can be ported cleanly.
2. **Separate glibc runtime process plus Android broker:** run Wine/FEX inside
   a controlled ARM64 glibc userspace and communicate with a Bionic Android
   service over a documented IPC boundary. Vulkan presentation, native-window
   ownership, encoder integration, and input must cross that boundary through
   explicit handles/protocols; do not pass raw Bionic pointers into glibc.

The repository currently implements neither strategy. The JNI library only
retains an `ANativeWindow` reference and returns `-ENOSYS` for game launch.

The encoder surface must be treated as an external producer surface with
explicit ownership. Verify Vulkan surface support. If direct presentation is
unavailable, use a GPU copy/interop stage into a Vulkan-presentable Android
surface or a GLES/EGL path. Never assume that creating a MediaCodec input
surface makes it a valid Vulkan swapchain target.

## Legacy implementation

`win32core/core/loader/pe_loader.c`, `graphics_exports.cpp`, handcrafted
API stubs, and direct PE entrypoint invocation are not part of this
architecture. They remain as historical prototype code only and are not
included by the Android Gradle build.

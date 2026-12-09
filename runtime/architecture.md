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
packaged because the pinned Wine loader selects it when a 32-bit process is
started, but it remains experimental and does not imply validated 32-bit game
support until a real application is exercised end-to-end.

A source-level ABI guard now compares the pinned Wine ARM64EC signal-handler
callback set with the pinned FEX module's PE exports, checks Wine's syscall
dispatcher contract, confirms the ARM64EC build target, and checks that the
Android build applies the AMD64-to-AArch64 Windows DLL search-path adjustment.
This catches source/API drift before the FEX build is attempted, including
callback names and return types. It does not prove binary compatibility: the
resulting DLLs still need to be built, loaded by Wine, and exercised with an
x86-64 Windows smoke program.

## Quest tracking and input IPC

The Quest app sends headset orientation and position, both controller poses,
sticks, triggers, and buttons to the phone over the control UDP channel. The
phone JNI bridge writes a fixed 29-float state record into a file-backed shared
mapping under the app-private runtime directory. Wine's XInput Unix side reads
that mapping with a sequence counter and rejects stale samples. XInput rumble
is sent directly from Wine to the Quest haptic UDP endpoint; the endpoint is
passed to WineActivity as environment configuration. This avoids relying on
JNI symbols or native pointers crossing a process boundary. The IPC path is
source-integrated but not built or verified.

## Graphics loading

The game imports Windows DLL names such as `dxgi.dll` and `d3d11.dll`. Wine
loads the Windows-format ARM64EC DXVK DLLs through its standard DLL loading and
override rules. The Windows-format DXVK code reaches the native ARM64
Wine/Vulkan side through supported Wine interfaces.

The pinned graphics build stages the public DXVK and VKD3D-Proton
Direct3D DLLs plus any additional helper DLLs emitted by those projects. The
runtime bundle preserves those helper files, and prefix initialization copies
the complete staged DLL set into Wine's system32 directory so dependent PE
imports can resolve beside the game-facing entry points. The runtime still
requires an import-closure check against the built Wine DLL set and a real
Wine load smoke test.

The Quest-side OpenXR client has its own Android OpenXR runtime, two eye
swapchains, and a video compositor. It accepts a mono mirror or an encoded
side-by-side stereo frame and samples the corresponding half for each eye.

The phone-side Windows OpenXR provider now exists as source under
`runtime/openxr_provider/`. It is a Windows ARM64EC DLL that negotiates with
the Windows OpenXR loader, advertises `XR_KHR_D3D11_enable`, exposes a
stereo HMD/session, creates D3D11 swapchain textures, implements reference
spaces and common action states, and maps Quest controller haptics back to
the headset. Quest tracking is read from the existing 29-float shared mapping.
The runtime manifest is copied beside the DLL into the Wine prefix and
registered at `HKLM\\Software\\Khronos\\OpenXR\\1\\ActiveRuntime`.

The ARM64EC translation module is staged by FEX as
`libarm64ecfex.dll`. Wine's pinned ARM64EC loader patch selects that exact
module from `C:\\windows\\system32\\libarm64ecfex.dll`; prefix setup
copies the FEX DLL into that location and writes the matching
`HKLM\\Software\\Microsoft\\Wow64\\amd64` value. The optional
`libwow64fex.dll` is staged separately for the experimental 32-bit path.
The source ABI guard compares Wine's BT callback declarations and module
selection with FEX's export definition and Wine syscall-dispatcher contract.
A post-link guard checks the actual ARM64EC PE export table. These checks are
wired into the source build scripts but have deliberately not been run yet.

At `xrEndFrame`, the provider copies the two released D3D11 eye images into a
side-by-side RGBA shared frame file. Readback staging textures are cached per
swapchain image and array slice instead of being allocated for every eye on
every frame. The phone-side native bridge maps the APCX file read-only and
uses acquire-ordered sequence reads plus a second sequence check before
copying a stable frame into a direct ByteBuffer. The EGL renderer uploads that
buffer to a GLES texture, assigns a monotonic EGL presentation timestamp,
and submits it to the existing MediaCodec input surface. The renderer owns
that EGL context on its worker thread; Wine never receives the encoder Surface
or its native pointer. This is an initial D3D11-only implementation. It still
performs synchronous CPU readback and a CPU copy, so it may be a significant
performance bottleneck; it is not a low-latency GPU interop path. D3D12 and Vulkan OpenXR
graphics bindings, additional OpenXR extensions, and broader game
compatibility remain unimplemented. All provider and frame transport changes
are source-only and have not been built or device-verified.

The Android-native WSI work in the DXVK fork is not the primary Quest
presentation path. The Windows ARM64EC DXVK DLLs use Wine's Android Vulkan
user-driver WSI against the WineActivity window inside the isolated `:wine`
process. The MediaCodec input Surface belongs to the main phone-host process
and is deliberately not passed as a raw native pointer across that process
boundary. The OpenXR provider writes side-by-side eye images to the shared
frame file; the main-process `QuestStereoFrameRenderer` consumes that file
and renders into the MediaCodec Surface. This avoids depending on an
unavailable cross-process JNI symbol lookup or assuming that a MediaCodec
Surface is directly Vulkan-presentable. Android ELF DXVK builds and Windows
ARM64EC DXVK DLL builds are different artifacts.

## Android host boundary — Bionic Wine is the preferred path

The earlier ARM64 Linux/glibc build scaffold remains available as a reference,
but it is no longer the primary Android direction. APCVR now pins the
GameNative Wine Android/Bionic branch and includes
`runtime/build_android_bionic_wine.sh`. That reference build uses the Android
NDK for Wine's Unix ELF side, ARM64EC/AArch64/i386 PE targets, llvm-mingw, and
a Termux sysroot. The build stages Termux shared libraries (including
nested PulseAudio and plugin dependencies) into the app-private runtime and
checks every staged ELF `DT_NEEDED` entry against the bundle or the NDK's
public Android system libraries. It also requires app-relative `$ORIGIN`
RUNPATHs on the Wine loader and Android Unix driver. APCVR patches the
upstream build helper to enable `wineandroid.drv` and adds a Vulkan
Android-surface implementation. The Android driver obtains the WineActivity
window from the Wine window implementation inside the `:wine` process. The
Vulkan WSI creates a client surface from that process-local window, waits
briefly for asynchronous TextureView Surface registration, and releases its
native-window reference when the Vulkan surface is destroyed. WineActivity
releases replaced Java `Surface` wrappers only after notifying the native
driver, allowing the driver's acquired `ANativeWindow` reference to remain
valid. The main-process MediaCodec surface is reached only through the shared
OpenXR frame-file renderer described above. Source guards now check the Vulkan
extension mapping, graphics queue-family query, and process ownership. This is
source integration only; it has not been compiled or validated.

This is a more direct fit than loading Bionic libraries into a separate glibc
process. It is nevertheless experimental: the APCVR build has not run, and
the selected Wine branch, FEX ARM64EC module, and graphics DLLs have not yet
been validated together.

The glibc runtime plus Android broker remains a fallback only. If used, Vulkan
presentation, native-window ownership, encoder integration, and input must
cross the boundary through explicit IPC and transferable handles; never pass
raw Bionic pointers into a glibc process.

The Wine source-build path now applies an Android Vulkan WSI patch to `wineandroid.drv`, mapping Win32 Vulkan surfaces to `VK_KHR_android_surface` over the Android driver's native window. This patch is experimental and has not yet passed a Wine build or device test.
The normal launcher path starts `org.winehq.wine.WineActivity` in the dedicated
`:wine` process, loads the Bionic Wine `ntdll.so` there, and enters Wine through
its `wine_init` JNI entry point. The Android WSI uses that process's own
WineActivity window; the host process's encoder surface is never passed as a
native pointer into Wine.
The separate `Win32CoreBridge.nativeLaunchGame` helper remains an alternate
`posix_spawn` launcher and is not the path used by the current MainActivity
game button. The Quest XInput state channel uses a file-backed shared mapping
and direct UDP haptics so it also works when Wine runs as a separate process.
The runtime bundle and either launch path remain unvalidated on device.

### Wine process and signal-thread startup

The pinned Android/Bionic Wine entry point is invoked synchronously from a
background Java thread through `wine_init`. Wine's ARM64 startup order is
preserved: `start_main_thread` allocates the first TEB, calls
`signal_init_threading`, initializes the server connection and per-thread
pipes, maps the shared process state, loads ntdll, and calls
`server_init_process_done`. That completion routine installs the process
signal handlers, completes the wineserver handshake, and transfers control
through the ARM64 assembly `signal_start_thread` trampoline. The trampoline
builds the initial syscall frame on Wine's kernel stack and enters
`RtlUserThreadStart` through Wine's syscall dispatcher.

There is no separate ARM64 signal thread in this Wine path:
`signal_init_threading` is intentionally empty in `signal_arm64.c`.
Signal handling is installed per process by `signal_init_process`, while
`init_thread_pipe` installs each Wine thread's alternate signal stack and
creates its server reply/wait pipes. Additional Windows threads are backed by
pthreads using Wine-allocated TEB and kernel-stack memory; `start_thread`
registers the TEB/TLS state, performs `server_init_thread`, and enters the
same architecture-specific signal trampoline. Android integration must retain
this order and must not substitute a generic Java or pthread entrypoint for
Wine's context setup.

Wine's normal last-thread shutdown reaches `exit_process` and
`process_exit_wrapper`, which calls native `exit()`. Since the Wine Activity
runs in the dedicated Android `:wine` process, the process can disappear
without delivering an Activity result to the phone host. APCVR therefore
records a small app-private Wine session state file and has MainActivity monitor
the isolated process by PID/name. Once it exits or reports a startup failure,
the host requests wineserver shutdown and stops the Quest stream. This source
lifecycle integration has not yet been built or exercised on device.

The encoder surface belongs only to the main phone-host process. Wine's
Android Vulkan WSI obtains the WineActivity-owned native window inside the
isolated `:wine` process and presents there; it never receives the host
MediaCodec pointer. The Quest output path is separate: the Windows OpenXR
provider writes eye images to the shared APCX file, and the host EGL renderer
submits them to MediaCodec. Never assume that a MediaCodec input surface is
automatically a valid Vulkan swapchain target.

## Legacy implementation

`win32core/core/loader/pe_loader.c`, `graphics_exports.cpp`, handcrafted
API stubs, and direct PE entrypoint invocation are not part of this
architecture. They remain as historical prototype code only and are not
included by the Android Gradle build.

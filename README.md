# AP-CVR

AP-CVR is an Android-hosted Windows PCVR runtime for a Meta Quest headset. The Android phone is the compute host; the Quest is the headset, controller/tracking endpoint, and encoded-video receiver. The project is designed to be developed and built from a phone using cloud/remote build infrastructure—no Windows PC is part of the runtime architecture.

## Selected execution architecture

**Native Android/Bionic ARM64 Wine + FEX's ARM64EC compatibility backend.**

- Wine's Unix side is targeted as native Android/Bionic AArch64 code using the pinned GameNative Android Wine fork and Android NDK build path.
- FEX supplies the x86-64 (ARM64EC) and 32-bit x86 (WoW64) CPU compatibility modules integrated with Wine.
- Wine owns Windows process, PE/DLL loading, NT, registry, threading, synchronization, and Win32 API semantics.
- DXVK and VKD3D-Proton provide Direct3D translation through Wine's graphics/DLL loading path.
- Android-specific host integration must connect Wine's native ARM64 Vulkan path to the phone GPU, MediaCodec encoder, and Quest transport.
- The app is the launcher/configuration/controller/transport frontend; it is not a replacement Windows kernel or a second PE loader.

This direction deliberately does **not** use Box64 + x86-64 Linux Wine, an x86-64 Linux root filesystem, or the custom in-process PE loader as the game execution engine. FEX's ARM64EC/WoW64 Wine integration is distinct from the ordinary Linux FEX emulator mode.

## Repository map

- `app/`: Android phone host, WineActivity integration, MediaCodec encoder, UDP transport, and JNI Vulkan-window handoff.
- `quest-client/`: standalone Quest 2D H.264 UDP receiver prototype.
- `runtime/`: architecture, dependency sources, build requirements, and porting status for Wine/FEX.
- `third_party/dxvk/`: the project's pinned DXVK fork/submodule; the Windows ARM64EC build is intended to use Wine's Android Vulkan user-driver WSI.
- `win32core/`: **legacy prototype only**. Its PE loader, handcrafted Win32/NT stubs, and direct DXVK export resolver are not the selected game runtime and are excluded from the Android app build.

## Important status

The repository has source for the Android/Bionic Wine + FEX architecture, phone-to-Quest H.264 transport, a Quest OpenXR stereo session, per-eye compositor, headset/controller tracking, haptic return, and a Wine XInput adapter. The Quest compositor supports a mono mirror and an optional side-by-side stereo input layout. However, the phone-side Windows OpenXR runtime/provider that receives a game's two eye swapchains and produces that stereo input is still missing. The Wine XInput IPC, Android Vulkan-to-MediaCodec presentation, AAC audio path, Android/Bionic Wine build, FEX ARM64EC module, Windows-format DXVK/VKD3D components, and runtime dependency closure remain source-only or unvalidated. No build, test, or device validation is claimed.

Start with [runtime/README.md](runtime/README.md), then see [runtime/BUILDING.md](runtime/BUILDING.md), [runtime/architecture.md](runtime/architecture.md), and [runtime/PORTING_STATUS.md](runtime/PORTING_STATUS.md). The prepared [Google Colab build notebook](https://colab.research.google.com/github/spenc302/apcvr/blob/main/colab/APCVR_Colab_Build.ipynb) builds the phone APK, Quest receiver APK, and runtime bundle after implementation is complete.

## Build the Android shell

The Android app has a launcher UI for importing a runtime ZIP and game executable, initializing a Wine prefix, starting a Wine session through WineActivity, and configuring the Quest receiver address. It can send a standalone H.264 test pattern or start a Wine game with the encoder surface attached. The Android Vulkan WSI patch attempts to route Wine Vulkan presentation to the MediaCodec surface through the JNI bridge, but this has not been compiled or device-validated. The Quest receiver can composite decoded video into per-eye OpenXR swapchains; real stereo game output still depends on the missing phone-side Windows OpenXR runtime/provider. Tracking and XInput IPC are source-integrated but unbuilt and unverified. The legacy `win32core` CMake target remains excluded.

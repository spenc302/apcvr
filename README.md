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
- `quest-client/`: Quest OpenXR headset client, controller/tracking endpoint, and H.264 stereo receiver.
- `runtime/openxr_provider/`: Windows ARM64EC OpenXR runtime source, D3D11 swapchains, Quest input/haptics, and side-by-side frame publication.
- `app/src/main/java/com/androidvrhost/windows/QuestStereoFrameRenderer.kt`: EGL consumer that feeds provider frames into the phone's MediaCodec encoder surface.
- `runtime/`: architecture, dependency sources, build requirements, and porting status for Wine/FEX.
- `third_party/dxvk/`: the project's pinned DXVK fork/submodule; the Windows ARM64EC build is intended to use Wine's Android Vulkan user-driver WSI.
- `win32core/`: **legacy prototype only**. Its PE loader, handcrafted Win32/NT stubs, and direct DXVK export resolver are not the selected game runtime and are excluded from the Android app build.

## Important status

The repository now has source for an experimental phone-side Windows OpenXR runtime/provider. It negotiates with the Windows OpenXR loader, exposes a D3D11 stereo swapchain path, supplies Quest headset/controller tracking and haptics, reads released eye images back to a shared side-by-side RGBA frame file, and feeds those frames through an EGL renderer into the phone's MediaCodec encoder. The Quest client splits the encoded SBS stream into separate eye images. This first provider is D3D11-only and uses CPU readback; D3D12/Vulkan bindings, performance optimization, and full game compatibility remain outstanding. The provider, Wine XInput IPC, Android Vulkan-to-MediaCodec presentation, AAC audio path, Android/Bionic Wine build, FEX ARM64EC module, Windows-format DXVK/VKD3D components, and runtime dependency closure remain source-only or unvalidated. No build, test, or device validation is claimed.

Start with [runtime/README.md](runtime/README.md), then see [runtime/BUILDING.md](runtime/BUILDING.md), [runtime/architecture.md](runtime/architecture.md), and [runtime/PORTING_STATUS.md](runtime/PORTING_STATUS.md). The prepared [Google Colab build notebook](https://colab.research.google.com/github/spenc302/apcvr/blob/main/colab/APCVR_Colab_Build.ipynb) builds the phone APK, Quest receiver APK, and runtime bundle after implementation is complete.

## Build the Android shell

The Android app has a launcher UI for importing the runtime bundle and a Windows game executable, initializing a Wine prefix, registering the APCVR OpenXR runtime manifest, and configuring the Quest receiver. Game-to-Quest launch starts the side-by-side MediaCodec encoder input and shared-frame renderer before WineActivity. The provider's D3D11 readback path is source-only, has not been compiled or validated, and may be CPU-bound. D3D12/Vulkan OpenXR graphics bindings and the Android Vulkan WSI route remain incomplete. The legacy `win32core` CMake target remains excluded.

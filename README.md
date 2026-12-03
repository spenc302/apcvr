# AP-CVR

AP-CVR is the repository for the Android/Windows VR runtime and desktop-environment work discussed in the project's design conversation.

This repository captures the proposed integration of a native `win32core` component with the Android application, including the Windows API/runtime boundary, graphics and input/audio integration points, JNI bridge, and build integration.

## Current status

This is the initial project baseline. The repository was empty before this commit, so the design and integration proposal are being established here first. Referenced implementation files from the earlier discussion (for example, syscall, PE-loader, D3D11, Vulkan swapchain, and Android entry-point sources) were not included in the conversation material available for this import. They are therefore documented as required inputs/work, not represented as existing implementation.

## Project documents

- [Architecture proposal](docs/architecture.md)
- [Implementation plan](docs/implementation-plan.md)
- [Integration notes and proposed interfaces](docs/integration-notes.md)

## Important runtime boundary

A PE loader plus a small set of Win32 API stubs is not, by itself, a complete Windows game compatibility environment. The design treats established runtime components such as Wine, Box64, and DXVK as existing runtime layers where applicable, and focuses the custom `win32core` work on the AP-CVR-specific integration and native Android/VR interfaces. It must not duplicate those projects' responsibilities without a demonstrated requirement.

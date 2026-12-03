# Porting status

Last architecture alignment: 2026-12-03.

## Direction selected

- [x] Phone is the runtime host; Quest is the headset/output endpoint.
- [x] Select native ARM64 Wine + FEX ARM64EC/WoW64 as the Windows execution model.
- [x] Retire the custom PE loader/direct-entrypoint path as the primary execution mechanism.
- [x] Stop building the old handcrafted `win32core` target as part of the Android app.
- [ ] Pin a mutually compatible FEX + FEX-Wine-fork commit pair.
- [ ] Build the ARM64EC toolchain and FEX ARM64EC module.
- [ ] Build the FEX AArch64 WoW64 module.
- [ ] Build/install the compatible native ARM64 Wine runtime and wineserver.
- [ ] Build DXVK and VKD3D-Proton Windows-format ARM64EC DLLs.
- [ ] Define and implement the Android/Wine Unix-side host bridge.
- [ ] Implement and validate Vulkan presentation to the MediaCodec encoder path.
- [ ] Package runtime files, Wine prefix template, licenses, and runtime configuration.
- [ ] Add ARM64 Linux CI build and artifact verification.
- [ ] Add game launch lifecycle, logging, controller mapping, and Quest transport integration.

## Explicitly not complete

No FEX binary, ARM64EC Wine binary, Wine prefix, Windows-format DXVK/VKD3D DLL, or complete Android Vulkan/MediaCodec bridge is currently produced by this repository. The old PE loader does not make x86-64 Windows games executable on ARM64 and must not be presented as a fallback.

## Immediate implementation sequence

1. Establish the ARM64 Linux build environment and pin FEX/Wine sources.
2. Build FEX's ARM64EC and AArch64 WoW64 modules with the matching toolchain.
3. Build/install the matching Wine fork and verify Wine can load the FEX modules.
4. Cross-build DXVK/VKD3D for the ARM64EC Windows ABI.
5. Implement Android host integration behind Wine's Unix-side boundary.
6. Package into the Android app and only then begin device testing.

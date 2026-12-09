#!/usr/bin/env python3
"""Verify APCVR runtime bundle, Wine prefix and loader paths agree."""
from pathlib import Path
import sys

if len(sys.argv) != 2:
    raise SystemExit("usage: verify_runtime_layout.py REPOSITORY_ROOT")

root = Path(sys.argv[1])
paths = {
    "bundle": root / "runtime/build_runtime_bundle.sh",
    "prefix_script": root / "runtime/configure_prefix_arm64ec.sh",
    "bridge": root / "app/src/main/cpp/runtime_bridge.cpp",
    "main": root / "app/src/main/java/com/androidvrhost/windows/MainActivity.kt",
    "wine_activity": root / "app/src/main/java/org/winehq/wine/WineActivity.java",
    "wine_build": root / "runtime/build_android_bionic_wine.sh",
    "fex_build": root / "runtime/build_fex_modules.sh",
    "dxvk_build": root / "runtime/build_dxvk_arm64ec.sh",
    "vkd3d_build": root / "runtime/build_vkd3d_arm64ec.sh",
    "fex_loader_patch": root / "runtime/work/android-bionic/wine/android/patches/dlls_ntdll_loader_c.patch",
}
for name, path in paths.items():
    if name == "fex_loader_patch":
        # The source tree is populated by the build; verify the pinned patch
        # shipped with Wine through the ABI verifier, not this optional work path.
        continue
    if not path.is_file():
        raise SystemExit(f"Runtime layout source is missing ({name}): {path}")
src = {name: path.read_text() for name, path in paths.items() if name != "fex_loader_patch"}

required_dlls = (
    "libarm64ecfex.dll", "libwow64fex.dll",
    "dxgi.dll", "d3d8.dll", "d3d9.dll", "d3d10.dll",
    "d3d10core.dll", "d3d11.dll", "d3d12.dll", "d3d12core.dll",
    "openxr_apcvr.dll",
)
for name, content in src.items():
    if name in ("wine_build", "fex_build", "dxvk_build", "vkd3d_build"):
        continue
    missing = [dll for dll in required_dlls if dll not in content]
    if missing:
        raise SystemExit(f"{name} is missing runtime DLL entries: " + ", ".join(missing))

# The runtime archive stores PE DLLs in one importable directory. Prefix
# initialization copies that directory to system32, where Wine's ARM64EC
# loader explicitly requests the FEX BT module.
for label, fragment in (
    ("bundle", ' "$BUNDLE/lib/apcvr-dlls"'),
    ("bundle", 'copy_dll "$FEX/build-arm64ec" libarm64ecfex.dll'),
    ("bundle", 'copy_dll "$FEX/build-wow64" libwow64fex.dll'),
    ("bridge", '/ "lib" / "apcvr-dlls"'),
    ("bridge", '/ "windows" / "system32"'),
    ("bridge", '"HKEY_LOCAL_MACHINE\\\\Software\\\\Microsoft\\\\Wow64\\\\amd64"'),
    ("bridge", '"libarm64ecfex.dll"'),
    ("bridge", '"WINEDLLPATH"'),
    ("main", '"lib/apcvr-dlls/libarm64ecfex.dll"'),
    ("main", '"lib/apcvr-dlls/libwow64fex.dll"'),
    ("main", 'File(prefixSystem32, it).isFile'),
    ("prefix_script", 'SYSTEM32="$PREFIX/drive_c/windows/system32"'),
    ("prefix_script", 'libarm64ecfex.dll'),
    ("prefix_script", 'HKEY_LOCAL_MACHINE\\\\Software\\\\Microsoft\\\\Wow64\\\\amd64'),
    ("wine_activity", 'new File( getFilesDir(), "apcvr-runtime" )'),
    ("wine_activity", 'new File( dlldir, "aarch64-windows" )'),
    ("wine_activity", 'env.put( "WINEDLLPATH"'),
    ("wine_build", 'return "/aarch64-windows";'),
    ("fex_build", 'build-arm64ec/usr/lib/wine/aarch64-windows'),
    ("dxvk_build", '--libdir=lib/wine/aarch64-windows'),
    ("vkd3d_build", '--libdir=lib/wine/aarch64-windows'),
):
    if fragment not in src[label]:
        raise SystemExit(f"Runtime path contract missing in {label}: {fragment}")

print("Runtime bundle, Wine prefix, ARM64EC loader and graphics DLL paths agree.")

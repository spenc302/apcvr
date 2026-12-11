#!/usr/bin/env python3
"""Validate the packaged APCVR Android/ARM64EC runtime contract."""
from pathlib import Path
import json
import re
import subprocess
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: verify_runtime_bundle.py BUNDLE_ROOT LLVM_OBJDUMP")

bundle = Path(sys.argv[1]).resolve()
objdump = sys.argv[2]
manifest_path = bundle / "manifest.json"
if not manifest_path.is_file():
    raise SystemExit("Runtime bundle has no manifest.json")

manifest = json.loads(manifest_path.read_text())
if manifest.get("format") != 2:
    raise SystemExit("Unsupported runtime manifest format; expected 2")
if (manifest.get("architecture"), manifest.get("host_abi"), manifest.get("windows_abi")) != (
    "arm64-v8a", "Android Bionic AArch64", "ARM64EC"
):
    raise SystemExit("Runtime manifest ABI does not describe the APCVR Android ARM64EC target")

required_android_libraries = manifest.get("required_android_native_libraries")
if required_android_libraries != [
    "libapcvr_runtime.so", "libapcvr_gpu_broker.so"
]:
    raise SystemExit("Runtime manifest omits the required APCVR APK native libraries")

layout = manifest.get("runtime_layout", {})
expected_layout = {
    "wine_unix_dlls": "lib/wine/aarch64-unix",
    "wine_windows_dlls": "lib/wine/aarch64-windows",
    "apcvr_pe_modules": "lib/apcvr-dlls",
    "prefix_pe_modules": "drive_c/windows/system32",
    "fex_arm64ec_module": "drive_c/windows/system32/libarm64ecfex.dll",
    "openxr_provider": "drive_c/windows/system32/openxr_apcvr.dll",
}
if layout != expected_layout:
    raise SystemExit("Runtime manifest DLL layout differs from the supported APCVR layout")

required = manifest.get("required_files")
if not isinstance(required, list) or not required:
    raise SystemExit("Runtime manifest required_files list is missing")
missing = [name for name in required if not (bundle / name).is_file()]
if missing:
    raise SystemExit("Runtime bundle is incomplete:\n  " + "\n  ".join(missing))

openxr_manifest = json.loads((bundle / "lib/apcvr-dlls/openxr_apcvr.json").read_text())
if openxr_manifest.get("runtime", {}).get("library_path") != "openxr_apcvr.dll":
    raise SystemExit("OpenXR manifest must resolve its provider DLL relative to the manifest")

def pe_format(path: Path) -> str:
    result = subprocess.run(
        [objdump, "--file-headers", str(path)],
        check=True, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    match = re.search(r"file format\s+([^\s]+)", result.stdout)
    if not match:
        raise SystemExit(f"Could not determine PE machine format: {path}")
    return match.group(1).lower()

pe_root = bundle / "lib/apcvr-dlls"
for name in (
    "libarm64ecfex.dll", "openxr_apcvr.dll",
    "dxgi.dll", "d3d8.dll", "d3d9.dll", "d3d10.dll",
    "d3d10core.dll", "d3d11.dll", "d3d12.dll", "d3d12core.dll",
):
    actual = pe_format(pe_root / name)
    if actual != "coff-arm64ec":
        raise SystemExit(f"{name} must be a Windows ARM64EC PE module, got {actual}")

wow64_format = pe_format(pe_root / "libwow64fex.dll")
if wow64_format != "coff-arm64":
    raise SystemExit(f"Experimental WoW64 module must be AArch64 PE, got {wow64_format}")

for name in ("bin/wine", "bin/wineboot", "bin/wineserver"):
    if not (bundle / name).stat().st_mode & 0o111:
        raise SystemExit(f"Runtime executable is not marked executable: {name}")

print("Packaged runtime contract verified: Android Bionic AArch64 + Wine ARM64EC + FEX ARM64EC.")
print("PE machine types, OpenXR manifest, required files, and canonical layout are consistent.")

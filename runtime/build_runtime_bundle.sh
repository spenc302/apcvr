#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
STAGE="$RUNTIME/stage"
WINE="$STAGE/android-bionic-wine"
FEX="$STAGE/fex-arm64ec"
DXVK="$STAGE/dxvk-arm64ec"
VKD3D="$STAGE/vkd3d-arm64ec"
OPENXR="$STAGE/openxr-apcvr"
BUNDLE="$STAGE/apcvr-runtime"
ARCHIVE="$STAGE/apcvr-runtime.zip"

for path in "$WINE/bin/wine" "$WINE/bin/wineboot" "$WINE/bin/wineserver" \
            "$WINE/lib/wine/aarch64-unix/ntdll.so" \
            "$WINE/lib/wine/aarch64-unix/wineandroid.so" \
            "$WINE/lib/wine/aarch64-windows/wineandroid.drv" \
            "$FEX/build-arm64ec/usr/lib/wine/aarch64-windows/libarm64ecfex.dll" \
            "$FEX/build-wow64/usr/lib/wine/aarch64-windows/libwow64fex.dll" \
            "$OPENXR/lib/apcvr-dlls/openxr_apcvr.dll" \
            "$OPENXR/lib/apcvr-dlls/openxr_apcvr.json"; do
  [[ -e "$path" ]] || { echo "Required runtime build output missing: $path" >&2; exit 2; }
done

for license in "$WINE/licenses/wine-LICENSE" \
               "$FEX/licenses/fex-LICENSE" \
               "$OPENXR/licenses/openxr-sdk-LICENSE" \
               "$OPENXR/licenses/dxvk-LICENSE" \
               "$OPENXR/licenses/vulkan-headers-LICENSE.md" \
               "$STAGE/graphics-licenses/dxvk-LICENSE" \
               "$STAGE/graphics-licenses/vkd3d-proton-LICENSE"; do
  [[ -s "$license" ]] || {
    echo "Required third-party license file missing: $license" >&2
    exit 2
  }
done

python3 "$RUNTIME/patches/verify_runtime_layout.py" "$ROOT"

rm -rf "$BUNDLE" "$ARCHIVE"
mkdir -p "$BUNDLE" "$BUNDLE/lib/apcvr-dlls" "$BUNDLE/licenses"
cp -a "$WINE/bin" "$BUNDLE/"
cp -a "$WINE/lib" "$BUNDLE/"
if [[ -d "$WINE/share" ]]; then cp -a "$WINE/share" "$BUNDLE/"; fi

copy_dll() {
  local source_root="$1" name="$2" found
  found="$(find "$source_root" -type f -iname "$name" -print -quit 2>/dev/null || true)"
  [[ -n "$found" ]] || { echo "Required DLL missing: $name in $source_root" >&2; exit 3; }
  install -m 0644 "$found" "$BUNDLE/lib/apcvr-dlls/$name"
}
copy_dll "$FEX/build-arm64ec" libarm64ecfex.dll
copy_dll "$FEX/build-wow64" libwow64fex.dll
install -m 0644 "$OPENXR/lib/apcvr-dlls/openxr_apcvr.dll" "$BUNDLE/lib/apcvr-dlls/openxr_apcvr.dll"
install -m 0644 "$OPENXR/lib/apcvr-dlls/openxr_apcvr.json" "$BUNDLE/lib/apcvr-dlls/openxr_apcvr.json"
for dll in dxgi.dll d3d8.dll d3d9.dll d3d10.dll d3d10core.dll d3d11.dll; do
  copy_dll "$DXVK" "$dll"
done
for dll in d3d12.dll d3d12core.dll; do
  copy_dll "$VKD3D" "$dll"
done

copy_additional_dlls() {
  local source_root="$1" file name
  while IFS= read -r -d '' file; do
    name="$(basename "$file")"
    [[ -e "$BUNDLE/lib/apcvr-dlls/$name" ]] && continue
    install -m 0644 "$file" "$BUNDLE/lib/apcvr-dlls/$name"
  done < <(find "$source_root" -type f -iname '*.dll' -print0)
}
# Preserve any helper DLLs emitted by the pinned graphics projects, not only
# the public Direct3D entry points. Wine prefix initialization installs them
# beside the game-facing DLLs so PE import resolution remains self-contained.
copy_additional_dlls "$DXVK"
copy_additional_dlls "$VKD3D"

OBJDUMP="${LLVM_MINGW_BIN:-}/llvm-objdump"
if [[ ! -x "$OBJDUMP" ]]; then OBJDUMP="$(command -v llvm-objdump || true)"; fi
[[ -x "$OBJDUMP" ]] || { echo "llvm-objdump is required for PE import-closure validation." >&2; exit 2; }
python3 "$RUNTIME/patches/verify_pe_import_closure.py" \
  "$BUNDLE/lib/wine/aarch64-windows" "$BUNDLE/lib/apcvr-dlls" "$OBJDUMP"

copy_license() {
  local source="$1" name="$2"
  if [[ -f "$source" ]]; then install -m 0644 "$source" "$BUNDLE/licenses/$name"; fi
}
for license in "$WINE/licenses/"* "$FEX/licenses/"* "$OPENXR/licenses/"* "$STAGE/graphics-licenses/"*; do
  [[ -f "$license" ]] || continue
  install -m 0644 "$license" "$BUNDLE/licenses/$(basename "$license")"
done

python3 - "$ROOT" "$BUNDLE/manifest.json" <<'PY'
import json, pathlib, sys
root=pathlib.Path(sys.argv[1])
lock=json.loads((root/"runtime/sources.lock.json").read_text())
manifest={
  "format": 2,
  "architecture": "arm64-v8a",
  "host_abi": "Android Bionic AArch64",
  "windows_abi": "ARM64EC",
  "required_android_native_libraries": [
    "libapcvr_runtime.so",
    "libapcvr_gpu_broker.so"
  ],
  "runtime_layout": {
    "wine_unix_dlls": "lib/wine/aarch64-unix",
    "wine_windows_dlls": "lib/wine/aarch64-windows",
    "apcvr_pe_modules": "lib/apcvr-dlls",
    "prefix_pe_modules": "drive_c/windows/system32",
    "fex_arm64ec_module": "drive_c/windows/system32/libarm64ecfex.dll",
    "openxr_provider": "drive_c/windows/system32/openxr_apcvr.dll"
  },
  "required_files": [
    "bin/wine", "bin/wineboot", "bin/wineserver",
    "lib/wine/aarch64-unix/ntdll.so",
    "lib/wine/aarch64-unix/wineandroid.so",
    "lib/wine/aarch64-windows/wineandroid.drv",
    "lib/apcvr-dlls/libarm64ecfex.dll",
    "lib/apcvr-dlls/libwow64fex.dll",
    "lib/apcvr-dlls/openxr_apcvr.dll",
    "lib/apcvr-dlls/openxr_apcvr.json",
    "lib/apcvr-dlls/dxgi.dll", "lib/apcvr-dlls/d3d8.dll",
    "lib/apcvr-dlls/d3d9.dll", "lib/apcvr-dlls/d3d10.dll",
    "lib/apcvr-dlls/d3d10core.dll", "lib/apcvr-dlls/d3d11.dll",
    "lib/apcvr-dlls/d3d12.dll", "lib/apcvr-dlls/d3d12core.dll"
  ],
  "sources": lock["sources"],
  "openxr_runtime": {
    "dll": "lib/apcvr-dlls/openxr_apcvr.dll",
    "manifest": "lib/apcvr-dlls/openxr_apcvr.json",
    "graphics_binding": ["XR_KHR_D3D11_enable", "XR_KHR_D3D12_enable", "XR_KHR_vulkan_enable2"],
    "frame_transport": "GPU-direct AHardwareBuffer ring with APCX CPU fallback"
  },
  "notes": [
    "This bundle contains build outputs only; it does not certify game compatibility.",
    "The phone-side OpenXR provider supports D3D11 GPU-direct attempts with APCX fallback and a D3D12 queue-fenced APCX readback path.",
    "D3D12 uses CPU readback; Vulkan 2 attempts GPU-direct AHardwareBuffer transfer with staging fallback. All graphics paths require compilation and device validation.",
    "Android Vulkan presentation and Quest transport still require device-side validation."
  ]
}
pathlib.Path(sys.argv[2]).write_text(json.dumps(manifest, indent=2)+"\n")
PY

python3 "$RUNTIME/patches/verify_runtime_bundle.py" "$BUNDLE" "$OBJDUMP"

command -v zip >/dev/null || { echo "Install zip to package the runtime bundle." >&2; exit 2; }
# Replace symlinks with their in-bundle targets so Android's ZIP extractor can
# install the runtime without needing privileged symlink handling.
while IFS= read -r -d '' link; do
  target="$(readlink -f "$link")"
  case "$target" in
    "$BUNDLE"/*) ;;
    *) echo "Runtime symlink points outside bundle: $link -> $target" >&2; exit 4 ;;
  esac
  rm "$link"
  cp -a "$target" "$link"
done < <(find "$BUNDLE" -type l -print0)

(cd "$BUNDLE" && zip -q -0 -r "$ARCHIVE" .)
echo "Runtime bundle created: $ARCHIVE"

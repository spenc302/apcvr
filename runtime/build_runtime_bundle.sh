#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
STAGE="$RUNTIME/stage"
WINE="$STAGE/android-bionic-wine"
FEX="$STAGE/fex-arm64ec"
DXVK="$STAGE/dxvk-arm64ec"
VKD3D="$STAGE/vkd3d-arm64ec"
BUNDLE="$STAGE/apcvr-runtime"
ARCHIVE="$STAGE/apcvr-runtime.zip"

for path in "$WINE/bin/wine" "$WINE/bin/wineboot" "$WINE/bin/wineserver" \
            "$WINE/lib/wine/aarch64-unix" \
            "$FEX/build-arm64ec/usr/lib/wine/aarch64-windows/libarm64ecfex.dll"; do
  [[ -e "$path" ]] || { echo "Required runtime build output missing: $path" >&2; exit 2; }
done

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
for dll in dxgi.dll d3d8.dll d3d9.dll d3d10core.dll d3d11.dll; do
  copy_dll "$DXVK" "$dll"
done
for dll in d3d12.dll d3d12core.dll; do
  copy_dll "$VKD3D" "$dll"
done

copy_license() {
  local source="$1" name="$2"
  if [[ -f "$source" ]]; then install -m 0644 "$source" "$BUNDLE/licenses/$name"; fi
}
copy_license "$RUNTIME/work/android-bionic/wine/COPYING.LIB" "wine-COPYING.LIB"
copy_license "$RUNTIME/work/android-bionic/wine/LICENSE" "wine-LICENSE"
copy_license "$RUNTIME/work/fex-arm64ec/FEX/LICENSE" "fex-LICENSE"
copy_license "$ROOT/third_party/dxvk/LICENSE" "dxvk-LICENSE"
copy_license "$RUNTIME/work/vkd3d-proton/LICENSE" "vkd3d-proton-LICENSE"

python3 - "$ROOT" "$BUNDLE/manifest.json" <<'PY'
import json, pathlib, sys
root=pathlib.Path(sys.argv[1])
lock=json.loads((root/"runtime/sources.lock.json").read_text())
manifest={
  "format": 1,
  "architecture": "arm64-v8a",
  "host_abi": "Android Bionic AArch64",
  "windows_abi": "ARM64EC",
  "sources": lock["sources"],
  "notes": [
    "This bundle contains build outputs only; it does not certify game compatibility.",
    "Android Vulkan presentation and Quest transport still require device-side validation."
  ]
}
pathlib.Path(sys.argv[2]).write_text(json.dumps(manifest, indent=2)+"\n")
PY

command -v zip >/dev/null || { echo "Install zip to package the runtime bundle." >&2; exit 2; }
(cd "$BUNDLE" && zip -q -0 -r "$ARCHIVE" .)
echo "Runtime bundle created: $ARCHIVE"

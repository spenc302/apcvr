#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DXVK="$ROOT/third_party/dxvk"
BUILD="${APCVR_DXVK_BUILD:-$ROOT/runtime/work/dxvk-arm64ec}"
STAGE="${APCVR_DXVK_STAGE:-$ROOT/runtime/stage/dxvk-arm64ec}"
CROSS="$ROOT/runtime/dxvk-arm64ec.ini"
EXPECTED="$(python3 - "$ROOT/runtime/sources.lock.json" <<'PY'
import json,sys
print(json.load(open(sys.argv[1]))["sources"]["dxvk"]["commit"])
PY
)"

for tool in git meson ninja pkg-config; do
  command -v "$tool" >/dev/null || { echo "Missing build tool: $tool" >&2; exit 2; }
done
if [[ -z "${LLVM_MINGW_BIN:-}" ]]; then
  echo "Set LLVM_MINGW_BIN to the ARM64-hosted llvm-mingw bin directory." >&2
  exit 2
fi
export PATH="$LLVM_MINGW_BIN:$PATH"
for tool in arm64ec-w64-mingw32-clang arm64ec-w64-mingw32-clang++ arm64ec-w64-mingw32-ar arm64ec-w64-mingw32-windres llvm-objdump; do
  command -v "$tool" >/dev/null || { echo "Missing ARM64EC tool: $tool" >&2; exit 2; }
done

if [[ ! -f "$DXVK/meson.build" ]]; then
  echo "DXVK submodule is not initialized. Initialize third_party/dxvk first." >&2
  exit 2
fi
ACTUAL="$(git -C "$DXVK" rev-parse HEAD)"
if [[ "$ACTUAL" != "$EXPECTED" ]]; then
  echo "DXVK checkout mismatch: expected $EXPECTED, found $ACTUAL" >&2
  echo "Update runtime/sources.lock.json only after reviewing the intended DXVK fork commit." >&2
  exit 2
fi

rm -rf "$BUILD" "$STAGE"
mkdir -p "$BUILD" "$STAGE"
meson setup "$BUILD" "$DXVK" \
  --cross-file "$CROSS" \
  --prefix=/usr \
  --libdir=lib/wine/aarch64-windows \
  --buildtype=release \
  -Dnative_glfw=disabled \
  -Dnative_sdl2=disabled \
  -Dnative_sdl3=disabled \
  -Dnative_xcb=disabled \
  -Dnative_wayland=disabled \
  -Dnative_android=disabled \
  -Denable_dxgi=true \
  -Denable_d3d8=true \
  -Denable_d3d9=true \
  -Denable_d3d10=true \
  -Denable_d3d11=true

meson compile -C "$BUILD"
DESTDIR="$STAGE" meson install -C "$BUILD"

verify_arm64ec_dll() {
  local name="$1" file format
  file="$(find "$STAGE" -type f -iname "$name" -print -quit)"
  [[ -n "$file" ]] || { echo "DXVK output missing: $name" >&2; exit 1; }
  format="$(llvm-objdump --file-headers "$file" | sed -n 's/.*file format //p' | head -n1)"
  [[ "$format" == "coff-arm64ec" ]] || {
    echo "Wrong DXVK PE machine type for $name: expected coff-arm64ec, got $format" >&2
    exit 1
  }
}
for dll in dxgi.dll d3d8.dll d3d9.dll d3d10.dll d3d10core.dll d3d11.dll; do
  verify_arm64ec_dll "$dll"
done
mkdir -p "$ROOT/runtime/stage/graphics-licenses"
if [[ -f "$DXVK/LICENSE" ]]; then
  install -m 0644 "$DXVK/LICENSE" "$ROOT/runtime/stage/graphics-licenses/dxvk-LICENSE"
fi

echo "DXVK ARM64EC build staged and PE machine types checked at: $STAGE"
echo "Verify the output PE machine/ABI and Wine loading before packaging."

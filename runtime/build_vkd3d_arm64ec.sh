#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${APCVR_RUNTIME_WORK:-$ROOT/runtime/work}"
BUILD="${APCVR_VKD3D_BUILD:-$WORK/vkd3d-arm64ec}"
STAGE="${APCVR_VKD3D_STAGE:-$ROOT/runtime/stage/vkd3d-arm64ec}"
SOURCE="$WORK/vkd3d-proton"
CROSS="$ROOT/runtime/vkd3d-arm64ec.ini"
read -r URL COMMIT < <(python3 - "$ROOT/runtime/sources.lock.json" <<'PY'
import json,sys
d=json.load(open(sys.argv[1]))["sources"]["vkd3d_proton"]
print(d["url"], d["commit"])
PY
)

for tool in git meson ninja python3; do
  command -v "$tool" >/dev/null || { echo "Missing build tool: $tool" >&2; exit 2; }
done
if [[ -z "${LLVM_MINGW_BIN:-}" ]]; then
  echo "Set LLVM_MINGW_BIN to the ARM64-hosted llvm-mingw bin directory." >&2
  exit 2
fi
export PATH="$LLVM_MINGW_BIN:$PATH"
for tool in arm64ec-w64-mingw32-clang arm64ec-w64-mingw32-clang++ arm64ec-w64-mingw32-ar; do
  command -v "$tool" >/dev/null || { echo "Missing ARM64EC tool: $tool" >&2; exit 2; }
done
if ! command -v widl >/dev/null && ! command -v widl-stable >/dev/null && ! command -v arm64ec-w64-mingw32-widl >/dev/null; then
  echo "Missing host WIDL or llvm-mingw ARM64EC WIDL fallback." >&2
  exit 2
fi

mkdir -p "$WORK" "$STAGE"
if [[ ! -d "$SOURCE/.git" ]]; then
  git clone --recurse-submodules "$URL" "$SOURCE"
fi
git -C "$SOURCE" fetch --depth=1 origin "$COMMIT"
git -C "$SOURCE" checkout --detach "$COMMIT"
git -C "$SOURCE" submodule update --init --recursive
ACTUAL="$(git -C "$SOURCE" rev-parse HEAD)"
test "$ACTUAL" = "$COMMIT"

meson setup "$BUILD" "$SOURCE" \
  --cross-file "$CROSS" \
  --buildtype=release \
  --prefix=/usr \
  --libdir=lib/wine/aarch64-windows \
  -Denable_tests=false
meson compile -C "$BUILD"
DESTDIR="$STAGE" meson install -C "$BUILD"

echo "VKD3D-Proton ARM64EC build staged at: $STAGE"
echo "Verify PE architecture, Wine loading, and Vulkan initialization before packaging."

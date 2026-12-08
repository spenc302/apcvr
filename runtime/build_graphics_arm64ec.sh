#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
WORK="${APCVR_GRAPHICS_WORK:-$RUNTIME/work/graphics-arm64ec}"
TOOLCHAIN=""

for tool in git curl tar python3 meson ninja pkg-config; do
  command -v "$tool" >/dev/null || { echo "Missing build tool: $tool" >&2; exit 2; }
done

read_lock_value() {
  python3 - "$RUNTIME/sources.lock.json" "$@" <<'PY'
import json, sys
data=json.load(open(sys.argv[1]))
node=data[sys.argv[2]]
for key in sys.argv[3:]:
    node=node[key]
print(node)
PY
}
HOST_ARCH="$(uname -m)"
case "$HOST_ARCH" in
  x86_64)
    TOOLCHAIN_URL="$(read_lock_value android_bionic_build llvm_mingw url)"
    TOOLCHAIN="$WORK/llvm-mingw-20250920-ucrt-ubuntu-22.04-x86_64"
    ;;
  aarch64|arm64)
    TOOLCHAIN_URL="$(read_lock_value android_bionic_build fex_llvm_mingw url)"
    TOOLCHAIN="$WORK/llvm-mingw-20250920-ucrt-ubuntu-22.04-aarch64"
    ;;
  *)
    echo "Unsupported build host architecture: $HOST_ARCH (use x86_64 or aarch64)." >&2
    exit 2
    ;;
esac

mkdir -p "$WORK"
TOOLCHAIN_ARCHIVE="$WORK/llvm-mingw-$HOST_ARCH.tar.xz"
if [[ ! -s "$TOOLCHAIN_ARCHIVE" ]]; then
  partial="$TOOLCHAIN_ARCHIVE.part"
  rm -f "$partial"
  curl --fail --location --retry 3 "$TOOLCHAIN_URL" --output "$partial"
  mv "$partial" "$TOOLCHAIN_ARCHIVE"
fi
if [[ ! -x "$TOOLCHAIN/bin/arm64ec-w64-mingw32-clang++" ]]; then
  rm -rf "$WORK/llvm-unpack"
  mkdir -p "$WORK/llvm-unpack"
  tar -xJf "$TOOLCHAIN_ARCHIVE" -C "$WORK/llvm-unpack"
  found="$(find "$WORK/llvm-unpack" -mindepth 1 -maxdepth 1 -type d | head -n1)"
  [[ -n "$found" ]] || { echo "Could not locate extracted llvm-mingw directory." >&2; exit 2; }
  rm -rf "$TOOLCHAIN"
  mv "$found" "$TOOLCHAIN"
fi
export LLVM_MINGW_BIN="$TOOLCHAIN/bin"
export PATH="$LLVM_MINGW_BIN:$PATH"

for tool in arm64ec-w64-mingw32-clang arm64ec-w64-mingw32-clang++ \
            arm64ec-w64-mingw32-ar arm64ec-w64-mingw32-windres; do
  command -v "$tool" >/dev/null || { echo "Missing ARM64EC compiler tool: $tool" >&2; exit 2; }
done

git -C "$ROOT" submodule update --init third_party/dxvk
bash "$RUNTIME/build_dxvk_arm64ec.sh"
bash "$RUNTIME/build_vkd3d_arm64ec.sh"

OBJDUMP="$LLVM_MINGW_BIN/llvm-objdump"
for stage in "$RUNTIME/stage/dxvk-arm64ec" "$RUNTIME/stage/vkd3d-arm64ec"; do
  while IFS= read -r -d '' dll; do
    format="$("$OBJDUMP" --file-headers "$dll" | sed -n 's/.*file format //p' | head -n1)"
    [[ "$format" == "coff-arm64ec" ]] || {
      echo "Unexpected PE machine type in $dll: $format" >&2
      exit 1
    }
  done < <(find "$stage" -type f -iname '*.dll' -print0)
done

LICENSES="$RUNTIME/stage/graphics-licenses"
mkdir -p "$LICENSES"
if [[ -f "$ROOT/third_party/dxvk/LICENSE" ]]; then cp -a "$ROOT/third_party/dxvk/LICENSE" "$LICENSES/dxvk-LICENSE"; fi
if [[ -f "$RUNTIME/work/vkd3d-proton/LICENSE" ]]; then cp -a "$RUNTIME/work/vkd3d-proton/LICENSE" "$LICENSES/vkd3d-proton-LICENSE"; fi

echo "ARM64EC DXVK and VKD3D-Proton builds staged."

#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
WORK="${APCVR_FEX_WORK:-$RUNTIME/work/fex-arm64ec}"
STAGE="${APCVR_FEX_STAGE:-$RUNTIME/stage/fex-arm64ec}"
LOCK="$RUNTIME/sources.lock.json"
SOURCE="$WORK/FEX"
TOOLCHAIN=""

for tool in git curl tar cmake ninja python3; do
  command -v "$tool" >/dev/null || { echo "Missing build tool: $tool" >&2; exit 2; }
done
read_lock_value() {
  python3 - "$LOCK" "$@" <<'PY'
import json, sys
data=json.load(open(sys.argv[1]))
node=data[sys.argv[2]]
for key in sys.argv[3:]:
    node=node[key]
print(node)
PY
}
FEX_URL="$(read_lock_value sources fex url)"
FEX_COMMIT="$(read_lock_value sources fex commit)"
WINE_URL="$(read_lock_value sources wine_android_bionic url)"
WINE_COMMIT="$(read_lock_value sources wine_android_bionic commit)"
WINE_WORK="${APCVR_BIONIC_WORK:-$RUNTIME/work/android-bionic}"
WINE_SOURCE="$WINE_WORK/wine"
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
export PATH="$TOOLCHAIN/bin:$PATH"

for tool in arm64ec-w64-mingw32-clang arm64ec-w64-mingw32-clang++ \
            arm64ec-w64-mingw32-ar arm64ec-w64-mingw32-dlltool arm64ec-w64-mingw32-windres \
            aarch64-w64-mingw32-clang aarch64-w64-mingw32-clang++ \
            aarch64-w64-mingw32-ar aarch64-w64-mingw32-dlltool aarch64-w64-mingw32-windres \
            llvm-objdump llvm-readobj; do
  command -v "$tool" >/dev/null || { echo "Missing llvm-mingw tool: $tool" >&2; exit 2; }
done

if [[ ! -d "$SOURCE/.git" ]]; then
  git clone --filter=blob:none "$FEX_URL" "$SOURCE"
fi
git -C "$SOURCE" fetch --depth=1 origin "$FEX_COMMIT"
git -C "$SOURCE" checkout --detach "$FEX_COMMIT"
git -C "$SOURCE" reset --hard "$FEX_COMMIT"
git -C "$SOURCE" clean -fdx
git -C "$SOURCE" submodule update --init --recursive
test "$(git -C "$SOURCE" rev-parse HEAD)" = "$FEX_COMMIT"

mkdir -p "$WINE_WORK"
if [[ ! -d "$WINE_SOURCE/.git" ]]; then
  git clone --filter=blob:none "$WINE_URL" "$WINE_SOURCE"
fi
git -C "$WINE_SOURCE" fetch --depth=1 origin "$WINE_COMMIT"
git -C "$WINE_SOURCE" checkout --detach "$WINE_COMMIT"
git -C "$WINE_SOURCE" reset --hard "$WINE_COMMIT"
git -C "$WINE_SOURCE" clean -fdx
test "$(git -C "$WINE_SOURCE" rev-parse HEAD)" = "$WINE_COMMIT"
python3 "$RUNTIME/patches/patch_wine_android_lifecycle.py" "$WINE_SOURCE"
python3 "$RUNTIME/patches/verify_wine_fex_abi.py" "$WINE_SOURCE" "$SOURCE"

rm -rf "$STAGE"
mkdir -p "$STAGE"
build_module() {
  local build="$1" triple="$2"
  cmake -S "$SOURCE" -B "$WORK/$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$SOURCE/Data/CMake/toolchain_mingw.cmake" \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_INSTALL_LIBDIR=lib/wine/aarch64-windows \
    -DMINGW_TRIPLE="$triple" \
    -DENABLE_LTO=False \
    -DBUILD_TESTING=False \
    -DBUILD_FEXCONFIG=False \
    -DBUILD_FEX_LINUX_TESTS=False \
    -DBUILD_FEX_MINGW_TESTS=False \
    -DENABLE_JEMALLOC_GLIBC_ALLOC=False \
    -DTUNE_CPU=none
  local target="arm64ecfex"
  local dll="libarm64ecfex.dll"
  [[ "$triple" == "aarch64-w64-mingw32" ]] && target="wow64fex" && dll="libwow64fex.dll"
  cmake --build "$WORK/$build" --target "$target" --parallel
  local output="$WORK/$build/Bin/$dll"
  [[ -f "$output" ]] || { echo "Expected FEX module was not produced: $output" >&2; exit 1; }
  local expected_format="coff-arm64ec"
  [[ "$triple" == "aarch64-w64-mingw32" ]] && expected_format="coff-arm64"
  local actual_format
  actual_format="$("$TOOLCHAIN/bin/llvm-objdump" --file-headers "$output" | sed -n 's/.*file format //p' | head -n1)"
  [[ "$actual_format" == "$expected_format" ]] || {
    echo "Wrong FEX PE machine type: expected $expected_format, got $actual_format" >&2
    exit 1
  }
  install -D -m 0644 "$output" "$STAGE/$build/usr/lib/wine/aarch64-windows/$dll"
  if [[ "$triple" == "arm64ec-w64-mingw32" ]]; then
    python3 "$RUNTIME/patches/verify_fex_pe_abi.py" \
      "$SOURCE" "$output" "$TOOLCHAIN/bin/llvm-readobj"
  fi
}
build_module build-arm64ec arm64ec-w64-mingw32
# The AArch64 WoW64 module is retained as an experimental 32-bit path.
build_module build-wow64 aarch64-w64-mingw32
printf '%s\n' "$FEX_COMMIT" > "$STAGE/fex-source-commit.txt"
mkdir -p "$STAGE/licenses"
if [[ -f "$SOURCE/LICENSE" ]]; then cp -a "$SOURCE/LICENSE" "$STAGE/licenses/fex-LICENSE"; fi

cat <<EOF
FEX Windows modules staged at:
  $STAGE/build-arm64ec/usr/lib/wine/aarch64-windows
  $STAGE/build-wow64/usr/lib/wine/aarch64-windows

The ARM64EC module is required for x86-64 Windows applications. The WoW64
module is experimental and does not imply validated 32-bit game support.
EOF

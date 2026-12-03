#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
WORK="${APCVR_RUNTIME_WORK:-$RUNTIME/work}"
STAGE="${APCVR_RUNTIME_STAGE:-$RUNTIME/stage}"
LOCK="$RUNTIME/sources.lock.json"

command -v git >/dev/null
command -v cmake >/dev/null
command -v ninja >/dev/null
command -v make >/dev/null
command -v python3 >/dev/null

if [[ "$(uname -m)" != "aarch64" && "$(uname -m)" != "arm64" ]]; then
  echo "This documented ARM64EC build flow requires an ARM64 Linux build host." >&2
  exit 2
fi
if [[ -z "${LLVM_MINGW_BIN:-}" ]]; then
  echo "Set LLVM_MINGW_BIN to the bin directory of an ARM64-hosted llvm-mingw toolchain." >&2
  exit 2
fi
export PATH="$LLVM_MINGW_BIN:$PATH"
# FEX's pinned CMake toolchain invokes the prefixed Clang drivers and binutils.
# Wine's --with-mingw=clang path also needs the generic llvm-mingw clang driver.
for tool in clang clang++ arm64ec-w64-mingw32-clang arm64ec-w64-mingw32-clang++ \
            arm64ec-w64-mingw32-windres arm64ec-w64-mingw32-dlltool arm64ec-w64-mingw32-ar \
            aarch64-w64-mingw32-clang aarch64-w64-mingw32-clang++ \
            aarch64-w64-mingw32-windres aarch64-w64-mingw32-dlltool aarch64-w64-mingw32-ar; do
  command -v "$tool" >/dev/null || { echo "Missing llvm-mingw tool: $tool" >&2; exit 2; }
done

read_lock() {
  python3 - "$1" "$2" <<'PY'
import json, sys
data=json.load(open(sys.argv[1]))
node=data["sources"][sys.argv[2]]
print(node["url"])
print(node["commit"])
PY
}
checkout_source() {
  local name="$1" url commit dir
  mapfile -t values < <(read_lock "$LOCK" "$name")
  url="${values[0]}"; commit="${values[1]}"; dir="$WORK/$name"
  if [[ ! -d "$dir/.git" ]]; then
    mkdir -p "$WORK"
    git clone --filter=blob:none "$url" "$dir"
  fi
  git -C "$dir" fetch --depth=1 origin "$commit"
  git -C "$dir" checkout --detach "$commit"
  test "$(git -C "$dir" rev-parse HEAD)" = "$commit"
}
checkout_source fex
checkout_source wine
FEX="$WORK/fex"
WINE="$WORK/wine"

mkdir -p "$STAGE"
build_fex_module() {
  local build="$1" triple="$2"
  cmake -S "$FEX" -B "$FEX/$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$FEX/Data/CMake/toolchain_mingw.cmake" \
    -DCMAKE_INSTALL_PREFIX=/usr \
    -DCMAKE_INSTALL_LIBDIR=/usr/lib/wine/aarch64-windows \
    -DMINGW_TRIPLE="$triple" \
    -DENABLE_LTO=False \
    -DBUILD_TESTING=False \
    -DENABLE_JEMALLOC_GLIBC_ALLOC=False \
    -DTUNE_CPU=none
  cmake --build "$FEX/$build" --parallel
  DESTDIR="$STAGE/fex-$build" cmake --install "$FEX/$build"
}
build_fex_module build-arm64ec arm64ec-w64-mingw32
# The WoW64 module is built as a separate artifact, but 32-bit Windows
# execution remains experimental and is not enabled in the initial product.
build_fex_module build-wow64 aarch64-w64-mingw32

mkdir -p "$WORK/wine-build"
cd "$WORK/wine-build"
"$WINE/configure" \
  --enable-archs=arm64ec,aarch64,i386 \
  --prefix=/usr \
  --with-mingw=clang \
  --disable-tests
make -j"$(nproc)"
make DESTDIR="$STAGE/wine" install

cat <<EOF
Build staging completed:
  FEX modules: $STAGE/fex-build-arm64ec and $STAGE/fex-build-wow64
  Wine runtime: $STAGE/wine

This is a build-stage result, not an Android-installable package. Do not copy
these files into the APK until the Android/Wine host bridge, filesystem layout,
and Vulkan/MediaCodec path are implemented and validated.
EOF

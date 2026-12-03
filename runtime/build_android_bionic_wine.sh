#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
WORK="${APCVR_BIONIC_WORK:-$RUNTIME/work/android-bionic}"
STAGE="${APCVR_BIONIC_STAGE:-$RUNTIME/stage/android-bionic-wine}"
LOCK="$RUNTIME/sources.lock.json"
BUILD_HOME="$WORK/home"
SOURCE="$WORK/wine"
NDK="$WORK/android-ndk-r27d"
LLVM="$WORK/llvm-mingw-20250920-ucrt-ubuntu-22.04-x86_64"
TERMUX_ROOT="$WORK/termuxfs-aarch64"

for tool in git curl tar unzip python3 make; do
  command -v "$tool" >/dev/null || { echo "Missing host tool: $tool" >&2; exit 2; }
done

mkdir -p "$WORK" "$BUILD_HOME"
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
WINE_URL="$(read_lock_value sources wine_android_bionic url)"
WINE_COMMIT="$(read_lock_value sources wine_android_bionic commit)"
NDK_URL="$(read_lock_value android_bionic_build ndk url)"
LLVM_URL="$(read_lock_value android_bionic_build llvm_mingw url)"
TERMUX_URL="$(read_lock_value android_bionic_build termux_sysroot url)"

download() {
  local url="$1" output="$2"
  if [[ ! -s "$output" ]]; then
    mkdir -p "$(dirname "$output")"
    local partial="${output}.part"
    rm -f "$partial"
    curl --fail --location --retry 3 --retry-delay 2 "$url" --output "$partial"
    mv "$partial" "$output"
  fi
}
extract_if_missing() {
  local archive="$1" target="$2" kind="$3"
  if [[ ! -f "$target/.apcvr-extracted" ]]; then
    rm -rf "$target"
    mkdir -p "$target"
    case "$kind" in
      zip) unzip -q "$archive" -d "$target" ;;
      xz) tar -xJf "$archive" -C "$target" ;;
      tar) tar -xf "$archive" -C "$target" ;;
      *) echo "Unknown archive kind: $kind" >&2; exit 2 ;;
    esac
    touch "$target/.apcvr-extracted"
  fi
}

download "$NDK_URL" "$WORK/android-ndk-r27d-linux.zip"
extract_if_missing "$WORK/android-ndk-r27d-linux.zip" "$WORK/ndk-unpack" zip
if [[ ! -d "$NDK" ]]; then
  mv "$WORK/ndk-unpack/android-ndk-r27d" "$NDK"
fi

download "$LLVM_URL" "$WORK/llvm-mingw.tar.xz"
extract_if_missing "$WORK/llvm-mingw.tar.xz" "$WORK/llvm-unpack" xz
if [[ ! -d "$LLVM" ]]; then
  found="$(find "$WORK/llvm-unpack" -mindepth 1 -maxdepth 1 -type d | head -n1)"
  [[ -n "$found" ]] || { echo "Could not locate extracted llvm-mingw directory." >&2; exit 2; }
  mv "$found" "$LLVM"
fi

download "$TERMUX_URL" "$WORK/termuxfs-aarch64.tar"
extract_if_missing "$WORK/termuxfs-aarch64.tar" "$TERMUX_ROOT" tar
test -d "$TERMUX_ROOT/data/data/com.termux/files/usr" || {
  echo "Termux sysroot archive has an unexpected directory layout." >&2
  exit 2
}

# The upstream GameNative build scripts expect these paths. Keep them inside
# this isolated build HOME instead of depending on a workstation layout.
mkdir -p "$BUILD_HOME/Android/Sdk/ndk" "$BUILD_HOME/toolchains" "$BUILD_HOME/termuxfs"
ln -sfn "$NDK" "$BUILD_HOME/Android/Sdk/ndk/27.3.13750724"
ln -sfn "$LLVM" "$BUILD_HOME/toolchains/llvm-mingw-20250920-ucrt-ubuntu-22.04-x86_64"
ln -sfn "$TERMUX_ROOT" "$BUILD_HOME/termuxfs/aarch64"

if [[ ! -d "$SOURCE/.git" ]]; then
  git clone --filter=blob:none "$WINE_URL" "$SOURCE"
fi
git -C "$SOURCE" fetch --depth=1 origin "$WINE_COMMIT"
git -C "$SOURCE" checkout --detach "$WINE_COMMIT"
git -C "$SOURCE" reset --hard "$WINE_COMMIT"
git -C "$SOURCE" clean -fdx
test "$(git -C "$SOURCE" rev-parse HEAD)" = "$WINE_COMMIT"

# Remove the Termux-specific absolute RPATH from the upstream helper. APCVR
# will provide its private runtime library path when launching Wine.
python3 - "$SOURCE/build-scripts/build-step-arm64ec.sh" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1])
s=p.read_text()
old='export LDFLAGS="-L$deps/lib -Wl,-rpath=$RUNTIME_PATH/lib"'
new='export LDFLAGS="-L$deps/lib"'
if old not in s:
    raise SystemExit("Expected upstream LDFLAGS line was not found; refusing an unsafe patch.")
p.write_text(s.replace(old,new,1))
PY

export HOME="$BUILD_HOME"

# Build native helper programs before adding cross tools to PATH.
cd "$SOURCE"
bash build-scripts/build-step0.sh

# Build the Android shared-memory helper, configure Bionic Wine with the
# upstream ARM64EC build script, then compile and stage its output.
bash build-scripts/build-step-arm64ec.sh --build-sysvshm
bash build-scripts/build-step-arm64ec.sh --configure
bash build-scripts/build-step-arm64ec.sh --build
bash build-scripts/build-step-arm64ec.sh --install

OUTPUT="$BUILD_HOME/compiled-files-aarch64"
test -d "$OUTPUT/bin" && test -d "$OUTPUT/lib" || {
  echo "Wine build did not produce the expected bin/ and lib/ directories." >&2
  exit 1
}
mkdir -p "$STAGE"
cp -a "$OUTPUT/." "$STAGE/"
SYSVSHM="$TERMUX_ROOT/data/data/com.termux/files/usr/lib/libandroid-sysvshm.so"
if [[ -f "$SYSVSHM" ]]; then
  mkdir -p "$STAGE/lib"
  cp -a "$SYSVSHM" "$STAGE/lib/"
fi
printf '%s\n' "$WINE_COMMIT" > "$STAGE/wine-source-commit.txt"

cat <<EOF
Android/Bionic Wine build staged at:
  $STAGE

This is not yet a complete APCVR runtime. The FEX ARM64EC module, DXVK and
VKD3D-Proton DLLs, Android surface/encoder bridge, and runtime dependency
closure must still be built and validated before game launch can work.
EOF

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

# Enable Wine's Android user driver, Android Vulkan WSI, and APCVR broker client.
python3 "$RUNTIME/patches/patch_wine_android_vulkan.py" "$SOURCE"
python3 "$RUNTIME/patches/patch_wine_gpu_broker.py" "$SOURCE"
python3 "$RUNTIME/patches/patch_wine_gpu_bridge.py" "$SOURCE"
python3 "$RUNTIME/patches/patch_wine_android_xinput.py" "$SOURCE"
python3 "$RUNTIME/patches/patch_wine_android_lifecycle.py" "$SOURCE"
python3 "$RUNTIME/patches/verify_wine_android_wsi.py" "$ROOT" "$SOURCE"

# The native Wine helper-tool build does not need graphics/font stacks.
# Disabling these optional host features avoids requiring a 32-bit GUI toolchain.
python3 - "$SOURCE/build-scripts/build-step0.sh" <<'PY'
from pathlib import Path
import sys
p=Path(sys.argv[1])
s=p.read_text()
old='../configure --without-x --without-gstreamer --without-vulkan --without-wayland'
new=old + ' --without-freetype --without-fontconfig'
if old not in s:
    raise SystemExit("Could not locate native Wine tools configure command.")
p.write_text(s.replace(old,new,1))
PY

# Adapt the upstream helper for a private app runtime and current Wine sources.
# The FEX loader patch is applied directly below; the remaining optional patches
# are applied only when they match this exact pinned source revision.
python3 - "$SOURCE/build-scripts/build-step-arm64ec.sh" "$SOURCE/dlls/ntdll/unix/loader.c" <<'PY'
from pathlib import Path
import sys

build_script = Path(sys.argv[1])
script = build_script.read_text()
script = script.replace('export LDFLAGS="-L$deps/lib -Wl,-rpath=$RUNTIME_PATH/lib"',
                        'export LDFLAGS="-L$deps/lib -Wl,-rpath,\\$ORIGIN -Wl,-rpath,\\$ORIGIN/../lib -Wl,-rpath,\\$ORIGIN/../.."', 1)
if 'export LDFLAGS="-L$deps/lib -Wl,-rpath,\\$ORIGIN' not in script:
    raise SystemExit("Could not replace the upstream absolute Termux RPATH.")
script = script.replace('--with-fontconfig', '--without-fontconfig')
script = script.replace('#!/bin/bash\n', '#!/bin/bash\nset -e\n', 1)
script = script.replace('''    for patch in "${PATCHES[@]}"; do
#      if git apply --check ./android/patches/$patch 2>/dev/null; then
        git apply ./android/patches/$patch
#      fi
    done''', '''    for patch in "${PATCHES[@]}"; do
      patch_file="./android/patches/$patch"
      if git apply --check "$patch_file" 2>/dev/null; then
        git apply "$patch_file"
      elif git apply --reverse --check "$patch_file" 2>/dev/null; then
        echo "Patch already present: $patch"
      elif [[ "$patch" == "dlls_ntdll_unix_loader_c.patch" ]] &&
           grep -A4 'case IMAGE_FILE_MACHINE_AMD64:' dlls/ntdll/unix/loader.c |
             grep -q 'return "/aarch64-windows";'; then
        echo "Equivalent ARM64EC PE search-path fix already installed."
      else
        echo "Required Wine patch does not match this pinned source: $patch" >&2
        exit 1
      fi
    done''')
if 'patch_file="./android/patches/$patch"' not in script:
    raise SystemExit("Could not install strict Wine patch application loop.")
if '#!/bin/bash\nset -e\n' not in script:
    raise SystemExit("Could not enable fail-fast behavior in the Wine build helper.")
build_script.write_text(script)

loader = Path(sys.argv[2])
source = loader.read_text()
old = '    case IMAGE_FILE_MACHINE_AMD64: return "/x86_64-windows";'
new = '''    case IMAGE_FILE_MACHINE_AMD64:
#ifdef __aarch64__
        return "/aarch64-windows";
#else
        return "/x86_64-windows";
#endif'''
if old not in source:
    if 'case IMAGE_FILE_MACHINE_AMD64:\\n#ifdef __aarch64__' not in source:
        raise SystemExit("Could not locate AMD64 PE search path for Android ARM64EC.")
else:
    source = source.replace(old, new, 1)
loader.write_text(source)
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
for required in \
  "$OUTPUT/lib/wine/aarch64-unix/ntdll.so" \
  "$OUTPUT/lib/wine/aarch64-unix/wineandroid.so" \
  "$OUTPUT/lib/wine/aarch64-windows/wineandroid.drv"; do
  [[ -f "$required" ]] || {
    echo "Android Wine runtime component missing: $required" >&2
    exit 1
  }
done
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp -a "$OUTPUT/." "$STAGE/"
mkdir -p "$STAGE/lib"
DEPS_LIB="$TERMUX_ROOT/data/data/com.termux/files/usr/lib"
if [[ -d "$DEPS_LIB" ]]; then
  python3 - "$DEPS_LIB" "$STAGE/lib" <<'PY'
from pathlib import Path
import hashlib
import shutil
import sys

source_root = Path(sys.argv[1])
output_root = Path(sys.argv[2])
android_system = {
    "libandroid.so", "liblog.so", "libvulkan.so", "libEGL.so",
    "libGLESv2.so", "libGLESv3.so"
}
def digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(chunk)
    return value.digest()

for source in sorted(source_root.rglob("*.so*")):
    if not source.is_file() or source.name in android_system:
        continue
    relative = source.relative_to(source_root)
    nested = output_root / relative
    nested.parent.mkdir(parents=True, exist_ok=True)
    if not nested.exists():
        shutil.copy2(source, nested)
    # Wine's patched $ORIGIN/../.. RUNPATH points to runtime/lib. Flatten
    # ELF dependencies there as well, while retaining plugin subdirectories.
    flat = output_root / source.name
    if flat.exists():
        if digest(flat) != digest(source):
            raise SystemExit(
                f"Conflicting Termux shared-library basenames: {flat} and {source}"
            )
    else:
        shutil.copy2(source, flat)
PY
fi
NDK_LIB="$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android"
if [[ -f "$NDK_LIB/libc++_shared.so" ]]; then
  cp -a "$NDK_LIB/libc++_shared.so" "$STAGE/lib/"
fi
mkdir -p "$STAGE/licenses"
for license in LICENSE COPYING.LIB; do
  if [[ -f "$SOURCE/$license" ]]; then cp -a "$SOURCE/$license" "$STAGE/licenses/wine-$license"; fi
done
SYSVSHM="$TERMUX_ROOT/data/data/com.termux/files/usr/lib/libandroid-sysvshm.so"
if [[ -f "$SYSVSHM" ]]; then
  mkdir -p "$STAGE/lib"
  cp -a "$SYSVSHM" "$STAGE/lib/"
fi

python3 "$RUNTIME/patches/verify_android_elf_dependencies.py" \
  "$STAGE" "$NDK_LIB"

printf '%s\n' "$WINE_COMMIT" > "$STAGE/wine-source-commit.txt"

cat <<EOF
Android/Bionic Wine build staged at:
  $STAGE

This is not yet a complete APCVR runtime. The FEX ARM64EC module, DXVK and
VKD3D-Proton DLLs, runtime dependency closure, and the Android Vulkan-to-
MediaCodec surface handoff must still be built and validated before game
launch can work.
EOF

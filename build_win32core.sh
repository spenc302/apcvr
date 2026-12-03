#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")" && pwd)"
NDK_PATH="${ANDROID_NDK_HOME:-$HOME/Android/Sdk/ndk/28.2.13676358}"
API=30
ABI=arm64-v8a
HOST_TAG=linux-x86_64
TOOLCHAIN="$NDK_PATH/toolchains/llvm/prebuilt/$HOST_TAG"
DXVK_SRC="$ROOT_DIR/third_party/dxvk"
DXVK_BUILD="$DXVK_SRC/build_dxvk"
BUILD_DIR="$ROOT_DIR/win32core/build_out"
INSTALL_DIR="$ROOT_DIR/app/src/main/jniLibs/$ABI"
CROSS_FILE="$BUILD_DIR/dxvk_android.cross"

if [[ ! -x "$TOOLCHAIN/bin/aarch64-linux-android${API}-clang" ]]; then
    echo "Android NDK toolchain not found at: $TOOLCHAIN" >&2
    echo "Set ANDROID_NDK_HOME to a valid NDK installation." >&2
    exit 1
fi

export ANDROID_NDK_HOME="$NDK_PATH"
export PATH="$HOME/.local/bin:$TOOLCHAIN/bin:$PATH"

if ! command -v meson >/dev/null 2>&1 || ! command -v ninja >/dev/null 2>&1; then
    python3 -m pip install --user meson ninja
    export PATH="$HOME/.local/bin:$PATH"
fi

mkdir -p "$BUILD_DIR" "$INSTALL_DIR"

cat > "$CROSS_FILE" <<EOF
[binaries]
c = '$TOOLCHAIN/bin/aarch64-linux-android${API}-clang'
cpp = '$TOOLCHAIN/bin/aarch64-linux-android${API}-clang++'
ar = '$TOOLCHAIN/bin/llvm-ar'
strip = '$TOOLCHAIN/bin/llvm-strip'
pkgconfig = 'pkg-config'

[host_machine]
system = 'linux'
cpu_family = 'aarch64'
cpu = 'cortex-a76'
endian = 'little'

[properties]
sys_root = '$TOOLCHAIN/sysroot'
needs_exe_wrapper = true
c_args = ['-DANDROID', '-D__ANDROID_API__=${API}', '-fPIC']
cpp_args = ['-DANDROID', '-D__ANDROID_API__=${API}', '-fPIC', '-std=c++17']
EOF

echo "Configuring DXVK Android WSI for $ABI..."
MESON_ARGS=(
    --cross-file "$CROSS_FILE"
    --buildtype release
    -Dnative_android=enabled
    -Dnative_sdl3=disabled
    -Dnative_sdl2=disabled
    -Dnative_glfw=disabled
    -Dnative_xcb=disabled
    -Dnative_wayland=disabled
    -Denable_dxgi=true
    -Denable_d3d11=true
    -Denable_d3d10=true
    -Denable_d3d9=false
    -Denable_d3d8=false
)

if [[ -f "$DXVK_BUILD/build.ninja" ]]; then
    meson setup --reconfigure "$DXVK_BUILD" "$DXVK_SRC" "${MESON_ARGS[@]}"
else
    meson setup "$DXVK_BUILD" "$DXVK_SRC" "${MESON_ARGS[@]}"
fi

echo "Building DXVK..."
meson compile -C "$DXVK_BUILD"

DXVK_RUNTIME_LIBS=(
    "$DXVK_BUILD/src/dxgi/libdxvk_dxgi.so"
    "$DXVK_BUILD/src/d3d11/libdxvk_d3d11.so"
    "$DXVK_BUILD/src/d3d10/libdxvk_d3d10core.so"
)

for library in "${DXVK_RUNTIME_LIBS[@]}"; do
    if [[ ! -f "$library" ]]; then
        echo "Expected DXVK output is missing: $library" >&2
        exit 1
    fi
    library_name="$(basename "$library")"
    cp -L "$library" "$INSTALL_DIR/$library_name"

    # Meson assigns versioned SONAMEs; Android must also receive the exact
    # versioned filenames referenced by DT_NEEDED, not just the linker symlink.
    for versioned_library in "$(dirname "$library")/$library_name".*; do
        if [[ -f "$versioned_library" ]]; then
            cp -L "$versioned_library" "$INSTALL_DIR/$(basename "$versioned_library")"
        fi
    done
done

echo "Building Android Win32 core..."
cmake -B "$BUILD_DIR/win32core" -S "$ROOT_DIR/win32core/build" \
    -DCMAKE_TOOLCHAIN_FILE="$NDK_PATH/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$ABI" \
    -DANDROID_PLATFORM="android-$API" \
    -DCMAKE_BUILD_TYPE=Release

cmake --build "$BUILD_DIR/win32core" -j"$(nproc)" --target win32core

cp "$BUILD_DIR/win32core/libwin32core.so" "$INSTALL_DIR/"

echo "Android native libraries are ready:"
ls -lh "$INSTALL_DIR"/libwin32core.so "$INSTALL_DIR"/libdxvk_*.so

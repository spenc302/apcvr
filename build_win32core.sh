#!/bin/bash
set -euo pipefail

NDK_PATH="${ANDROID_NDK_HOME:-$HOME/Android/Sdk/ndk/28.2.13676358}"
API=30
ABI=arm64-v8a
BUILD_DIR="win32core/build_out"
INSTALL_DIR="app/src/main/jniLibs/$ABI"

echo "Building win32core for $ABI (API $API)..."
cmake -B "$BUILD_DIR" -S win32core/build \
    -DCMAKE_TOOLCHAIN_FILE="$NDK_PATH/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$ABI" \
    -DANDROID_PLATFORM="android-$API" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="../$INSTALL_DIR"

cmake --build "$BUILD_DIR" -j$(nproc) --target install

echo "✅ Done. Library at:"
ls -lh "$INSTALL_DIR/libwin32core.so"
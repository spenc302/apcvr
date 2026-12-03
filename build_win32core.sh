#!/usr/bin/env bash
set -euo pipefail
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-}}"
NDK_VERSION="${ANDROID_NDK_VERSION:-28.2.13676358}"
ANDROID_API="${ANDROID_API_LEVEL:-30}"
ANDROID_ABI="${ANDROID_ABI:-arm64-v8a}"
if [[ -z "$ANDROID_SDK_ROOT" ]]; then
  echo "Set ANDROID_SDK_ROOT or ANDROID_HOME." >&2
  exit 1
fi
NDK_DIR="${ANDROID_NDK_HOME:-$ANDROID_SDK_ROOT/ndk/$NDK_VERSION}"
if [[ ! -d "$NDK_DIR" ]]; then
  echo "Android NDK not found: $NDK_DIR" >&2
  exit 1
fi
BUILD_DIR="$ROOT_DIR/win32core/build/out/$ANDROID_ABI"
cmake -S "$ROOT_DIR/win32core/build" -B "$BUILD_DIR" \
  -DCMAKE_TOOLCHAIN_FILE="$NDK_DIR/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI="$ANDROID_ABI" -DANDROID_PLATFORM="android-$ANDROID_API" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR" --config Release --parallel
DEST="$ROOT_DIR/app/src/main/jniLibs/$ANDROID_ABI"
mkdir -p "$DEST"
cp "$BUILD_DIR/libwin32core.so" "$DEST/libwin32core.so"
echo "Built: $DEST/libwin32core.so"

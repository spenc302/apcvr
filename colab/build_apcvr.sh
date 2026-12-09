#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${APCVR_OUTPUT:-$ROOT/colab-output}"
ANDROID_HOME="${ANDROID_HOME:-/content/android-sdk}"
GRADLE_VERSION="8.9"

export ANDROID_HOME
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export PATH="$ANDROID_HOME/platform-tools:$ANDROID_HOME/cmdline-tools/latest/bin:$PATH"

echo "AP-CVR Colab build host: $(uname -m)"
if [[ "$(uname -m)" != "x86_64" ]]; then
  echo "This Colab workflow currently expects an x86_64 Linux runtime." >&2
  exit 2
fi

sudo dpkg --add-architecture i386
sudo apt-get update -qq
sudo apt-get install -y --no-install-recommends \
  openjdk-17-jdk git curl wget unzip zip xz-utils tar \
  build-essential cmake ninja-build make python3 pkg-config \
  flex bison gettext autoconf automake libtool mingw-w64 \
  gcc-multilib g++-multilib libfreetype6-dev libpng-dev zlib1g-dev \
  meson glslang-tools spirv-tools libvulkan-dev wine64-tools llvm

if [[ ! -x "$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager" ]]; then
  mkdir -p "$ANDROID_HOME/cmdline-tools"
  wget -q https://dl.google.com/android/repository/commandlinetools-linux-11076708_latest.zip \
    -O /content/android-commandline-tools.zip
  rm -rf "$ANDROID_HOME/cmdline-tools/unpack"
  mkdir -p "$ANDROID_HOME/cmdline-tools/unpack"
  unzip -q /content/android-commandline-tools.zip -d "$ANDROID_HOME/cmdline-tools/unpack"
  mv "$ANDROID_HOME/cmdline-tools/unpack/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
  rmdir "$ANDROID_HOME/cmdline-tools/unpack"
fi

SDKMANAGER="$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager"
set +o pipefail
yes | "$SDKMANAGER" --sdk_root="$ANDROID_HOME" --licenses >/dev/null
set -o pipefail
"$SDKMANAGER" --sdk_root="$ANDROID_HOME" \
  "platform-tools" "platforms;android-35" "build-tools;35.0.0" \
  "ndk;27.0.12077973" "cmake;3.22.1"

if ! command -v gradle >/dev/null || [[ "$(gradle --version | sed -n 's/^Gradle \([0-9.]*\)$/\1/p' | head -n1)" != "$GRADLE_VERSION" ]]; then
  wget -q "https://services.gradle.org/distributions/gradle-$GRADLE_VERSION-bin.zip" \
    -O "/content/gradle-$GRADLE_VERSION-bin.zip"
  unzip -q -o "/content/gradle-$GRADLE_VERSION-bin.zip" -d /content
  export PATH="/content/gradle-$GRADLE_VERSION/bin:$PATH"
fi

mkdir -p "$OUT"

echo "Building Android phone and Quest APKs..."
gradle --no-daemon :app:assembleDebug :quest-client:assembleDebug

echo "Building Android/Bionic Wine..."
bash "$ROOT/runtime/build_android_bionic_wine.sh"

echo "Building FEX ARM64EC/WoW64 modules..."
bash "$ROOT/runtime/build_fex_modules.sh"

echo "Building APCVR Windows OpenXR ARM64EC provider..."
LLVM_MINGW_BIN="$ROOT/runtime/work/fex-arm64ec/llvm-mingw-20250920-ucrt-ubuntu-22.04-x86_64/bin" \
  bash "$ROOT/runtime/build_openxr_provider.sh"

echo "Building DXVK and VKD3D-Proton ARM64EC DLLs..."
git -C "$ROOT" submodule update --init third_party/dxvk
bash "$ROOT/runtime/build_graphics_arm64ec.sh"
export LLVM_MINGW_BIN="$ROOT/runtime/work/graphics-arm64ec/llvm-mingw-20250920-ucrt-ubuntu-22.04-x86_64/bin"

echo "Assembling the runtime bundle..."
bash "$ROOT/runtime/build_runtime_bundle.sh"

cp "$ROOT/app/build/outputs/apk/debug/app-debug.apk" "$OUT/apcvr-phone-debug.apk"
cp "$ROOT/quest-client/build/outputs/apk/debug/quest-client-debug.apk" "$OUT/apcvr-quest-receiver-debug.apk"
cp "$ROOT/runtime/stage/apcvr-runtime.zip" "$OUT/apcvr-runtime.zip"
(
  cd "$OUT"
  sha256sum apcvr-phone-debug.apk apcvr-quest-receiver-debug.apk apcvr-runtime.zip > SHA256SUMS.txt
)

echo
echo "Build artifacts:"
ls -lh "$OUT"
echo
echo "Builds completed. This script does not run device tests or claim runtime compatibility."

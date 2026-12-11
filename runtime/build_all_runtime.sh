#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
BIONIC_WORK="${APCVR_BIONIC_WORK:-$RUNTIME/work/android-bionic}"
DEFAULT_LLVM_BIN="$BIONIC_WORK/llvm-mingw-20250920-ucrt-ubuntu-22.04-x86_64/bin"

run_step() {
  local label="$1" script="$2"
  printf '\n===== %s =====\n' "$label"
  bash "$RUNTIME/$script"
}

# Build the Android/Bionic Wine host first. It provisions the ARM64EC
# llvm-mingw toolchain used by DXVK, VKD3D-Proton, and the OpenXR provider.
run_step "Wine Android/Bionic host" "build_android_bionic_wine.sh"

if [[ -z "${LLVM_MINGW_BIN:-}" ]]; then
  export LLVM_MINGW_BIN="$DEFAULT_LLVM_BIN"
fi
if [[ ! -x "$LLVM_MINGW_BIN/arm64ec-w64-mingw32-clang++" ]]; then
  echo "ARM64EC compiler not found under LLVM_MINGW_BIN=$LLVM_MINGW_BIN" >&2
  echo "Set LLVM_MINGW_BIN to the ARM64EC llvm-mingw bin directory." >&2
  exit 2
fi

run_step "FEX ARM64EC/WOW64 modules" "build_fex_modules.sh"
run_step "DXVK ARM64EC graphics DLLs" "build_dxvk_arm64ec.sh"
run_step "VKD3D-Proton ARM64EC graphics DLLs" "build_vkd3d_arm64ec.sh"
run_step "APCVR OpenXR provider" "build_openxr_provider.sh"
run_step "Runtime bundle and ABI verification" "build_runtime_bundle.sh"

printf '\nAll source build stages completed and the runtime bundle was packaged.\n'
printf 'This does not replace Quest/phone device validation or prove game compatibility.\n'

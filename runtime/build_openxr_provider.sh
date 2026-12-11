#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
RUNTIME="$ROOT/runtime"
WORK="${APCVR_OPENXR_WORK:-$RUNTIME/work/openxr-provider}"
STAGE="${APCVR_OPENXR_STAGE:-$RUNTIME/stage/openxr-apcvr}"
SOURCE="$WORK/OpenXR-SDK"
VULKAN_HEADERS="$WORK/Vulkan-Headers"
BUILD="$WORK/build"
LOCK="$RUNTIME/sources.lock.json"

for tool in git cmake ninja python3; do
  command -v "$tool" >/dev/null || { echo "Missing build tool: $tool" >&2; exit 2; }
done
if [[ -z "${LLVM_MINGW_BIN:-}" ]]; then
  echo "Set LLVM_MINGW_BIN to the ARM64-hosted llvm-mingw bin directory." >&2
  exit 2
fi
export PATH="$LLVM_MINGW_BIN:$PATH"
for tool in arm64ec-w64-mingw32-clang++ llvm-objdump; do
  command -v "$tool" >/dev/null || { echo "Missing ARM64EC tool: $tool" >&2; exit 2; }
done

read_lock_value() {
  python3 - "$LOCK" "$@" <<'PY'
import json,sys
node=json.load(open(sys.argv[1]))
for key in sys.argv[2:]:
    node=node[key]
print(node)
PY
}
OPENXR_URL="$(read_lock_value sources openxr_sdk url)"
OPENXR_COMMIT="$(read_lock_value sources openxr_sdk commit)"
VULKAN_HEADERS_URL="$(read_lock_value sources vulkan_headers url)"
VULKAN_HEADERS_COMMIT="$(read_lock_value sources vulkan_headers commit)"
DXVK_COMMIT="$(read_lock_value sources dxvk commit)"

mkdir -p "$WORK"
rm -rf "$STAGE"
mkdir -p "$STAGE"
if [[ ! -d "$SOURCE/.git" ]]; then
  git clone --filter=blob:none "$OPENXR_URL" "$SOURCE"
fi
git -C "$SOURCE" fetch --depth=1 origin "$OPENXR_COMMIT"
git -C "$SOURCE" checkout --detach "$OPENXR_COMMIT"
git -C "$SOURCE" reset --hard "$OPENXR_COMMIT"
git -C "$SOURCE" clean -fdx
test "$(git -C "$SOURCE" rev-parse HEAD)" = "$OPENXR_COMMIT"
test -f "$SOURCE/include/openxr/openxr.h"
test -f "$SOURCE/include/openxr/openxr_platform.h"
test -f "$SOURCE/include/openxr/openxr_loader_negotiation.h"
python3 "$RUNTIME/patches/verify_openxr_presentation_contract.py" "$ROOT"

if [[ ! -d "$VULKAN_HEADERS/.git" ]]; then
  git clone --filter=blob:none "$VULKAN_HEADERS_URL" "$VULKAN_HEADERS"
fi
git -C "$VULKAN_HEADERS" fetch --depth=1 origin "$VULKAN_HEADERS_COMMIT"
git -C "$VULKAN_HEADERS" checkout --detach "$VULKAN_HEADERS_COMMIT"
git -C "$VULKAN_HEADERS" reset --hard "$VULKAN_HEADERS_COMMIT"
git -C "$VULKAN_HEADERS" clean -fdx
test "$(git -C "$VULKAN_HEADERS" rev-parse HEAD)" = "$VULKAN_HEADERS_COMMIT"
test -f "$VULKAN_HEADERS/include/vulkan/vulkan.h"
grep -F "$DXVK_COMMIT" "$RUNTIME/openxr_provider/dxvk_vulkan_interop.h" >/dev/null

rm -rf "$BUILD"
cmake -S "$RUNTIME/openxr_provider" -B "$BUILD" -G Ninja \
  -DCMAKE_SYSTEM_NAME=Windows \
  -DCMAKE_SYSTEM_PROCESSOR=ARM64EC \
  -DCMAKE_CXX_COMPILER=arm64ec-w64-mingw32-clang++ \
  -DCMAKE_CXX_COMPILER_TARGET=arm64ec-w64-mingw32 \
  -DOPENXR_SDK_ROOT="$SOURCE" \
  -DVULKAN_HEADERS_ROOT="$VULKAN_HEADERS/include"

cmake --build "$BUILD" --parallel
DLL="$BUILD/openxr_apcvr.dll"
[[ -f "$DLL" ]] || { echo "OpenXR provider DLL was not produced: $DLL" >&2; exit 1; }
FORMAT="$(llvm-objdump --file-headers "$DLL" | sed -n 's/.*file format //p' | head -n1)"
[[ "$FORMAT" == "coff-arm64ec" ]] || {
  echo "OpenXR provider has wrong PE machine type: expected coff-arm64ec, got $FORMAT" >&2
  exit 1
}

mkdir -p "$STAGE/lib/apcvr-dlls" "$STAGE/licenses"
install -m 0644 "$DLL" "$STAGE/lib/apcvr-dlls/openxr_apcvr.dll"
install -m 0644 "$RUNTIME/openxr_provider/runtime.json" \
  "$STAGE/lib/apcvr-dlls/openxr_apcvr.json"
if [[ -f "$SOURCE/LICENSE" ]]; then
  install -m 0644 "$SOURCE/LICENSE" "$STAGE/licenses/openxr-sdk-LICENSE"
fi
install -m 0644 "$RUNTIME/openxr_provider/licenses/dxvk-LICENSE" \
  "$STAGE/licenses/dxvk-LICENSE"
install -m 0644 "$RUNTIME/openxr_provider/licenses/vulkan-headers-LICENSE.md" \
  "$STAGE/licenses/vulkan-headers-LICENSE.md"
printf '%s\n' "$OPENXR_COMMIT" > "$STAGE/openxr-sdk-commit.txt"
printf '%s\n' "$VULKAN_HEADERS_COMMIT" > "$STAGE/vulkan-headers-commit.txt"
printf '%s\n' "$DXVK_COMMIT" > "$STAGE/dxvk-interop-commit.txt"

cat <<EOF
APCVR Windows OpenXR provider staged at:
  $STAGE/lib/apcvr-dlls/openxr_apcvr.dll
  $STAGE/lib/apcvr-dlls/openxr_apcvr.json

This is a source implementation for the D3D11 OpenXR path. It attempts a
DXVK interop GPU copy into broker-owned AHardwareBuffers and sync-file
publication, with the APCX CPU readback/shared-file path as fallback.
Compilation, loader discovery, game compatibility, and device behavior remain
unverified. D3D12 and Vulkan OpenXR graphics bindings are not implemented.
EOF

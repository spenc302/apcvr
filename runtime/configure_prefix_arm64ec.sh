#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
STAGE="${APCVR_RUNTIME_STAGE:-$ROOT/runtime/stage}"
PREFIX="${WINEPREFIX:-}"
WINE_BIN="${WINE:-wine}"
WINEBOOT_BIN="${WINEBOOT:-wineboot}"

if [[ -z "$PREFIX" ]]; then
  echo "Set WINEPREFIX to the target 64-bit ARM64EC Wine prefix." >&2
  exit 2
fi
command -v "$WINE_BIN" >/dev/null || { echo "Wine command not found: $WINE_BIN" >&2; exit 2; }
command -v "$WINEBOOT_BIN" >/dev/null || { echo "wineboot command not found: $WINEBOOT_BIN" >&2; exit 2; }

SYSTEM32="$PREFIX/drive_c/windows/system32"
mkdir -p "$SYSTEM32"
"$WINEBOOT_BIN" -u

find_dll() {
  local root="$1" name="$2" found
  found="$(find "$root" -type f -iname "$name" -print -quit 2>/dev/null || true)"
  if [[ -z "$found" ]]; then
    echo "Required staged DLL not found: $name under $root" >&2
    exit 3
  fi
  printf '%s\n' "$found"
}

FEX_ROOT="$STAGE/fex-arm64ec/build-arm64ec"
FEX_WOW64_ROOT="$STAGE/fex-arm64ec/build-wow64"
DXVK_ROOT="$STAGE/dxvk-arm64ec"
VKD3D_ROOT="$STAGE/vkd3d-arm64ec"
OPENXR_ROOT="$STAGE/openxr-apcvr/lib/apcvr-dlls"

install_dll() {
  local root="$1" name="$2"
  install -m 0644 "$(find_dll "$root" "$name")" "$SYSTEM32/$name"
}

install_dll "$FEX_ROOT" "libarm64ecfex.dll"
install_dll "$FEX_WOW64_ROOT" "libwow64fex.dll"
install -m 0644 "$OPENXR_ROOT/openxr_apcvr.dll" "$SYSTEM32/openxr_apcvr.dll"
install -m 0644 "$OPENXR_ROOT/openxr_apcvr.json" "$SYSTEM32/openxr_apcvr.json"

install_all_dlls() {
  local root="$1" file
  while IFS= read -r -d '' file; do
    install -m 0644 "$file" "$SYSTEM32/$(basename "$file")"
  done < <(find "$root" -type f -iname '*.dll' -print0)
}
install_all_dlls "$DXVK_ROOT"
install_all_dlls "$VKD3D_ROOT"

for dll in dxgi.dll d3d8.dll d3d9.dll d3d10.dll d3d10core.dll d3d11.dll; do
  install_dll "$DXVK_ROOT" "$dll"
done
for dll in d3d12.dll d3d12core.dll; do
  install_dll "$VKD3D_ROOT" "$dll"
done

# FEX's ARM64EC module is selected by Wine's amd64 emulator registry value.
"$WINE_BIN" reg add 'HKEY_LOCAL_MACHINE\Software\Microsoft\Wow64\amd64' \
  /ve /d 'libarm64ecfex.dll' /f

# Register the APCVR Windows OpenXR runtime with the Windows OpenXR loader.
"$WINE_BIN" reg add 'HKEY_LOCAL_MACHINE\Software\Khronos\OpenXR\1\ActiveRuntime' \
  /ve /d 'C:\windows\system32\openxr_apcvr.json' /f

# Direct3D native overrides for the staged Windows-format ARM64EC DLLs.
for dll in dxgi d3d8 d3d9 d3d10 d3d10core d3d11 d3d12 d3d12core; do
  "$WINE_BIN" reg add 'HKEY_CURRENT_USER\Software\Wine\DllOverrides' \
    /v "$dll" /d native /f
done

echo "ARM64EC FEX, DXVK, and VKD3D-Proton DLLs installed in: $SYSTEM32"
echo "This configures a prefix only; it does not validate DLL loading or rendering."

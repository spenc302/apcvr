#!/usr/bin/env python3
"""Verify the pinned Wine ARM64EC BT ABI against the pinned FEX module exports."""
from pathlib import Path
import re
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: verify_wine_fex_abi.py WINE_SOURCE FEX_SOURCE")

wine = Path(sys.argv[1])
fex = Path(sys.argv[2])
signal = wine / "dlls/ntdll/signal_arm64ec.c"
spec = wine / "dlls/ntdll/ntdll.spec"
loader = wine / "dlls/ntdll/unix/loader.c"
wine_loader = wine / "dlls/ntdll/loader.c"
wine_build = wine / "build-scripts/build-step-arm64ec.sh"
arm64ec_loader_patch = wine / "android/patches/dlls_ntdll_loader_c.patch"
wow64_loader_patch = wine / "android/patches/dlls_wow64_syscall_c.patch"
fex_def = fex / "Source/Windows/ARM64EC/libarm64ecfex.def"
fex_module = fex / "Source/Windows/ARM64EC/Module.cpp"
fex_interface = fex / "Source/Windows/ARM64EC/BTInterface.h"
fex_cmake = fex / "Source/Windows/ARM64EC/CMakeLists.txt"
wow64_def = fex / "Source/Windows/WOW64/libwow64fex.def"
wow64_cmake = fex / "Source/Windows/WOW64/CMakeLists.txt"

for path in (signal, spec, loader, wine_loader, wine_build, arm64ec_loader_patch,
              wow64_loader_patch, fex_def, fex_module, fex_interface, fex_cmake, wow64_def, wow64_cmake):
    if not path.is_file():
        raise SystemExit(f"Required Wine/FEX ABI source is missing: {path}")

signal_text = signal.read_text()
def_text = fex_def.read_text()
spec_text = spec.read_text()
loader_text = loader.read_text()
wine_loader_text = wine_loader.read_text()
wine_build_text = wine_build.read_text()
arm64ec_patch_text = arm64ec_loader_patch.read_text()
wow64_patch_text = wow64_loader_patch.read_text()
module_text = fex_module.read_text()
interface_text = fex_interface.read_text()
cmake_text = fex_cmake.read_text()
wow64_def_text = wow64_def.read_text()
wow64_cmake_text = wow64_cmake.read_text()

wine_callbacks = set(re.findall(r"GET_PTR\(\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)", signal_text))
fex_exports = set()
inside_exports = False
for line in def_text.splitlines():
    stripped = line.strip()
    if stripped == "EXPORTS":
        inside_exports = True
        continue
    if inside_exports and stripped and not stripped.startswith(";"):
        fex_exports.add(stripped.split()[0])

dispatch_exports = {"ExitToX64", "DispatchJump", "RetToEntryThunk"}
missing = sorted((wine_callbacks | dispatch_exports) - fex_exports)
if missing:
    raise SystemExit("FEX ARM64EC DLL is missing Wine-required exports: " + ", ".join(missing))

for required in ("ProcessInit", "ProcessTerm", "ThreadInit", "ThreadTerm",
                 "ResetToConsistentState", "UpdateProcessorInformation"):
    if required not in wine_callbacks or required not in fex_exports:
        raise SystemExit(f"Wine/FEX ARM64EC lifecycle callback mismatch: {required}")

callback_returns = {
    "BTCpu64FlushInstructionCache": "void",
    "BTCpu64IsProcessorFeaturePresent": "BOOLEAN",
    "BTCpu64NotifyMemoryDirty": "void",
    "BTCpu64NotifyReadFile": "void",
    "FlushInstructionCacheHeavy": "void",
    "NotifyMapViewOfSection": "NTSTATUS",
    "NotifyMemoryAlloc": "void",
    "NotifyMemoryFree": "void",
    "NotifyMemoryProtect": "void",
    "NotifyUnmapViewOfSection": "void",
    "ProcessInit": "NTSTATUS",
    "ProcessTerm": "void",
    "ResetToConsistentState": "NTSTATUS",
    "ThreadInit": "NTSTATUS",
    "ThreadTerm": "NTSTATUS",
    "UpdateProcessorInformation": "void",
}
for name, return_type in callback_returns.items():
    wine_decl = rf"static\s+{return_type}\s+\(WINAPI\s+\*p{name}\)"
    fex_decl = rf"\b{return_type}\s+STDMETHODCALLTYPE\s+{name}\s*\("
    if not re.search(wine_decl, signal_text):
        raise SystemExit(f"Wine ARM64EC callback return type mismatch: {name}")
    if not re.search(fex_decl, interface_text):
        raise SystemExit(f"FEX BT interface declaration mismatch: {name}")

callback_arity = {
    "BTCpu64FlushInstructionCache": 2,
    "BTCpu64IsProcessorFeaturePresent": 1,
    "BTCpu64NotifyMemoryDirty": 2,
    "BTCpu64NotifyReadFile": 5,
    "FlushInstructionCacheHeavy": 2,
    "NotifyMapViewOfSection": 6,
    "NotifyMemoryAlloc": 6,
    "NotifyMemoryFree": 5,
    "NotifyMemoryProtect": 5,
    "NotifyUnmapViewOfSection": 3,
    "ProcessInit": 0,
    "ProcessTerm": 3,
    "ResetToConsistentState": 3,
    "ThreadInit": 0,
    "ThreadTerm": 2,
    "UpdateProcessorInformation": 1,
}
def parameter_count(value):
    value = value.strip()
    return 0 if not value else len(value.split(","))

for name, expected_count in callback_arity.items():
    wine_match = re.search(rf"\(WINAPI\s+\*p{name}\)\s*\(([^)]*)\)", signal_text)
    fex_match = re.search(rf"\b{name}\s*\(([^)]*)\)\s*;", interface_text)
    if not wine_match or not fex_match:
        raise SystemExit(f"Wine/FEX ARM64EC callback declaration missing: {name}")
    wine_count = parameter_count(wine_match.group(1))
    fex_count = parameter_count(fex_match.group(1))
    if wine_count != expected_count or fex_count != expected_count:
        raise SystemExit(
            f"Wine/FEX ARM64EC callback parameter-count mismatch: {name} "
            f"(Wine={wine_count}, FEX={fex_count}, expected={expected_count})"
        )

if "__wine_syscall_dispatcher" not in spec_text:
    raise SystemExit("Pinned Wine ntdll.spec does not export __wine_syscall_dispatcher.")
if 'GetProcAddress(NtDll, "__wine_syscall_dispatcher")' not in module_text:
    raise SystemExit("Pinned FEX module no longer detects Wine's syscall dispatcher.")
if "ParseWineSyscallNumbers(NtDll)" not in module_text:
    raise SystemExit("Pinned FEX module lacks Wine syscall-number discovery.")
if "GetNTSyscallNo(NtDll" not in module_text:
    raise SystemExit("Pinned FEX module lacks the non-Wine syscall fallback.")

if 'export WIN_ARCH="arm64ec,aarch64,i386"' not in wine_build_text or "--enable-archs=$WIN_ARCH" not in wine_build_text:
    raise SystemExit("Pinned Wine build helper does not configure ARM64EC.")
if "add_library(arm64ecfex SHARED" not in cmake_text:
    raise SystemExit("Pinned FEX source does not build the ARM64EC BT module.")
if "libarm64ecfex.def" not in cmake_text:
    raise SystemExit("Pinned FEX ARM64EC target is not using the verified export definition.")
if "LIBRARY libarm64ecfex.dll" not in def_text:
    raise SystemExit("FEX ARM64EC export definition has an unexpected module name.")
if "libarm64ecfex.dll" not in arm64ec_patch_text or "load_arm64ec_module" not in wine_loader_text:
    raise SystemExit("Wine's ARM64EC loader patch does not select the built FEX module.")
if r'C:\\windows\\system32\\libarm64ecfex.dll' not in arm64ec_patch_text:
    raise SystemExit("Wine's ARM64EC loader does not resolve FEX from the prefix system32 path.")
if "dlls_ntdll_loader_c.patch" not in wine_build_text:
    raise SystemExit("Wine build helper does not apply the ARM64EC FEX loader patch.")
if "libwow64fex.dll" not in wow64_patch_text or "dlls_wow64_syscall_c.patch" not in wine_build_text:
    raise SystemExit("Wine's optional WoW64 loader patch is missing from the pinned build.")
if "LIBRARY libwow64fex.dll" not in wow64_def_text or "add_library(wow64fex SHARED" not in wow64_cmake_text:
    raise SystemExit("Pinned FEX WoW64 module does not match Wine's expected DLL name.")

machine_path = re.search(
    r"case IMAGE_FILE_MACHINE_AMD64:\s*#ifdef __aarch64__\s*return \"/aarch64-windows\";\s*#else\s*return \"/x86_64-windows\";\s*#endif",
    loader_text,
)
if not machine_path:
    build_script = Path(__file__).resolve().parent.parent / "build_android_bionic_wine.sh"
    build_text = build_script.read_text()
    original_path_present = 'case IMAGE_FILE_MACHINE_AMD64: return "/x86_64-windows";' in loader_text
    patch_present = ('#ifdef __aarch64__' in build_text and
                     'return "/aarch64-windows";' in build_text)
    if not original_path_present or not patch_present:
        raise SystemExit("Wine AMD64 PE lookup is not redirected to aarch64-windows on ARM64.")

print("Wine/FEX ARM64EC source ABI contract is internally consistent.")
print("Verified Wine callbacks: " + ", ".join(sorted(wine_callbacks)))

#!/usr/bin/env python3
"""Verify that bundled PE DLL imports resolve from the APCVR bundle or Wine builtins."""
from pathlib import Path
import re
import subprocess
import sys

if len(sys.argv) != 4:
    raise SystemExit("usage: verify_pe_import_closure.py WINE_AARCH64_WINDOWS_DIR APCVR_DLL_DIR LLVM_OBJDUMP")

wine_dir = Path(sys.argv[1])
bundle_dir = Path(sys.argv[2])
objdump = sys.argv[3]
if not wine_dir.is_dir() or not bundle_dir.is_dir():
    raise SystemExit("Wine ARM64 Windows DLL directory or APCVR DLL directory is missing.")

def dll_names(directory):
    return {
        path.name.casefold()
        for path in directory.iterdir()
        if path.is_file() and path.suffix.casefold() == ".dll"
    }

available = dll_names(wine_dir) | dll_names(bundle_dir)
required_wine = {"ntdll.dll", "kernel32.dll", "kernelbase.dll"}
missing_wine = sorted(required_wine - dll_names(wine_dir))
if missing_wine:
    raise SystemExit("Wine ARM64 Windows builtin set is incomplete: " + ", ".join(missing_wine))

missing = []
consumers = sorted(
    path for path in bundle_dir.iterdir()
    if path.is_file() and path.suffix.casefold() == ".dll"
)
for consumer in consumers:
    result = subprocess.run(
        [objdump, "-p", str(consumer)],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    if result.returncode:
        raise SystemExit(f"llvm-objdump failed for {consumer.name}: {result.stderr.strip()}")
    imports = {
        name.strip().casefold()
        for name in re.findall(r"DLL Name:\\s*([^\\r\\n]+)", result.stdout)
    }
    for imported in imports:
        if imported in available:
            continue
        if imported.startswith(("api-ms-win-", "ext-ms-win-")):
            continue
        missing.append((consumer.name, imported))

if missing:
    details = "\\n".join(f"  {consumer} -> {dependency}" for consumer, dependency in missing)
    raise SystemExit("Unresolved PE imports in APCVR runtime bundle:\\n" + details)

print(f"PE import closure is present for {len(consumers)} bundled DLLs.")

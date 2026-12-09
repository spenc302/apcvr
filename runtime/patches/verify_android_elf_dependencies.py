#!/usr/bin/env python3
"""Check that every staged Android ELF DT_NEEDED dependency is packaged or NDK-public."""
from pathlib import Path
import re
import shutil
import subprocess
import sys

if len(sys.argv) != 3:
    raise SystemExit("usage: verify_android_elf_dependencies.py RUNTIME_STAGE NDK_ANDROID_SYSTEM_LIB_DIR")

stage = Path(sys.argv[1]).resolve()
system_lib_dir = Path(sys.argv[2]).resolve()
readelf = shutil.which("llvm-readelf") or shutil.which("readelf")
if not stage.is_dir() or not system_lib_dir.is_dir():
    raise SystemExit("Runtime stage or NDK Android system-library directory is missing.")
if not readelf:
    raise SystemExit("Neither llvm-readelf nor readelf is available on the build host.")

packaged = {p.name for p in stage.rglob("*") if p.is_file() or p.is_symlink()}
system = {p.name for p in system_lib_dir.rglob("*.so*") if p.is_file() or p.is_symlink()}
elf_files = []
for path in stage.rglob("*"):
    if not path.is_file():
        continue
    try:
        with path.open("rb") as stream:
            if stream.read(4) == b"\x7fELF":
                elf_files.append(path)
    except OSError as error:
        raise SystemExit(f"Could not inspect staged runtime file {path}: {error}")

missing = []
for elf in elf_files:
    result = subprocess.run(
        [readelf, "-d", str(elf)],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    if result.returncode:
        raise SystemExit(f"readelf failed for {elf}: {result.stderr.strip()}")
    needed = re.findall(r"Shared library: \[([^]]+)\]", result.stdout)
    for library in needed:
        if library not in packaged and library not in system:
            missing.append((elf.relative_to(stage).as_posix(), library))

if missing:
    details = "\n".join(f"  {file}: {library}" for file, library in missing)
    raise SystemExit("Unresolved Android ELF dependencies in Wine runtime:\n" + details)

for relative in (
    "bin/wine",
    "bin/wineserver",
    "lib/wine/aarch64-unix/ntdll.so",
    "lib/wine/aarch64-unix/wineandroid.so",
):
    target = stage / relative
    if not target.is_file():
        continue
    with target.open("rb") as stream:
        if stream.read(4) != b"\\x7fELF":
            continue  # bin/wine may be a shell wrapper rather than an ELF.
    result = subprocess.run(
        [readelf, "-d", str(target)],
        text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE
    )
    if result.returncode or "$ORIGIN" not in result.stdout:
        raise SystemExit(f"Wine ELF is missing the app-relative RUNPATH: {relative}")

print(f"Android ELF dependency closure and app-relative RUNPATH are present for {len(elf_files)} staged ELF files.")

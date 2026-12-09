#!/usr/bin/env python3
"""Check the built ARM64EC FEX module's PE machine and exported BT ABI."""
from pathlib import Path
import re
import subprocess
import sys

if len(sys.argv) != 4:
    raise SystemExit("usage: verify_fex_pe_abi.py FEX_SOURCE ARM64EC_DLL LLVM_READOBJ")

source = Path(sys.argv[1])
dll = Path(sys.argv[2])
readobj = sys.argv[3]
definition = source / "Source/Windows/ARM64EC/libarm64ecfex.def"
wine_signal = None

if not dll.is_file() or not definition.is_file():
    raise SystemExit("Built FEX DLL or pinned export definition is missing.")

expected = set()
inside = False
for line in definition.read_text().splitlines():
    item = line.strip()
    if item == "EXPORTS":
        inside = True
    elif inside and item and not item.startswith(";"):
        expected.add(item.split()[0])

if not expected:
    raise SystemExit("No exports found in the pinned FEX ARM64EC definition.")

result = subprocess.run(
    [readobj, "--file-headers", "--coff-exports", str(dll)],
    text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE
)
if result.returncode:
    raise SystemExit("llvm-readobj failed for FEX ARM64EC DLL: " + result.stderr.strip())

output = result.stdout
if not re.search(r"Format:\s*COFF-ARM64EC", output, re.IGNORECASE):
    raise SystemExit("FEX ARM64EC DLL is not a COFF-ARM64EC PE image.")

actual = set(re.findall(r"^\\s*Name:\\s*([^\\r\\n]+)", output, re.MULTILINE))
missing = sorted(expected - actual)
if missing:
    raise SystemExit("Built FEX DLL is missing required ARM64EC exports: " + ", ".join(missing))

print("Built FEX ARM64EC PE machine type and export ABI match the pinned .def file.")
print("Verified exports: " + ", ".join(sorted(expected)))

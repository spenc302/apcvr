#!/usr/bin/env bash
set -euo pipefail

cat >&2 <<'EOF'
The former win32core build path is retired.

AP-CVR no longer executes Windows PE files through its custom in-process loader
or links Android DXVK ELF libraries directly into that loader. The selected
runtime is native ARM64 Wine with FEX ARM64EC/WoW64 modules.

See:
  runtime/README.md
  runtime/architecture.md
  runtime/PORTING_STATUS.md

This script is retained only to make old build instructions fail clearly.
EOF
exit 2

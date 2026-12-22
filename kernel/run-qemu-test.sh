#!/usr/bin/env bash
# Build the kernel, check its ELF layout, then run every QEMU scenario.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
for tool in clang ld.lld make python3 qemu-system-aarch64; do
  command -v "$tool" >/dev/null || { echo "Missing tool: $tool. See kernel/install-qemu-deps-ubuntu.sh" >&2; exit 2; }
done
make -C "$ROOT/kernel" clean all
python3 "$ROOT/kernel/verify_elf.py" "$ROOT/kernel/kernel.elf"
python3 "$ROOT/tests/run_kernel_qemu.py"
echo "This is not an iPhone SE 2/A13 hardware test."

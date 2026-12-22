#!/usr/bin/env bash
set -euo pipefail

if [[ "${EUID}" -eq 0 ]]; then
  echo "Run as a regular user; this script uses sudo only for apt install." >&2
  exit 2
fi

sudo apt-get update
sudo apt-get install -y clang lld llvm make binutils qemu-system-arm coreutils

for tool in clang ld.lld llvm-objdump make readelf qemu-system-aarch64 timeout; do
  command -v "$tool" >/dev/null || { echo "Missing after installation: $tool" >&2; exit 3; }
done
printf '\nInstalled tools:\n'
clang --version | head -n 1
qemu-system-aarch64 --version | head -n 1
llvm-objdump --version | head -n 1

# Alpha 1.0 — Boot Validation Plan

## Gate A — Reproducible generic ARM64 boot (QEMU `virt`)

1. Use a clean Ubuntu/WSL environment or Ubuntu CI runner.
2. Install `clang`, `lld`, `make`, `binutils`, `llvm`, `qemu-system-arm`, and `python3`.
3. Run `make clean all` in `kernel/`.
4. Run `python3 verify_elf.py kernel.elf`.
5. Run `bash run-qemu-test.sh`.
6. Preserve `TEST-RESULTS/ALPHA-1.0/kernel-qemu.log` and command output.
7. Require every UART marker checked by the runner; a timeout without all markers is a failure.

This gate tests only the generic QEMU `virt` target.

## Gate B — Native iOS companion build

Run the existing macOS GitHub Actions workflow on a private repository. Record the actual Xcode build and Simulator XCTest results. Swift syntax parsing alone is not a native build.

## Gate C — iPhone platform feasibility

Before any device installer exists, document and independently verify:
- Apple secure boot chain and boot-ROM trust requirements.
- A13/T8030 platform initialization and memory map.
- Device tree / boot argument requirements.
- Interrupt controller, timer, UART/debug, storage, display, touch, USB, power, and recovery support.
- A lawful, reproducible boot path that does not rely on an unsupported assumption.

## Explicit no-go conditions

- Do not use the generic QEMU ELF as iPhone firmware.
- Do not erase, restore, repartition, flash, or attempt bootloader changes on the user's iPhone.
- Do not build a destructive installer until a bootable device-specific image and independently tested recovery method exist.
- Do not require or create a personal-data backup; the project remains blocked if a proposed route requires one.

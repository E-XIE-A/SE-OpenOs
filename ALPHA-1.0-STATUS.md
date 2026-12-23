# SE OpenOS Alpha 1.0 — Verified Boot Engineering

**Target research profile:** iPhone SE (2nd generation, 2020), `iPhone12,8`, A13 Bionic, ARM64/arm64e, user-reported iOS 16.5.

## Scope

Alpha 1.0 is the first verified-boot engineering milestone. It validates the existing freestanding AArch64 kernel build and defines a reproducible QEMU runtime gate. The current kernel still targets the generic QEMU `virt` machine and PL011 UART; it is not an Apple A13 kernel, iPhone boot image, or installable firmware.

## Work completed in this Alpha 1.0 session

- Opened the supplied Alpha 0.10 archive and verified ZIP CRC integrity (462 members; no corrupt member reported).
- Re-ran the Python regression suite: **101 passed, 69 parameterized subtests passed**.
- Rebuilt the freestanding AArch64 kernel from clean objects using Clang and LLD with warnings treated as errors.
- Re-ran the ELF structural verifier: **passed** (ELF64 little-endian, executable AArch64, three loadable segments, no W+X segment, entry point `0x40080000`, writable zero-fill/BSS, generic QEMU RAM-window checks).
- Updated the kernel's diagnostic build label and version marker to Alpha 1.0.
- Updated the QEMU runner to store evidence under `TEST-RESULTS/ALPHA-1.0/`.

## Runtime gate — BLOCKED / NOT RUN

`qemu-system-aarch64` is not installed in the current workspace. Therefore no QEMU runtime boot is claimed. Run `kernel/run-qemu-test.sh` on Ubuntu/WSL or the configured Ubuntu CI runner after installing QEMU. A passing result must include the UART markers specified by that script.

## Remaining platform gates

- Generic QEMU `virt` runtime boot: **NOT RUN — QEMU unavailable here**.
- Native iOS SDK type-check, Xcode build, iOS Simulator XCTest: **NOT RUN — requires macOS and Xcode**.
- Apple A13 boot-chain and board-support research: **OPEN**.
- Physical iPhone SE 2 boot/install: **NOT ATTEMPTED**.
- PC installer capable of replacing iOS: **NOT IMPLEMENTED**.

## Safety boundary

No physical iPhone was connected or modified. No phone data was read, backed up, exported, erased, restored, repartitioned, jailbroken, or flashed. The generic QEMU kernel must never be sent to an iPhone. No destructive installer operation is enabled.

Passing software tests and generic QEMU boot would not establish compatibility with Apple's secure boot chain or iPhone hardware.

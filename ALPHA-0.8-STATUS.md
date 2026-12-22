# SE OpenOS Alpha 0.8 — Phase report

## Goal
Advance from the UI prototype toward more testable AArch64 and native iOS components while respecting the no-backup/no-personal-data requirement.

## Completed
- Hardened generic AArch64/QEMU-virt entry code: secondary CPUs park, asynchronous exceptions remain masked, the primary boot stack is set, `.bss` is cleared, and barriers precede `kernel_main`.
- Configured the QEMU PL011 UART explicitly and added boot diagnostics and a BSS-zero probe.
- Added a dependency-free ELF64/AArch64 structural verifier and disassembly output.
- Extracted calculator logic into a Foundation-only Swift model; added integer formatting, decimal, sign, arithmetic, chaining, clear, and divide-by-zero behavior.
- Added native iOS UI tests for core navigation, hardware-profile disclosure, notes volatility, calculator, Control Center, notifications, and demo-only phone/camera behavior.
- Added Ubuntu and macOS GitHub Actions workflows for regression/QEMU checks and Xcode build/UI tests.
- Updated install guidance and kept the iOS PWA as the only currently usable install route.

## Actual local validation
- Python suite: 5 consecutive runs, each **98 passed + 69 parameterized subtests passed**.
- Chromium PWA suite: **250/250 checks across 5 runs**, including responsive layouts, all 16 demo apps, volatile notes, virtual files, no external requests, and zero runtime errors.
- Synthetic fault campaigns: **500,000 main-model cases + 50,000 Orchard-model cases**, zero modeled invariant violations. Orchard model counters remained zero for physical writes, personal-data reads, and backups.
- AArch64 ELF: Clang/LLD rebuild passed; structural ELF verification passed; disassembly generated.
- Pure Swift calculator: **10 named scenarios + 2,000 deterministic arithmetic cases passed**.
- Swift frontend syntax parse, JavaScript syntax, shell syntax, and workflow YAML parsing passed.

See `TEST-RESULTS/ALPHA-0.8/FINAL-VALIDATION-REPORT.md` for exact scope and logs.

## Pending / not run
- QEMU runtime boot: not run because `qemu-system-aarch64` is unavailable in this workspace. Script exited 2 before QEMU launch. Needs Ubuntu runner or local WSL Ubuntu with QEMU installed.
- Native SwiftUI build and simulator UI tests: not run because Xcode/iOS Simulator are unavailable on this Linux host. The macOS workflow is prepared but not executed remotely.
- Service-worker offline reopen test: browser administrator policy blocked a separate end-to-end run; Safari-on-device verification remains pending.
- Physical iPhone test: not performed. No USB writes, backups, personal-data reads, erase, restore, partition, jailbreak, or firmware action occurred.

## Device boundary
`kernel/kernel.elf` is a generic QEMU `virt` AArch64 executable, not an iPhone A13 image. Never flash it. Orchard's specific iPhone SE 2 page still calls the device untested and requires a backup; that route remains blocked. The PWA can be installed as a Home Screen app but does not replace iOS.

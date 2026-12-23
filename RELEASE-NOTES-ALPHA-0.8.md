# SE OpenOS Alpha 0.8 release notes

## Main improvements
- Safer generic AArch64/QEMU `virt` startup path and explicit PL011 initialization.
- ELF structural verifier and QEMU boot runner with required UART success markers.
- Pure Swift calculator model with repeatable host-side smoke tests.
- Additional native iOS UI tests and macOS build workflow.
- Repeated offline and browser regression evidence.
- Corrected Windows/macOS/Linux setup and install instructions.

## What is usable now
The `install-site/` directory is a Progressive Web App that can be hosted over HTTPS and added to the iPhone Home Screen. It runs inside iOS and is not a replacement operating system.

## Release validation
See `TEST-RESULTS/ALPHA-0.8/FINAL-VALIDATION-REPORT.md` for exact evidence, logs, limitations, and tests not run.

## Do not flash the kernel
`kernel/kernel.elf` is a generic QEMU `virt` AArch64 ELF. It is not an Apple A13 image, not an iPhone device tree, and not a flashable firmware. Do not send it to an iPhone.

## No-backup / no-personal-data behavior
No backup, personal-data export, erase, restore, partition, physical USB write, or firmware flash feature is included. Simulated file and notes data are in-memory only. Orchard's SE2 route remains blocked because its device-specific support is untested and its recipe requires a backup.

# SE OpenOS Alpha 0.10 — Status

**Target profile:** iPhone SE (2nd generation, 2020), `iPhone12,8`, A13 Bionic, ARM64/arm64e, iOS 16.5.

## What is usable now

- The `install-site/` directory is a tested static PWA. It can be hosted over HTTPS and added to the iPhone Home Screen. It runs inside the user's existing iOS installation.
- The app has 16 demonstration apps, app search, a lock screen, home screen, dock, demo Control Center and notifications, Notes, Files, Calculator, Calendar, Clock, settings, and sample phone/media apps.
- User-entered notes, virtual files, settings, and app content are memory-only and disappear on reload/close. The service worker caches only an allowlist of static same-origin app assets.
- Phone, messaging, camera, gallery, contacts, weather, and radio controls are demo-only. They do not access or control the corresponding iPhone hardware or data.

## Fresh validation recorded in Alpha 0.10

- Python: **101 passed, 69 parameterized subtests passed**, repeated five consecutive times.
- Chromium interaction suite: **50/50 passed** in each of three separate runs (150/150 total); no runtime errors or external requests.
- Pure Swift calculator smoke: **10 named scenarios + 2,000 deterministic arithmetic cases passed**.
- AArch64 kernel: clean Clang/LLD rebuild and ELF structural verification passed (AArch64 ELF64, executable entry point, three loadable segments, no W+X segment, BSS zero-fill, generic QEMU RAM bounds).
- Main installation safety model: 10,000 synthetic cases; zero modeled invariant violations.
- Orchard readiness/fault model: 5,000 synthetic cases; zero modeled invariant violations, device writes, personal-data reads, or backups.
- JavaScript syntax, PWA manifest, deployment/source parity, and both GitHub workflow YAML files passed static checks.

## Tests still pending

- QEMU runtime boot: **not run**. `qemu-system-aarch64` is absent in this workspace. Package installation was unavailable because network/package access timed out.
- Xcode build and iOS Simulator UI tests: **not run**. This workspace is Linux and has no `xcodebuild`, iOS SDK, or simulator runtime. The macOS GitHub Actions workflow is configured but has not been executed remotely.
- Service-worker localhost/offline integration: **not run successfully here**. Chromium navigation to `127.0.0.1` is blocked by the host environment with `ERR_BLOCKED_BY_ADMINISTRATOR`; this integration test is wired into the Ubuntu GitHub Actions workflow.
- Physical iPhone SE 2 test: **not performed**.

## Hard boundary

Alpha 0.10 is a PWA and development source package, not a replacement operating system or flashable iPhone firmware. The generic AArch64 `kernel/kernel.elf` targets QEMU `virt`, not Apple's A13 board, memory map, boot chain, or device tree. Never flash it to the phone.

Orchard's exact iPhone SE 2020 page still labels the device untested and explicitly requires a backup before repartitioning. The user's no-backup instruction therefore blocks that installation path. No phone backup, personal-data read, erase, restore, jailbreak, USB write, partition change, or firmware flash has been performed by this project.

# SE OpenOS Engineering Lab — Alpha 0.4 final validation

**Date:** 2026-12-20  
**Target profile:** iPhone SE (2nd generation), product `iPhone12,8`, A13 T8030, arm64e, iOS 16.5.

## Completed in this workspace

### Python regression suite

- 84 tests and 69 parameterized subtests passed in each of five consecutive final runs.
- Final logs: `TEST-RESULTS/FINAL-VALIDATION/pytest-alpha04-final-1.txt` through `pytest-alpha04-final-5.txt`.

### Synthetic fault injection

- Main installer state machine: five fresh 100,000-case campaigns, 500,000 cases total; zero modeled invariant violations.
- Orchard D79 state machine: five fresh 10,000-case campaigns, 50,000 cases total; zero modeled invariant violations, zero modeled real-device writes, zero personal-data reads, and zero backup creations.
- Each campaign uses a recorded deterministic seed. JSON reports are in `TEST-RESULTS/FINAL-VALIDATION/`.

### Generic AArch64 kernel

- A clean Clang/LLD freestanding build succeeded.
- `file` and `readelf` identify a statically linked ELF64 little-endian AArch64 executable, `ET_EXEC`, `EM_AARCH64`, entry address `0x40080000`.
- Program-header inspection confirms executable entry lies in a loadable executable segment and that a separate zero-fill/BSS region is represented.
- The kernel source is for QEMU's generic `virt` board and PL011 UART. It is not an A13/iPhone boot image.

### Source and configuration checks

- Swift app and XCTest sources pass Swift frontend syntax parsing; this is not a SwiftUI framework type-check or an Xcode build.
- JavaScript syntax checks pass for the PWA app, service worker, safety dashboard, and device readiness dashboard.
- PWA manifest parses as JSON; required static assets exist.
- Both GitHub Actions workflow files and the XcodeGen project spec parse as YAML.
- Release-artifact tests inspect the real kernel ELF, required UI test identifiers, and CI simulator proxy configuration.

## Configured but not executed here

Two CI workflows were added:

1. `.github/workflows/offline-validation.yml` runs the five-repeat Python suite, 500,000 main fault cases, 50,000 Orchard fault cases, JavaScript/PWA checks, and attempts a real QEMU boot of the generic AArch64 kernel on an Ubuntu GitHub runner.
2. `.github/workflows/build-ios-app.yml` selects Xcode 26.3 on a macOS runner, runs native XCTest UI tests on an iPhone SE (3rd generation) simulator with the same 4.7-inch display geometry, and builds an unsigned IPA for inspection.

These workflows have not been executed from this workspace. The CI SE 3 simulator is only a display-layout proxy; it does not simulate an SE 2, A13 hardware, iOS 16.5, or jailbreak conditions.

## Not completed because the tools are unavailable here

- QEMU boot: `qemu-system-aarch64` is not installed in this Linux workspace. An attempt to provision system packages could not complete because network access was unavailable. The new Ubuntu CI workflow is configured to try the QEMU boot test, but that result is pending an actual CI run.
- Native iOS type-check, Xcode build, XCTest run, simulator launch, and IPA artifact generation: `xcodebuild`, Xcode, and the iOS SDK are not installed in this Linux environment. Swift syntax parsing is the only local Swift check completed.
- Interactive browser navigation: Chromium was present but did not render a page in this restricted container; no interactive PWA UI pass is claimed. Inline HTML/JS syntax checks did pass.
- Windows Plug-and-Play diagnostic: PowerShell is unavailable here, and no physical Windows host/USB query was run.
- Physical jailbreak, TrollStore install, USB transport, Orchard boot, partitioning, recovery, firmware restore/flash, and real-device app installation: not run.

## Current device decision: NO-GO for physical OS installation

The Orchard per-device page for D79 / `iPhone12,8` says “should work, untested,” says nobody has tried the model, asks the user to back up, and describes installing Linux alongside iOS by shrinking iOS storage. It lists major missing or uncertain daily-phone functions. The user explicitly does not want a backup, so the documented Orchard route conflicts with the user's requirement and remains blocked.

The Dopamine/TrollStore route is a published jailbreak compatibility route for the reported iOS 16.5/A13 combination, not a replacement boot OS. A conventional native iOS app is also not a system launcher or kernel replacement.

Passing automated models does not establish a no-brick guarantee. No physical installation is authorized or implemented in this repository. The project remains a sandboxed native-app/PWA prototype plus a generic AArch64 kernel experiment, not an installable replacement OS.

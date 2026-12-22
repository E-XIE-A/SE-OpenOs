# SE OpenOS Alpha 0.10 — Final validation report

Date: 2026-12-21 (UTC workspace date)
Target profile: iPhone SE (2nd generation / iPhone12,8 / A13 / iOS 16.5)

## Passed on this Linux workspace

| Check | Result | Evidence |
|---|---:|---|
| Python regression suite | 101 tests + 69 parameterized subtests, passed 5/5 runs | `pytest-1.txt` … `pytest-5.txt` |
| Chromium PWA interaction | 50/50 in each of 3 independent runs (150/150 total) | `pwa-browser-1.json` … `pwa-browser-3.json` |
| Swift calculator smoke | 10 named scenarios + 2,000 deterministic arithmetic cases | `swift-calculator-smoke.txt` |
| Swift source syntax parse | Passed | `swift-parse.txt` |
| AArch64 cross-build | Clean Clang/LLD build passed | `kernel-build.txt` |
| Kernel ELF static validation | Passed: ELF64 little-endian, AArch64, executable entry, three PT_LOAD segments, no W+X segment, BSS zero-fill, generic QEMU RAM window | `kernel-elf-check.txt` |
| Main synthetic fault model | 10,000 cases, zero invariant violations | `main-fault-campaign-10000.json` |
| Orchard synthetic fault model | 5,000 cases, zero invariant violations; zero simulated writes, personal-data reads, or backups | `orchard-fault-campaign-5000.json` |
| JavaScript / manifest / deploy parity | Passed | release test suite and `tests/test_release_artifacts.py` |
| GitHub workflow YAML syntax | Both workflows parse | tested during release validation |
| Visual snapshots | Home and Settings screenshots captured in Chromium at 390 × 844 | `home-screen.png`, `settings-screen.png` |

## Not run / blocked by this workspace

- **QEMU runtime boot:** not run because `qemu-system-aarch64` is not installed. `apt-get update` timed out and external package DNS was unavailable. The kernel has only been compiled and structurally validated here.
- **Xcode/iOS Simulator build:** not run because this is a Linux host with no `xcodebuild`, iOS SDK, or Apple simulator runtime. Swift syntax parsing does not replace an Xcode build.
- **Service-worker localhost/offline integration:** attempted, but Chromium navigation to the local test server returned `net::ERR_BLOCKED_BY_ADMINISTRATOR`. The test remains wired into the Ubuntu CI workflow and is not counted as passed.
- **Physical iPhone test:** not performed.

## Interpretation and safety boundary

The PWA is usable as a Home Screen web app inside the existing iOS installation. It is not an independent OS, native SpringBoard replacement, iOS kernel, or bootable iPhone firmware.

The compiled kernel targets QEMU's generic `virt` machine and PL011 UART. QEMU `virt` is not an A13/iPhone board model. Never flash `kernel/kernel.elf` to the phone.

The Orchard SE 2020 device page says the exact device is untested and directs users to back up before installation. The Orchard compatibility matrix lists a build/install recipe, but that does not supersede the device page's explicit untested warning. Under the user's no-backup requirement, no Orchard partition/installation operation is authorized.

No phone backup, personal-data read, erase, restore, jailbreak, physical USB write, partition change, or firmware flash was performed. All simulations are synthetic software models and are not a physical-device safety guarantee.

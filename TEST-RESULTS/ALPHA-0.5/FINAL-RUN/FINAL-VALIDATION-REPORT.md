# SE OpenOS Engineering Lab 0.5 — Final local validation report

**Test date:** 2026-12-20  
**Target profile:** iPhone SE (2nd generation, 2020), `iPhone12,8`, A13 Bionic, iOS 16.5  
**Actual-device access:** none. No phone was connected, read, backed up, erased, restored, flashed, or modified.

## Results

| Test layer | Result | Notes |
|---|---:|---|
| Python regression suite | **86 passed + 69 parameterized subtests** in each of 5 consecutive runs | 5 clean runs; see `pytest-final-1.txt` through `pytest-final-5.txt`. |
| PWA Chromium interactions | **235/235 passed** | 47 checks × 5 runs; zero browser exceptions and zero external requests. |
| Main installer model | **500,000 fault cases** | 5 deterministic seeds; zero modeled invariant violations. |
| Orchard/D79 model | **50,000 fault cases** | 5 deterministic seeds; zero modeled invariant violations, zero modeled device writes, data reads or backups. |
| JavaScript syntax | **PASS** | `node --check` on PWA `app.js` and `sw.js`. |
| PWA manifest and asset checks | **PASS** | JSON parsed; all declared icon files exist; fixed same-origin GET cache allowlist checked. |
| Swift syntax parse | **PASS** | App, root view, and XCTest source parsed with Swift compiler frontend. This is not a SwiftUI SDK type-check or app build. |
| AArch64 kernel build | **PASS** | Rebuilt freestanding ELF with Clang/LLD and warnings-as-errors. ELF header/segments inspected. |
| QEMU kernel boot | **NOT RUN** | `qemu-system-aarch64` is not installed in this workspace. The CI workflow contains a generic QEMU `virt` boot check using QEMU's generic loader. |
| Xcode/iOS build and XCTest | **NOT RUN** | `xcodebuild` and Apple's iOS SDK are unavailable on this Linux workspace. A macOS GitHub Actions workflow is configured but has not been triggered from a published repository. |
| Physical iPhone test | **NOT RUN** | The actual iPhone was not connected or modified. |

## Important distinctions

- Browser tests exercise the installable phone-shaped PWA and its simulated apps. They do not emulate iOS internals.
- The Python fault campaigns exercise in-memory models only. Randomized coverage does not prove absence of failures in a real exploit, installer or hardware port.
- The kernel is a generic AArch64 ELF for QEMU's `virt` board. It is **not** an Apple A13 image, iBoot payload, D79 device tree, or flashable iPhone firmware.
- The native SwiftUI app is a normal app shell. It does not replace SpringBoard, the real lock screen, system Control Center, iOS, or the Apple boot chain.
- The SE 3rd-generation simulator in the macOS workflow is only a 4.7-inch layout proxy, not an A13/iOS 16.5 iPhone SE 2 simulator.

## Safety / installation decision

**Physical installation status: NO-GO / BLOCKED.** The exact Orchard iPhone SE (2020) guide says the model is untested, calls for a backup, and installs Linux alongside iOS after changing storage. Its documented feature list has major hardware functions not ready. This conflicts with the user's explicit no-backup requirement, so the project does not run Orchard or partition the actual phone.

Apple documents the signed boot chain: immutable Boot ROM verifies the signed iBoot bootloader, and iBoot verifies and runs the iOS kernel. A jailbreak-compatible iOS 16.5 route can support experimentation with user-space apps and rootless tweaks, but it is not a replacement OS installation path.

The project intentionally contains no physical-device erase, restore, firmware-write, bootloader-modification, personal-data extraction, or backup function. No simulated “all green” result is treated as proof that a physical iPhone cannot be bricked.

## Reproduction

From the project root:

```sh
pytest -q --disable-warnings
python tests/run_pwa_browser_smoke.py --repeat 5 --output TEST-RESULTS/ALPHA-0.5/FINAL-RUN/pwa-browser-smoke.json
python simulator.py campaign 100000 20261271
python orchard_simulator.py --campaign 10000 --seed 20261391
make -C kernel clean all
file kernel/kernel.elf
readelf -h kernel/kernel.elf
readelf -l kernel/kernel.elf
swiftc -frontend -parse native-ios/Sources/SEOpenOS/SEOpenOSApp.swift native-ios/Sources/SEOpenOS/SEOpenOSRootView.swift native-ios/Tests/SEOpenOSUITests/SEOpenOSUITests.swift
```

See `summary.json` for the machine-readable aggregate.

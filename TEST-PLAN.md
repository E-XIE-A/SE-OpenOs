# SE OpenOS test plan

## Scope

All current automated tests are offline and synthetic. They validate project code, policy enforcement, package metadata gating, state cleanup, UI behavior, and build-artifact properties. They do not test an actual iPhone, the USB stack, jailbreak exploits, Apple's signing servers, or recovery mode.

## Automated coverage

- Exact target identity: iPhone12,8 / A13 / arm64e / iOS 16.5.
- Firmware compatibility boundaries for the documented TrollInstallerX/TrollStore route.
- Malformed versions and wrong device/chip/architecture.
- Virtual USB missing/disconnect at multiple workflow stages.
- Locked/untrusted host / Developer Mode conditions.
- Project battery and free-space safety thresholds (heuristics, not Apple requirements).
- Simulated exploit crash, reboot, missing jailbreak app.
- Package hash, manifest, architecture, bundle identifier, provenance, launch health.
- Staging / commit / post-install / respring faults and virtual staging cleanup.
- Hard blocks for backup, personal-data reads, export, erase, restore, DFU restore, firmware flash, bootloader unlock, real USB, and device writes.
- No successful result may claim a native install; even a hypothetical verified payload reaches `DRY_RUN_READY` only.
- Source scan for hardware/network/device libraries in the mock Python engine.
- Browser suite checks for the same key invariants.
- PWA mobile smoke: unlock, open Settings, Notes, Files, edit session-only note, zero JavaScript errors.
- PWA privacy regression tests: in-memory-only demo state; no localStorage, IndexedDB, camera, USB, serial, XHR, WebSocket, or direct app fetch usage; service-worker allowlist is restricted to same-origin static asset URLs.
- Native iOS UI-test source added for launch/unlock, device profile, session notes, calculator arithmetic, and non-firmware disclosure. These tests are configured in GitHub Actions but not executed locally because Xcode/iOS Simulator is unavailable.
- Orchard D79 readiness model: exact device/board/boot profile, untested status, host/backup/transport gates, per-feature driver readiness, and simulated install/boot state machine. Every simulated stage can be fault-injected; post-write failures reset only the virtual disk snapshot.

## Repeated testing performed

- Python `pytest`: 43 tests plus 38 subtests, executed five consecutive times.
- Python randomized fault campaign: 500,000 total cases over five deterministic seeds.
- Browser Safety Lab: 34/34 regression checks passed, plus a 50,000-case campaign and three additional 50,000-case campaigns (200,000 browser fault cases total in that browser session).
- Browser hard-block checks: wipe returns `POLICY_BLOCK`; normal flow returns `NATIVE_OPENOS_PACKAGE_NOT_BUILT`.
- PWA mobile viewport smoke: passed unlock, settings, notes, and files; no page errors.
- PWA privacy scan: no localStorage, IndexedDB, WebUSB, Web Serial, or getUserMedia usage in app logic.
- Orchard D79 simulator: targeted unit tests cover blocker gates, all transaction stages, stale plan, corrupted artifact, missing firmware, disconnect, power loss, first-boot panic, unverified touch, and virtual rollback; a deterministic 100k-case campaign is run repeatedly.
- Browser readiness dashboard: 27 deterministic regression assertions and seeded fault campaigns; no network or hardware APIs.
- Swift source: syntax parse passed; no iOS SDK type-check/build/run was possible here.
- AArch64 kernel: compiled with Clang/LLD; output inspected as ELF64 little-endian AArch64, entry `0x40080000`; no QEMU system emulator is installed here, so it was not booted.
- Windows PnP script: source-reviewed only; PowerShell/physical Windows and device tests were not available.

## Resume-run results (2026-12-20)

- Python regression suite: 77 tests and 69 parameterized subtests, passed in five consecutive runs.
- Main installer mock campaign: 5 × 100,000 cases (500,000 total) on five deterministic seeds; zero invariant violations.
- Orchard D79 transaction mock campaign: 5 × 10,000 cases (50,000 total) on five deterministic seeds; zero invariant violations, zero `real_device_writes`, zero `personal_data_reads`, and zero `backups_created`.
- PWA static checks: Node syntax checks for app and service worker, manifest JSON parse, required-file verification, memory-only state verification, and service-worker same-origin/GET/asset-allowlist checks all passed. A fresh headless browser UI run could not be performed because this environment blocked browser navigation (`ERR_BLOCKED_BY_ADMINISTRATOR`).
- Native Swift sources and XCTest source: Swift compiler frontend parse passed. No iOS SDK type-check, Xcode build, or XCTest run was possible because Xcode and an iOS Simulator are not installed in this Linux environment.
- Generic kernel: clean AArch64 cross-compile and ELF-header inspection passed. No QEMU system emulator is installed, so no QEMU boot is claimed.
- Windows USB diagnostic: source-level review only; no physical Windows PnP query or device connection was performed.

These numbers are model and static-code results. They are not evidence that an exploit, installer, kernel, or driver works on a physical iPhone.

## Mandatory tests before any real-device modification

1. Build the native app on macOS using an actual iOS SDK; resolve all compiler/type-check errors.
2. Run it in an iOS Simulator at the 4.7-inch SE layout and exercise all screens.
3. Review bundle contents, signing, entitlements, Info.plist, network permissions, and the final SHA-256.
4. Test as a normal app on a spare device first; verify it does not request personal-data permissions and does not persist user-entered demo data.
5. If exploring a rootless tweak, test it in an emulator/simulator or disposable test device first, beginning with no-op code and reversible changes. Do not install a SpringBoard-injection package that has not passed those tests.
6. For Orchard D79: obtain independent SE2 hardware validation, verify all mandatory drivers, and resolve host/boot-transport support before considering a device test. The upstream guide recommends a backup. Because this user refuses backups, no physical storage-changing install is considered acceptable in this project.
7. Keep erase, restore, firmware flash, DFU, and bootloader operations outside the project. There is no rollback-proof plan for an independent A13 OS.

## Pass criteria

A green mock result only means modeled software invariants held. It is not a no-brick certificate. Orchard lists the D79 SE2 as untested and with major driver gaps. No physical installation is authorized by a passing simulation.


## Alpha 0.4 release-artifact validation

- Added `tests/test_release_artifacts.py` to inspect the actual AArch64 ELF header, loadable program headers, executable entry region, BSS/zero-fill, kernel banner disclaimer, native UI test identifiers, and the corrected simulator CI target.
- The GitHub Actions workflow now targets the available iPhone SE (3rd generation) simulator on iOS 26.2 as a display-geometry proxy. This is not an iPhone SE 2 / A13 / iOS 16.5 simulator. The runner inventory is checked in the project research notes.
- Local run limitations remain: no QEMU system emulator, Xcode, iOS SDK, macOS simulator runtime, or authorized physical Windows device is available in this Linux workspace. The updated CI workflow is a future macOS validation path and has not run here.
- See `ALPHA-0.4-STATUS.md` for exact run counts and the real-device NO-GO decision.


## Alpha 0.4 final run

- Five final pytest runs: 84 tests + 69 parameterized subtests passed on each run.
- Fresh main installer fault campaign: 500,000 total synthetic cases, zero modeled invariant violations.
- Fresh Orchard D79 fault campaign: 50,000 synthetic cases, zero modeled invariant violations, zero simulated device writes, zero personal-data reads, zero backups.
- The kernel was rebuilt with `-Werror`; ELF header and load segments were inspected.
- Inline dashboard scripts, PWA JavaScript, PWA manifest and CI/XcodeGen YAML parsed successfully.
- Added Ubuntu CI to attempt QEMU `virt` UART boot and repeat all mock tests; added macOS CI to run native XCTest on the SE 3 display-geometry proxy. Both workflows are configured only and remain unexecuted here.
- Chromium did not render the app under this restricted container; no interactive browser pass is claimed. Xcode, QEMU, and PowerShell are not installed locally.
- Physical-device changes remain blocked.

## Alpha 0.7 final release validation (2026-12-20)

- Python regression suite: **94 tests + 69 parameterized subtests passed in five consecutive runs**.
- Chromium PWA interactions: **250/250 checks passed** (50 checks × five runs), zero browser errors, zero external requests.
- Responsive viewport checks: 320, 375, 390, and 430 CSS pixels; no horizontal overflow.
- Main installer/readiness model: 500,000 synthetic fault cases; zero modeled invariant violations.
- Orchard D79 model: 50,000 synthetic fault cases; zero modeled invariant violations, zero model device writes, zero personal-data reads, zero backups.
- PWA source and deployable static site match byte-for-byte for HTML, JavaScript, CSS, service worker, and manifest. Service worker cache name bumped to `se-openos-alpha07-static-v2` for update delivery.
- PWA fills the viewport, uses iOS's real status bar, and does not draw a fake Home button or home indicator.
- Node JavaScript checks, manifest parsing, shell syntax, workflow YAML, and privacy/asset guardrails passed.
- Swift app and XCTest source passed Swift frontend syntax parsing; full Xcode/iOS SDK build and simulator tests remain pending because the current workspace is Linux without Xcode.
- Generic AArch64 kernel rebuilt with Clang/LLD and `-Werror`; ELF64/AArch64 entry, executable load segment, BSS and firmware disclaimer inspected. QEMU boot remains pending because `qemu-system-aarch64` is unavailable.
- Chromium local service-worker/offline integration was not run because local navigation is blocked by this workspace's browser policy. Static allowlist checks passed.
- No physical iPhone, USB, backup, personal data, erase, restore, partition, or firmware operation was performed.

See `TEST-RESULTS/ALPHA-0.7/FINAL-VALIDATION-REPORT.md` for complete result boundaries and the installation steps.

## Alpha 0.9 release validation (2026-12-20/21)

- Five clean Python regression runs: 99 passed + 69 parameterized subtests per run.
- One fresh Chromium browser run: 50/50 checks passed.
- Main and Orchard synthetic fault campaigns: 500,000 + 50,000 cases; zero modeled invariant violations; zero modeled real-device writes, personal-data reads, or backups.
- Swift calculator engine: 10 named cases + 2,000 deterministic arithmetic cases passed; Swift syntax parse passed.
- AArch64 kernel clean build and ELF structural checks passed. Runtime QEMU boot was attempted but blocked because `qemu-system-aarch64` is unavailable in this workspace.
- Xcode build and simulator UI tests remain pending because this environment is Linux. A macOS GitHub Actions workflow is configured but no remote repository workflow has been run.
- Service-worker integration test was added and wired into CI; local browser navigation to localhost was blocked by the workspace administrator policy, so it is pending a normal runner.
- Physical iPhone testing was not performed. No backup, personal-data access, USB write, erase, restore, jailbreak, partition, or firmware write occurred.

## Alpha 0.10 release validation (2026-12-21)

- Python regression: 101 passed + 69 parameterized subtests in each of five consecutive runs.
- Chromium UI: 50/50 per run, three independent runs (150/150 total).
- Main synthetic installer model: 10,000 cases; zero modeled invariant violations.
- Orchard synthetic model: 5,000 cases; zero invariant violations, zero simulated real-device writes, zero personal-data reads, zero backups.
- Swift calculator: 10 named scenarios + 2,000 deterministic arithmetic cases passed.
- Swift syntax parsing, AArch64 clean cross-build/ELF structural verification, JavaScript syntax, PWA manifest, deploy/source parity, and workflow YAML syntax passed.
- QEMU runtime boot not run (QEMU binary unavailable; package/network installation blocked).
- Xcode build and iOS Simulator UI tests not run (Linux workspace; requires macOS runner).
- Service-worker localhost/offline integration attempted but blocked by host browser policy (`ERR_BLOCKED_BY_ADMINISTRATOR`); wired into Ubuntu CI.
- No physical phone, backups, personal data, USB writes, erase, restore, partition, jailbreak, or firmware operations performed.

Exact outputs are under `TEST-RESULTS/ALPHA-0.10/`.

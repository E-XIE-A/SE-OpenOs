# SE OpenOS Alpha 0.10 — Status

## User-facing build

The `install-site/` folder is ready to host as a static HTTPS PWA. On iPhone, open the hosted URL in Safari and choose Share → Add to Home Screen. The PWA runs inside iOS and does not replace iOS.

## Fresh local validation in this workspace

- Python regression: **99 passed + 69 parameterized subtests** on each of five fresh runs.
- Chromium UI: **50/50 checks passed** in the fresh final run; no runtime errors or external requests.
- Synthetic fault models: **500,000 main-model cases + 50,000 Orchard-model cases**, zero modeled invariant violations. Orchard model reports zero simulated device writes, personal-data reads, or backups.
- Swift calculator engine: **10 named scenarios + 2,000 deterministic arithmetic cases passed**.
- Swift syntax parse passed for app and UI-test sources. This is not an Xcode build.
- JavaScript syntax, shell syntax, GitHub Actions YAML parsing, service-worker test Python syntax passed.
- AArch64 kernel rebuilt with Clang/LLD and warnings-as-errors; ELF structural verification passed.
- `ui-pwa/` and `install-site/` assets matched byte-for-byte, including icons and restrictive hosting headers.

## Remaining gates

- QEMU runtime boot: **not run**. `qemu-system-aarch64` is not installed in this Linux environment; the runner exited before launch with missing-tool status 2.
- Xcode build and iOS Simulator UI tests: **not run**. `xcodebuild` and `xcrun` are unavailable on this Linux host.
- Local service-worker/offline integration: **blocked** by this workspace's browser administrator policy for localhost. It is wired into GitHub CI; no pass is claimed here.
- GitHub Actions: workflows are configured but have not run remotely because no GitHub repository is connected.
- Physical iPhone: not tested. No backup, personal-data access, USB write, erase, restore, partition, jailbreak, or firmware write occurred.

**Physical replacement OS install: NO-GO.** This package is not iPhone firmware. Never flash the generic QEMU kernel ELF to the phone.

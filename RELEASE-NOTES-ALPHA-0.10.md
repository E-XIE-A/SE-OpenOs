# SE OpenOS Alpha 0.10 release notes

Alpha 0.10 is a maintenance and validation release based on Alpha 0.9.

## Changes

- Updated the PWA, native app shell, kernel banner, kernel version marker, documentation, and deployment cache name to Alpha 0.10.
- Added two project guardrails for release version consistency and memory-only/session-only PWA behavior.
- Rebuilt the freestanding AArch64 generic QEMU kernel from a clean tree and reran ELF structural checks.
- Repeated Python regressions five times and Chromium interaction tests in three independent runs.
- Revalidated the pure Swift calculator engine and native Swift source syntax.
- Preserved the explicit no-backup/no-personal-data/no-device-write policy.

## Validation summary

See `TEST-RESULTS/ALPHA-0.10/FINAL-VALIDATION-REPORT.md` for exact commands and pass/fail status. QEMU runtime boot, Xcode/iOS Simulator build and UI tests, and localhost service-worker integration are pending for environment reasons; they are not reported as passes.

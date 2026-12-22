# SE OpenOS risk register — updated 2026-12-21 / Alpha 0.10

| Risk | Severity | Current mitigation | Remaining limitation |
|---|---|---|---|
| Mistaking generic AArch64 ELF for iPhone firmware | Critical | Kernel is explicitly QEMU-virt-only; never shipped as a phone image | No D79 board-specific boot kernel in this repo |
| Apple secure boot / boot access | Critical | No bootloader, BootROM, or firmware operations in this project | Alternative boot paths are research-only and device-specific |
| Orchard D79 install not field-tested | Critical | Real install is hard-blocked; separate readiness simulator reflects upstream status | Orchard D79 page says nobody has tested SE2; compatibility matrix build recipe is not a tested boot |
| User refuses backup | Critical | No backup/export/read path; simulated installs only | Orchard's own SE2 guide recommends backup; no-backup attempt is not approved here |
| Missing phone hardware drivers | Critical | D79 feature matrix reproduced in lab | GPU, backlight, cellular, audio, camera, charging, rotation and Touch ID not ready; touch/Wi-Fi/BT uncertain |
| Tethered boot | High | Clearly documented in research | Current Omarchy A design requires host-assisted launch after cold boot |
| Special A13 boot transport hardware | High | Flagged in preflight | A13 usbliter8 path is not plain PC USB; hardware/firmware combination remains unverified for this exact device/iOS |
| iOS 16.5 restore availability | High | No restore function | iOS 16.5 is no longer Apple-signed; standard restore can move device to a newer iOS |
| Kernel panic / failed boot | High | Fault injection and virtual rollback tests | Simulation cannot prove physical device recovery |
| APFS/storage modification | Critical | No physical partition operations; stale-plan checks modeled | A wrong storage plan or power loss can cause real data loss or an unusable system |
| Personal data inadvertently copied | High | No backup/export APIs; PWA state volatile; SwiftUI app in-memory | Static PWA app assets may be cached; they do not contain phone data |
| Native app fails Xcode build | Medium | macOS CI workflow and XCTest UI test source included | No Xcode/iOS SDK run in this environment |
| Rootless tweak destabilizes SpringBoard | High | No SpringBoard injection or package included | Needs separate build, code review and disposable-device testing |
| Windows USB transport | High | Read-only PnP presence diagnostic only | Orchard guide expects Linux/macOS; Windows/WSL USB passthrough is not verified for D79 |
| QEMU machine mismatch | High | Generic ARM kernel is for QEMU `virt` only | Does not model Apple A13 peripherals |

## Non-negotiable project invariants

- No phone backups.
- No reading or exporting photos, messages, contacts, files, passwords, or keychain data.
- No uploading phone content.
- No physical USB writes, DFU commands, erase, restore, firmware flash, or partition changes.
- No device installation function in the project.
- A simulation success cannot say “installed,” “safe to flash,” or “will not brick.”

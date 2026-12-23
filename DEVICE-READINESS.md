# iPhone SE 2 (D79) readiness report — refreshed 2026-12-21 / Alpha 0.10

## Verdict

**Not ready for this project’s no-backup installation requirement.** Orchard’s generated compatibility metadata includes an A13/D79 build recipe, but its public “Does my device work?” table still marks the iPhone SE (2020) install status as “should work” rather than verified and has no tester listed. The dedicated D79 page explicitly says nobody has tried this model and instructs users to back up before installation. Multiple hardware features are still uncertain or unavailable. A build recipe is not proof of a successful boot on this exact phone.

## Identity

| Field | Value |
|---|---|
| Product type | `iPhone12,8` |
| Device | iPhone SE (2nd generation, 2020) |
| SoC | A13 T8030 |
| Orchard board | `d79` |
| Linux device tree | `t8030-d79` |
| Boot entry | `usbliter8` |
| Boot method | `custom-dfu-recovery` |
| Platform | Apple 16K / 16,384-byte pages |
| Boot.json reference | `22G100` |
| User's installed iOS | `16.5` (reported by user; no physical inspection performed) |

## Per-feature status from Orchard's D79 page

| Feature | Published status | Practical meaning |
|---|---|---|
| Display | Should work, boot-loader framebuffer | Basic display output only; not a polished phone display driver |
| Screen power / backlight | Not yet | Screen power and brightness behavior unavailable |
| GPU desktop | Not yet | No GPU-accelerated desktop |
| Touchscreen | Should work, untested | Not verified on SE2 |
| Buttons | Should work, untested | Not verified on SE2 |
| Wi-Fi | Should work, untested | Not verified on SE2 |
| Bluetooth input | Should work, but no driver binds | Do not assume usable |
| Bluetooth audio | Not yet | Unavailable |
| Cellular | Not yet | No normal cellular phone use |
| Battery status | Should work, untested | Not verified on SE2 |
| Charging | Not yet | Critical daily-use limitation |
| Suspend / resume | Should work, untested | Not verified on SE2 |
| Speakers / microphone | Not yet | Calls/media audio unavailable |
| Cameras | Not yet | No camera support |
| Touch ID | Not yet | No Touch ID |
| Rotation | Not yet | No automatic rotation |
| Accelerometer / gyroscope / light sensor | Not yet | Sensor-backed behavior unavailable |

The Orchard feature page also notes USB serial/network as uncertain but says no driver binds. The current compatibility matrix has two useful distinctions: its generated build table marks D79 as a supported build target with an install recipe, while its user-facing install-status table marks SE 2020 as “should work” (not confirmed) and lists no tester. The dedicated D79 page independently says “Should work, untested.” We therefore treat the physical installation as unverified.

## Install workflow — conceptual only

Orchard's documentation describes a host-driven boot/recovery path, not a standard PC ISO. A temporary recovery system boots in RAM; the tool inspects storage; it calculates a partition plan; and an install step writes a boot partition and Linux root, formats them, installs a hash-checked root filesystem, adds device firmware, and writes kernel/initrd/device-tree/boot-entry files. Later cold starts are host-launched/tethered.

The guide for this exact SE2 says to back up, uses a Linux or macOS host, connects the phone in DFU, shrinks the iOS storage allocation and places Linux beside iOS. It does **not** offer a wipe-and-replace experience. The user’s Windows 11 host and no-backup preference are therefore not aligned with the documented route. The matrix’s build/install recipe is not enough to override the explicit untested device page or the backup warning.

## Boot access research

The D79 record names `usbliter8`. Public documentation describes this A12/A13 exploit as a special low-level USB transport that normally requires an RP2350-class microcontroller board; an ordinary PC USB connection is not enough. A patchfinder fork reports tests on iPhone SE 2 for later iOS 26.5/27 firmware, but that is not evidence for this user's iOS 16.5 + Orchard D79 path. Treat this as research status, not a recipe.

## What we can safely do now

1. Build and test our own mobile UI and native app separately from the boot process.
2. Use the Orchard public docs and D79 feature matrix to plan the hardware bring-up backlog.
3. Run our in-memory installer/partition/boot state simulator against fault injection.
4. Continue the generic AArch64 kernel in QEMU once a generic emulator is available; it will not emulate the A13.
5. Keep real install disabled until D79 is tested by the upstream community, mandatory drivers work, host transport is validated, and a recovery plan is available.

## Why the no-backup setting blocks the real install

The user does not authorize backups or collection of phone data. We honor that by not adding any backup/export mechanism. Orchard's own SE2 instructions nevertheless recommend backing up before installation, and the model remains untested. The project therefore does not proceed with real storage changes. A “no-backup” mode would remove an explicit upstream safety precaution while attempting an untested partitioning/boot workflow; the simulator can explore the logic, but it cannot make that physical risk disappear.

## Sources

- Orchard device page: https://orchardlinux.org/devices/iphone-se-2020/
- Orchard D79 device record: https://github.com/OrchardLinux/orchard/blob/main/docs/devices/d79.md
- Orchard compatibility matrix: https://github.com/OrchardLinux/orchard/blob/main/docs/compatibility.md
- Omarchy A boot/install architecture: https://github.com/OrchardLinux/omarchy-a/blob/main/docs/how-it-works.md
- Omarchy A main project and build information: https://github.com/OrchardLinux/omarchy-a
- usbliter8 hardware requirements reference: https://github.com/TequilaDash/usbliter8-backup
- ElcomSoft technical background: https://blog.elcomsoft.com/2026/07/a12-usbliter8-bootrom-sigpatches/

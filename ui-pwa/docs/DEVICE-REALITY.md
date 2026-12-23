# Device reality: iPhone SE (2nd generation)

Target: `iPhone12,8` / A13 Bionic / 4.7-inch 1334 × 750 display / user's stated iOS 16.5.

A custom iOS-like interface can be installed as a Home Screen web app. It runs in Apple's web-app environment and cannot replace SpringBoard, the real lock screen, Control Center, phone service, Touch ID, or the iOS kernel.

For this exact device/firmware combination, the current iOS Guide's SE 2 firmware selection places iOS 15.0–16.6.1 on the Dopamine (TrollStore) route. TrollInstallerX currently documents support for iOS 16.0–16.6.1 on A9 and later devices. Dopamine is rootless and semi-untethered: after a reboot, the user must launch the jailbreak app again to re-apply the jailbreak. These are public compatibility statements, not a test of the user's physical handset.

Official references:
- https://docs.palera.in/get-started/iPhone-SE-(2nd-generation).html
- https://docs.palera.in/installing-trollstore-trollinstallerx/
- https://ios.cfw.guide/installing-dopamine-trollstore/
- https://ellekit.space/dopamine/index.html

Apple's secure boot chain remains in place. Rootless jailbreak access is not equivalent to replacing the boot ROM, iBoot, kernel, or installing a separate operating system. The generic AArch64 ELF in this project targets the QEMU `virt` board and is not iPhone firmware.

Do not perform a firmware restore, DFU restore, downgrade, or erase as an OpenOS installer. The current device-specific firmware inventory shows iOS 16.5 build 20F66 as unsigned; a standard restore cannot simply reinstall it. A normal Apple restore may require currently signed Apple firmware and can remove the current iOS 16.5 jailbreak opportunity. The project itself does not call restore or DFU tools.

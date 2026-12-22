# Research notes — SE OpenOS / iPhone SE 2 / iOS 16.5

Research date: 2026-12-20.

## Hardware identity

The iPhone SE (2nd generation, 2020) is identified as `iPhone12,8`; it uses the A13 Bionic (D79AP) and a 4.7-inch 1334 × 750 display. Confirmed by the model-specific firmware inventory and Apple's device specifications.

## Jailbreak/install route for iOS 16.5

- The iOS Guide's iPhone SE (2nd generation) firmware matrix places iOS 15.0–16.6.1 on the “Installing Dopamine (TrollStore)” path.
- The TrollInstallerX installation guide says TrollInstallerX supports iOS 16.0–16.6.1 on A9 and later devices. On a computer sideload path, the guide requires a trusted host and Developer Mode on iOS 16+, unless it was installed from jailbreaks.app.
- The Dopamine guide says Dopamine is semi-untethered: after a reboot, the app must be run again to re-apply the jailbreak. Its current support page lists broad A13 support beyond the older 16.x range, but the selected TrollStore route in this project is intentionally limited to the documented 15.0–16.6.1 path.
- TrollStore is a persistent app-installer mechanism, not a custom firmware loader or a replacement OS.
- Public compatibility does not prove the exact physical phone is healthy, has the expected model number, or will complete an exploit successfully.

## Why the current kernel cannot boot on the iPhone

Apple's Platform Security documentation describes the iPhone boot chain: the immutable Boot ROM is the hardware root of trust; it verifies Apple's signed iBoot; subsequent stages verify Apple's signed iOS kernel. A jailbreak operates within the running Apple firmware environment and does not automatically replace this chain.

The kernel in this repository is a freestanding AArch64 ELF for QEMU's generic `virt` board, with a generic PL011 UART mapping. It has no A13 D79AP memory map, Apple boot handoff, device tree, Secure Enclave/SEP integration, baseband, display, touchscreen, storage, USB, power, thermal, or battery drivers. It is a learning target only.

QEMU supports generic AArch64 system emulation, but a generic ARM board is not an emulation of an Apple A13 iPhone. QEMU's ARM board selection is machine-specific; this project does not claim an iPhone 12,8 QEMU machine model.

## Existing Linux/Android work

Project Sandcastle's current status page says its downloadable Android/Linux builds are supported on iPhone 7 / 7+ and iPod touch 7. Its matrix does not list the iPhone SE 2 as supported. It therefore does not provide a practical SE 2 alternative OS path.

## Native app / tweak development

- The native SwiftUI application can offer a phone-like interface inside an app, but it remains subject to iOS sandboxing and cannot replace the real lock screen, SpringBoard, Control Center, cellular stack, kernel, or bootloader.
- For deeper jailbreak customizations, Theos documents a rootless package layout under `/var/jb`, with `iphoneos-arm64` package architecture and `@rpath` handling. Theos also notes that the newer arm64e system ABI requires macOS/Xcode toolchain support; GitHub Actions on macOS is one option for remote builds.
- The safe near-term engineering sequence is: native app shell → build/type-check on macOS → test in the iOS Simulator → test as a normal app on a spare device → only then evaluate a narrowly-scoped rootless tweak. A system-wide SpringBoard hook is not included because it can destabilize the home-screen process and has not been validated here.

## Firmware signing and restore caution

The current model-specific IPSW reference lists iOS 16.5 (build 20F66) in the unsigned firmware history and lists a newer signed firmware. That means a standard Apple restore is not a way to reinstall iOS 16.5. The project never invokes restore or DFU. A simple on-device “Erase All Content and Settings” is distinct from a firmware restore; it erases personal data but does not install OpenOS.

## Video review

YouTube search exposed these related videos and their searchable descriptions:

- AppleAttack, “How to Jailbreak iOS 16.0–16.6.1 with Dopamine 2.0! [A12-A16/M1/M2 NO PC ALL DEVICES]”, published 2024-02-17. Its description covers Dopamine 2, a TrollStore prerequisite, and the advertised compatibility range.
- ProfeJuAntonio, “NEW JAILBREAK DOPAMINE 2 TUTORIAL WITHOUT COMPUTER”, published 2024-02-16. Its description lists A12/A13/A14 devices and iOS 15–16.5.1 among the supported combinations.
- DudePingu, “Dopamine Jailbreak: iPhone 13 Pro, iOS 15.0–16.6.1*”, published 2023-12-04. Its description is a historical A12–A15 example, but it is not device-specific to iPhone SE 2/iOS 16.5.

**Playback limitation:** the browser research tool returned the titles, dates, and descriptions, but direct opening/playback of those YouTube pages failed. I therefore did not watch the full videos or verify their on-screen demonstrations. The current written iOS Guide and official Dopamine repository were treated as the primary technical sources; videos are supplementary and some are from 2023–2024.

## Source links

1. iOS Guide — SE 2 firmware selection: https://docs.palera.in/get-started/iPhone-SE-(2nd-generation).html
2. iOS Guide — Installing Dopamine (TrollStore): https://ios.cfw.guide/installing-dopamine-trollstore/
3. iOS Guide — Installing TrollStore (TrollInstallerX): https://docs.palera.in/installing-trollstore-trollinstallerx/
4. Dopamine official source repository: https://github.com/opa334/Dopamine
5. Apple Platform Security — iPhone/iPad boot process: https://support.apple.com/guide/security/boot-process-for-iphone-and-ipad-devices-secb3000f149/web
6. Apple Platform Security — runtime sandboxing: https://support.apple.com/guide/security/security-of-runtime-process-sec15bfe098e/web
7. Theos — rootless packaging: https://theos.dev/docs/rootless
8. Theos — installation for iOS: https://theos.dev/docs/installation-ios
9. Project Sandcastle — current supported hardware status: https://projectsandcastle.org/status
10. QEMU — emulation overview: https://www.qemu.org/docs/master/about/emulation.html
11. iPhone12,8 firmware history: https://ipsw.us/product/iPhone/iPhone12%2C8/
12. Video — AppleAttack: https://www.youtube.com/watch?v=N_b3i2G_en8
13. Video — ProfeJuAntonio: https://www.youtube.com/watch?v=AlI-RsA9RuE
14. Video — DudePingu: https://www.youtube.com/watch?v=qiFoxHTHmqw

## Research conclusions

1. The iOS 16.5 jailbreak route exists for the identified target in public documentation.
2. It does not authorize a replacement iOS kernel or bootloader.
3. The project can deliver a native-looking app and potentially a jailbreak customization later, but cannot honestly promise an independently bootable SE2 OS with known hardware support.
4. The best current deliverable is a privacy-minimizing native app source plus extensive offline testing, not a firmware flasher.

## Major new finding: Orchard Linux / Omarchy A (reviewed 2026-12-20)

A current candidate exists that was not in the earlier project assessment: Orchard Linux's Omarchy A project. It builds an Arch-based, touch-adapted Linux desktop for Apple A-series devices and publishes a per-board compatibility matrix. It is materially closer to an independently bootable alternative than a rootless iOS tweak, but **the iPhone SE (2020) remains explicitly untested** in the project's own D79 device page.

### Exact D79 page findings

- Device identity: A13 T8030, board D79, product `iPhone12,8`; model numbers A2275/A2298/A2296.
- The page says: “Should work, untested” and “Nobody yet” under Tested by.
- Boot entry: `usbliter8`; method: `custom-dfu-recovery`; device tree: `t8030-d79`; platform is Apple 16K pages; boot.json reference build 22G100.
- The feature list is not phone-ready: display is only a bootloader framebuffer; screen on/off and backlight have no driver; GPU desktop is not working; touchscreen and buttons are “should work”/untested; Wi-Fi, Bluetooth input, battery status, suspend and resume are also uncertain; cellular, Bluetooth audio, charging, speakers, microphone, vibration, cameras, H.265 decode, rotation and Touch ID are marked unavailable.
- Orchard's user-facing SE2 installation page explicitly says to back up first, says it installs alongside iOS by shrinking iOS storage (it does not wipe-and-replace), and describes connecting in DFU.
- Omarchy A is a touch-reworked desktop (Firefox, terminal, window/app switcher, files/task manager and packages), not yet a conventional smartphone OS shell. A custom phone-first shell could be developed on top later if the underlying touch/display/power/input stack matures.

### Important distinction in Orchard's own status data

The board registry has an installation recipe and an `Installs: yes` / `supported` row, but the feature compatibility matrix uses `🤔` for SE2 installation and lists no tester. Orchard defines its status labels and explicitly says a device-tree or boot metadata record does not mean a board has actually booted. We therefore treat SE2 as a *candidate with a declared install recipe*, not as field-verified hardware support.

### How Orchard's installer is architected

The documented flow is not a normal ISO installer. A host starts temporary recovery in RAM over a custom boot chain, obtains a read-only storage inspection and a partition plan, then the install script checks the plan against the live partition table before creating a boot partition and Linux root, formatting them, extracting a hash-checked rootfs, and writing kernel/initrd/device-tree/boot-entry files. Later boots are tethered through the host's launch flow. The docs say the current boot-sequence walkthrough describes an iPad 6 Wi-Fi implementation; do not assume every step is already verified on D79.

The D79 page specifies `usbliter8`. Research on usbliter8 says the underlying A12/A13 exploit requires specialized RP2350-based USB hardware because ordinary PC/Mac USB stacks cannot produce the required low-level USB signaling. This is not a simple direct Windows-to-Lightning installer. Public forked tooling's tested matrix includes A13 iPhone SE 2 on iOS 26.5, not the user's iOS 16.5; this does not establish the SE2/16.5/Orchard combination.

### Decision for this project

Orchard is now tracked as the leading *research candidate* for alternative Linux boot on this A13 device. It is not adopted as an installer dependency, and we do not run or bundle its installer. The user explicitly does not want backups; Orchard's own SE2 instructions say to back up first. Since this exact model is untested, the no-backup policy means our real-device gate remains BLOCKED. The new `orchard_simulator.py` and `device-readiness.html` model the workflow and its failure paths only; they perform zero real device or storage actions.

## usbliter8 research update

- The A12/A13 SecureROM exploit is a low-level, tethered route, not a complete OS image.
- Community forks document use with RP2350 USB helper boards; the normal PC USB stack cannot perform the required signaling.
- Some current patchfinder forks list iPhone SE 2 (A13) tests on iOS 26.5 and iOS 27 beta, but that does not validate iOS 16.5 or the Orchard D79 installer flow.
- ElcomSoft's July 2026 write-up initially noted missing A13 read/write/execute primitives and BootROM signature-patch work in its fork. Later community repositories have moved forward, so that earlier article is historical context, not a statement of current global capability.
- A recent YouTube clip titled “A12/A13 SecureROM exploit usbliter8 with Waveshare RP2350-USB-A” (2026-07-29) was found. YouTube page playback was inaccessible in this environment; only metadata/description could be inspected. I have not watched the full clip and do not rely on its demonstration as proof.

## Video-review limitation

The browser tool exposed metadata and descriptions for a 2026 usbliter8 hardware demonstration and earlier Dopamine tutorials, but direct video playback did not work. No claim is made that the full videos were watched. Written device-specific Orchard docs, compatibility matrices and source repository docs are the basis for the technical assessment.


## Resume research refresh (2026-12-20)

### Current Dopamine/TrollStore evidence

- The current Dopamine project page lists A9–A16 and iOS 15.0–16.6.1, with an explicit exclusion for A12-and-later devices on iOS 16.6–16.6.1. The user's stated iOS 16.5 on an A13 SE2 falls within the published range. Dopamine is rootless: it does not provide unrestricted writes to the whole iOS system filesystem and is not a replacement boot OS.
- The current TrollInstallerX guide lists A9-and-later devices on iOS 16.0–16.6.1. These are published compatibility statements, not an exploit run or guarantee on the user's handset.

### Orchard D79 status clarified from its compatibility table

The current Orchard docs define `🤔` in the `Installs` column as “should work”; it is not the same as a confirmed install. The SE (2020) row is `🤔`, GPU `❌`, touch/Wi-Fi/Bluetooth `🤔`, sound/charging `❌`, sleep `🤔`, rotation `❌`, and no tester name. The device page says “should work, untested” and instructs the user to back up first. The project README says confirmed installs currently extend through A12; it does not claim an SE2/A13 installation is confirmed. This resolves the apparent mismatch between the board registry's recipe metadata and the model-specific install/test status.

The Orchard workflow installs a second system alongside iOS and requires free/partitioned storage; it is not a wipe-and-replace installer. Its later boot is tethered through the host. The D79 page calls for a Linux or Mac host. The A12/A13 `usbliter8` repository explains that ordinary PC/Mac USB stacks cannot reach the low-level USB transport and uses an RP2350-based helper board. The presence of a public boot exploit is not equivalent to a tested SE2 Linux boot or complete phone support.

### Video review update

Search metadata surfaced an August 8, 2026 YouTube video titled “(Full Setup) Raspberry Pico 2 | RP2350 | iCloud Bypass 2026 | A12/A13 | PwnDFU | usbliter8,” whose description includes iPhone SE (2nd generation) in its device list. It also mixes exploit setup with Activation Lock/bypass claims, so it is not treated as authoritative installation guidance. A February 16, 2024 iDevice Central video describes Dopamine 2 support on A12–A14 devices through iOS 16.5.1. The video pages could not be played in this environment; only titles, dates, channel metadata, and descriptions were available. No full-video viewing or verification of on-screen steps is claimed. Current project documentation and the primary exploit/jailbreak repositories remain the evidence base.

### Current signing status refresh

The current iPhone12,8 firmware listing shows iOS 16.5 (20F66) as unsigned. As of the current December 20, 2026 reference check, iOS 27.3 (24C69) is signed for the SE2; restoring with Apple's normal restore flow will not reinstall iOS 16.5. Do not use Restore/DFU restore as an OpenOS installation step, and do not update this device if keeping the 16.5 jailbreak route is important. This is based on the current public signing-status references, not a live query of the user's handset.

### Updated decision

1. Keep the jailbreak-supported iOS interface track active as the practical path to a native-looking app and, only after separate testing, a narrowly scoped rootless customization.
2. Keep Orchard D79 as a research branch only. It is interesting but untested on the exact model, has major missing/uncertain drivers, calls for a backup, and is not a wipe-and-replace option.
3. Continue generic AArch64 kernel learning in QEMU only once a system emulator is available. The existing ELF is not an Apple A13 image.
4. No backup, personal-data access, USB writes, erase, restore, partition, or firmware-flash function is to be added. Physical installation stays blocked under the user's no-backup requirement.

### Sources checked in this refresh

- Dopamine: https://dopamine.dhinak.net/
- TrollInstallerX: https://docs.palera.in/installing-trollstore-trollinstallerx/
- Orchard SE2 device page: https://orchardlinux.org/devices/iphone-se-2020/
- Orchard compatibility matrix: https://github.com/OrchardLinux/orchard/blob/main/docs/compatibility.md
- Omarchy A install architecture: https://github.com/OrchardLinux/omarchy-a/blob/main/docs/how-it-works.md
- usbliter8 project README: https://github.com/AkazawaKazairo/usbliter8/blob/main/README.md
- Apple boot process: https://support.apple.com/guide/security/boot-process-for-ipad-and-iphone-devices-secb3000f149/web
- Current iPhone12,8 signing status: https://ipsw.me/iPhone12%2C8/ and https://ipsw.me/download/iPhone12%2C8/20F66/
- Video metadata: https://www.youtube.com/watch?v=4LJVJGFFS-o and https://www.youtube.com/watch?v=gF4aLv-pSEk


## Additional video and documentation review (2026-12-20)

- Found a YouTube demonstration titled “Run Linux On iPhone SE 2 with UTM SE (Non-Jailbroken)” (2022-08-01). Its video description says it runs Debian 10.4 with XFCE under UTM SE (slow emulation) on the iPhone SE 2 and notes memory limitations. This demonstrates virtualized Linux inside iOS, not a bare-metal boot or replacement OS. The YouTube player could not be opened in this environment, so the full video was not watched and no on-screen procedure is claimed verified. Companion article: https://note.com/noelrecords/n/nf6bac664ad45.
- Current iOS Guide firmware selection still maps the SE 2 firmware range 15.0–16.6.1 to “Installing Dopamine (TrollStore)”; the current guide says this method requires iOS 15.0–16.6.1. This is compatibility documentation, not a test of the handset: https://ios.cfw.guide/get-started/iPhone-SE-(2nd-generation)/ and https://ios.cfw.guide/installing-dopamine-trollstore/.
- Orchard's exact iPhone SE (2020) page remains explicit: A13 T8030 / D79 / `iPhone12,8`, “should work, untested,” backup required, dual-boot next to iOS, and several missing/uncertain drivers. See https://orchardlinux.org/devices/iphone-se-2020/.

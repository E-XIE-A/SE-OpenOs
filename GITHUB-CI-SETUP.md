# Running the outstanding QEMU and Xcode checks

The two remaining platform gates need ordinary cloud runners because this workspace is Linux-only and its browser policy blocks localhost service-worker integration.

## Recommended path: private GitHub repository

1. Connect your GitHub account to ChatGPT.
2. Create a **private** repository named `se-openos` (or use an existing private repository).
3. Put the contents of this project folder at the repository root, preserving `.github/workflows/`.
4. Push the default branch (`main` or `master`). The workflows run on push and pull request; both also support manual `workflow_dispatch`.
5. Open the repository's Actions tab and inspect both jobs:
   - **SE OpenOS offline regression and AArch64 boot validation**: Ubuntu runner, repeated Python tests, synthetic fault campaigns, Chromium PWA tests, localhost service-worker/CSP test, and generic QEMU boot attempt.
   - **Build and test SE OpenOS native iOS app**: macOS 26 runner, XcodeGen project generation, native iOS simulator UI tests, and an unsigned development-only iOS build artifact.

GitHub documents `macos-26` as a supported hosted runner; its current runner image lists Xcode 26.6. This is a general iOS simulator/build environment, not an SE 2/A13 hardware emulator.

## Artifacts and interpretation

- The Ubuntu workflow uploads the generic QEMU ELF, UART boot log, test logs, and browser results.
- The macOS workflow uploads a `.xcresult` bundle and an IPA labeled `unsigned-DEVELOPMENT-ONLY`. It is not a normally signed App Store/Ad Hoc install package and should not be installed directly.
- If a workflow fails, inspect the earliest failing step and its attached logs before changing anything. Do not flash or restore the real phone as a debugging shortcut.

## Privacy

Use a private repository. The repository will contain project source, synthetic test fixtures, and test logs only. Do not add personal phone backups, device serials, screenshots of private data, Apple account credentials, or signing certificates. The project intentionally does not collect data from the phone.

## Device safety

The generic QEMU `kernel/kernel.elf` is not iPhone firmware. Orchard's device-specific SE 2 installation still requires a backup and remains blocked under the user's no-backup requirement. No physical-device erase, partition, restore, jailbreak, or firmware write is enabled in this project.

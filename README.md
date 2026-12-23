# SE OpenOS Engineering Lab 3.0

**Target:** iPhone SE (2nd generation, 2020), product type `iPhone12,8`, A13 Bionic, `arm64e`, iOS 16.5, 4.7-inch 1334 × 750 display.

This release is a tested phone-style Progressive Web App (PWA), SwiftUI companion source, generic AArch64/QEMU kernel experiment, offline installer/readiness models, and a Windows 11 validation workspace.

## What you can use now

The fastest usable build is `install-site/`, a self-contained PWA designed around the iPhone SE 2 screen. It has a lock screen, home screen, app launcher/search, dock, control and notification centers, Settings, Files, Notes, Calculator, Calendar, Clock, and demo Phone/Messages/Camera/Browser/Weather/Photos apps. It can be installed as a Home Screen web app on your iPhone after the site is hosted over HTTPS.

**This PWA runs as an app inside iOS. It does not replace iOS, SpringBoard, Apple's lock screen, the real Control Center, the iOS kernel, or the secure boot chain.** All phone functions are simulations. Calls/messages are not sent; camera/photos/contacts/location and system radios are not accessed or controlled.

## Quickest way to put the interface on your iPhone

1. Download the standalone mobile package from the project release, or use the `install-site/` folder in this source archive.
2. On your Windows 11 PC, open Netlify Drop: <https://app.netlify.com/drop>.
3. Drag the extracted folder containing `index.html` onto the upload area. Netlify publishes it at an HTTPS `netlify.app` address. The deployment is public by URL; use only the static app folder.
4. On your iPhone, open the HTTPS URL in Safari.
5. Tap Share → Add to Home Screen → Add.
6. Launch **SE OpenOS** from your Home Screen.

Netlify's current documentation supports drag-and-drop deployment of a folder or ZIP; the hosted site is public by default. Only the static SE OpenOS source/assets are deployed, not your phone data. The host still receives standard web-request metadata such as the visitor's IP address. Do not upload personal files into the site folder.

Apple's Home Screen instructions: <https://support.apple.com/guide/iphone/add-a-website-icon-to-your-home-screen-iph42ab2f3a7/ios>.
Netlify Drop documentation: <https://docs.netlify.com/start/quickstarts/netlify-drop-quickstart/>.

## Privacy and no-backup requirement

- No phone-backup feature. No personal-data export. No restore operation. No erase operation. No firmware flash, partition editor, jailbreak command, or physical USB write is included.
- PWA notes, virtual files, and settings live in JavaScript memory only and disappear on reload/close. There is no localStorage, sessionStorage, IndexedDB, cookie, or server persistence API in the app code.
- The service worker is configured to cache only a fixed same-origin allowlist of the PWA's own static code and icons. It does not cache notes, virtual files, photos, messages, or phone contents. End-to-end offline reopen testing is queued in CI; it was blocked by this workspace's localhost browser policy.
- The PWA does not call personal-data APIs or external endpoints. Phone and camera apps are mock UI only.
- The SwiftUI companion uses in-memory `@State` only and requests no personal-data permissions.
- `windows/ReadOnly-AppleUsbCheck.ps1` reads only Windows Plug-and-Play friendly name/status/class metadata. It avoids device IDs/serials and does not read phone content.

## Engineering scope — separate tracks

### 1. PWA install build

`install-site/` is the ready-to-host site. `ui-pwa/` is its source folder. Run the Chromium browser suite with:

```sh
python -m pip install -r requirements-browser.txt
python -m playwright install chromium
python tests/run_pwa_browser_smoke.py --repeat 5 --output TEST-RESULTS/ALPHA-0.10/pwa-browser-smoke.json
```

### 2. Native iOS companion app

`native-ios/` contains SwiftUI source and XCTest UI tests. It has a minimum deployment target of iOS 16.0, compatible at the deployment-target level with iOS 16.5. Full build/testing requires Apple's Xcode on macOS. The included workflow uses a current macOS 26 runner and an available generic iPhone simulator; that validates iOS app behavior but is **not** an iPhone SE 2/A13/iOS 16.5 hardware emulator. The unsigned development IPA produced by CI is not installable as-is by ordinary iOS app installation.

The native app is an ordinary app shell; it cannot replace SpringBoard, the real lock screen, the real Control Center, or iOS. A jailbreak-based system customization would be a separate project and must be reviewed and tested independently.

### 3. Generic AArch64 kernel

`kernel/` is a small ARM64 kernel for QEMU's generic `virt` machine. It runs protected user programs with system calls and memory limits, a disk filesystem, a shell with pipelines, and a desktop screen with keyboard input. It is not iPhone firmware. **Never flash `kernel/kernel.elf` to the phone.**

- Windows 11: double-click `windows/SE-OpenOS.bat`. The app checks your PC, tells you what is missing and where to get it, starts and stops SE OpenOS, and looks after its virtual disks. It downloads and installs nothing, and it never talks to a phone. Disks, their backups and the log are kept in `SE OpenOS` in your user folder, so a new release does not touch them. The `Alt` key with 1 to 4 changes the page. Windows screen readers cannot read this app yet.
- The older launchers still work: `windows/Run-Desktop.bat` for the desktop, `windows/Run-Kernel.bat` for text only.
- Linux or WSL: `bash kernel/run-qemu-test.sh`

See `kernel/README.md` for commands, layout and limits.

The pure Swift calculator engine can be tested without Xcode: `bash native-ios/run-calculator-smoke.sh`.

### 4. Simulated installation safety models

`simulator.py` and `orchard_simulator.py` are pure-Python models. They never access USB, real storage, the iPhone, backups, user data, network, or firmware. Their fault campaigns test model invariants only and cannot prove a physical device cannot be bricked.

Run all offline regression tests:

```powershell
py -3 -m pip install -r requirements-dev.txt
py -3 -m pytest -q
py -3 simulator.py campaign 100000 20261220
py -3 orchard_simulator.py --campaign 10000 --seed 20261220
```

### 5. Private browser-based virtual device lab

Open `virtual-device-lab/index.html` in Edge or Chrome. It provides an isolated, local-only model of a phone screen, staged boot flow, virtual CPU/memory indicators, logs, model checks, and fault injection. It needs no GitHub, WSL, QEMU installation, server, or network connection. It does **not** execute the ARM64 kernel or emulate Apple A13 hardware; see `virtual-device-lab/README.md` for its limits.

### 6. Windows 11 validation

- Open the offline Safety Lab: double-click `windows/Open-Safety-Lab.bat` or open `safety-lab.html` in Edge/Chrome.
- Run Python tests: `windows/Run-Python-Tests.bat`.
- Run the repeated release tests: `windows/Run-Release-Validation.bat`.
- Run the PWA browser suite: `windows/Run-Browser-Smoke.bat`.
- Read-only USB presence check: `windows/Run-ReadOnly-USB-Check.bat`.

The USB checker only detects Windows PnP metadata; it does not verify iOS version or phone model, read personal content, or modify the phone.

## Running the pending cloud checks

See `GITHUB-CI-SETUP.md` for the private-repository workflow. The included Ubuntu job runs the generic QEMU boot test and localhost service-worker integration; the macOS 26 job runs Xcode build and simulator UI tests. These workflows are configured but are not yet executed remotely because no GitHub repository is connected.

## Current research and hard blocker

Orchard's exact iPhone SE 2020/D79/iPhone12,8 device page now says “should work, untested”, tells users to back up first, and installs Linux alongside iOS by repartitioning storage. It lists major unsupported hardware functions. Since you do not want a backup and the specific phone remains untested, the real Orchard install remains blocked.

Dopamine supports A12–A13 devices on iOS 15.0–18.7.1 according to its current project page; this is a jailbreak of the running iOS environment, not a replacement OS. Jailbreaking can reduce device security/stability and may cause data loss. No jailbreak or package installation is run by this project.

## Physical-device status: NO-GO

The project has no physical install or flash action. It is not ready to wipe/replace iOS. Real hardware test, recovery validation, storage/boot research, verified native app build, and a user-approved recovery plan would all be prerequisites. Given the no-backup constraint, the current independent OS installation route remains blocked.

## Current milestone

Alpha 2.5, system services and a first desktop. See `RELEASE-NOTES-ALPHA-2.5.md` for what changed and for known limits. Results are in `TEST-RESULTS/ALPHA-2.5/`. Files for earlier versions are kept as history.

`VERSION` holds the only version number. After changing it, run `python tools/version.py --write` and rebuild the kernel.

## Licence

Apache License 2.0. See `LICENSE`.

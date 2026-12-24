# SE OpenOS Engineering Lab 3.5

A small operating system, written from scratch. It runs in an emulator (QEMU) on your PC and has windows, files, a command shell, programs with permissions, and an internet connection. The long-term goal is an open system for the iPhone SE (2nd generation, `iPhone12,8`, A13).

**It cannot be installed on a phone, and nothing in this project writes to a phone.** See [iPhone status](#iphone-status-no-go).

![The desktop](documentation/screenshots/alpha-3.5-desktop.png)

## Try it on Windows 11

1. Download this project (Code, then Download ZIP) and extract the ZIP.
2. Double-click `windows/SE-OpenOS.bat`.
3. The app says what is missing (Python and QEMU) and where to get it. It downloads and installs nothing itself.
4. Press Start.

**[How to use it](documentation/USER-GUIDE.md)**: the desktop, commands, your files, the internet, and what to do when something goes wrong.

The app also looks after your virtual disks. They are kept in `SE OpenOS` in your user folder, so a new release does not touch them. The `Alt` key with 1 to 4 changes the page. Windows screen readers cannot read this app yet.

Without the app: `windows/Run-Desktop.bat` for the desktop, `windows/Run-Kernel.bat` for text only.

On an iPhone or iPad, inside the free app UTM SE and without changing iOS: [how to](documentation/ON-YOUR-IPHONE.md). Nobody has tried this on a real device yet.

On Linux or WSL:

```sh
bash kernel/install-qemu-deps-ubuntu.sh            # once
python3 tests/run_kernel_qemu.py --screen          # the desktop
bash kernel/run-qemu-test.sh                       # build it and run every kernel test
```

In the desktop, `Alt+Space` or `F1` opens the launcher. In the console, type `help`.

## What is here

| Part | Folder | Guide |
| --- | --- | --- |
| The operating system | `kernel/` | [Kernel](kernel/README.md), [windows and programs](documentation/APPLICATIONS.md), [shell and services](documentation/IPC-AND-SHELL.md) |
| Permissions, signed programs and the network | `kernel/perm.c`, `kernel/net.c`, `tools/sign.py` | [Permissions and signing](documentation/PERMISSIONS-AND-SIGNING.md), [networking](documentation/NETWORKING.md) |
| Kit for writing programs | `sdk/` | [Write a program](sdk/README.md), [make it an add-on](documentation/ADD-ONS.md) |
| Windows app and launchers | `app/`, `windows/` | Above |
| Demo of a phone interface as a web app | `install-site/`, source in `ui-pwa/` | [Put it on your Home Screen](install-site/INSTALL-ON-IPHONE.md) |
| The same demo as a SwiftUI app | `native-ios/` | Below |
| Virtual laboratory: tests the system on many virtual machines and breaks them on purpose | `lab/`, `windows/Run-Lab.bat` | [The laboratory](documentation/VIRTUAL-LAB.md) |
| Models of a phone installation, and a browser lab | `simulator.py`, `orchard_simulator.py`, `virtual-device-lab/` | [Virtual device lab](virtual-device-lab/README.md) |

The two phone demos are ordinary apps inside iOS. They do not replace iOS, the lock screen, Control Center or the boot chain. Calls, messages, camera and photos in them are pretend. The operating system in `kernel/` is separate from them.

The SwiftUI app needs Apple's Xcode. GitHub builds it and tests it in a generic iPhone simulator, which is **not** an iPhone SE 2/A13/iOS 16.5 hardware emulator. The unsigned file it produces cannot be installed on a phone in the normal way.

## Safety and privacy

- No phone-backup feature. No personal-data export. No restore operation. No erase operation. No firmware flash, partition editor, jailbreak command or physical USB write is included.
- **Never flash `kernel/kernel.elf` to a phone.** It is made for QEMU's generic ARM64 machine and is not iPhone firmware.
- The web demo keeps notes and files in memory only, so they are gone when it closes. It calls no outside service. If you host it, the page is public; do not put personal files in its folder.
- `windows/ReadOnly-AppleUsbCheck.ps1` reads only the name, status and class of connected devices from Windows. It reads nothing from a phone.
- The phone-installation models are plain Python. They cannot prove that a real device is safe.

## iPhone status: NO-GO

There is no way to install SE OpenOS on an iPhone, and the project contains no such action.

- Orchard, the closest project, says on its iPhone SE 2020 page: should work, untested, make a backup first. It changes the partitions of the phone.
- Dopamine lists A12 and A13 devices on iOS 15.0 to 18.7.1. It changes a running iOS and does not start another system. Nothing here runs a jailbreak.

Before any test on a real phone, the project would need a proven boot route, a recovery plan and the owner's consent. See `DEVICE-READINESS.md`, and [what would have to happen first](documentation/A13-FEASIBILITY.md).

## Tests

```sh
python3 -m pip install -r requirements-dev.txt
python3 -m pytest -q
bash kernel/run-qemu-test.sh
node --test virtual-device-lab/core.test.js
python3 tests/performance.py       # how fast it is, compared with the last measurement
python3 tools/check_release.py FOLDER --build --boot      # a finished release, after python3 release-build.py
```

GitHub runs these on Linux, the launchers and most tests on real Windows, and the iPhone demo on a Mac when one is free. A branch called `planted/...` also runs the planted bugs: the kernel is broken on purpose in more than 200 ways, and a test must notice each one.

## Version

Alpha 3.5: internet and permissions. See [what changed and what is known not to work](RELEASE-NOTES-ALPHA-3.5.md) and the [security review](SECURITY-REVIEW-ALPHA-3.5.md). Results are in `TEST-RESULTS/ALPHA-3.5/`. Files for earlier versions are kept as history.

`VERSION` holds the only version number. After changing it, run `python tools/version.py --write` and rebuild the kernel.

## Licence

Apache License 2.0. See `LICENSE`.

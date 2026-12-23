# SE OpenOS Alpha 3.0 release notes: windows, applications and a Windows app

The desktop now has real windows and programs you can use, and a Windows app starts it all. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

![Desktop](documentation/screenshots/alpha-3.0-desktop.png)

## New

- **Windows.** Move, resize, minimise and close them with a pointer or with the keyboard alone. `Alt+Space` or `F1` opens the launcher.
- **Applications.** Terminal, file manager, text editor, task monitor, settings (colour, clock, pointer speed), message history and a clock.
- **Programs on the disk.** They no longer have to be part of the kernel. New disks come with 19 commands, among them `ls cp mv rm find grep sort edit calc date`, and two small games, `lantern` and `lamps`. A command opened from the launcher gets a terminal.
- **A better shell.** Files with `<`, `>` and `>>`, quotes, `cd`, `&&`, `||`, `$?`, history and scripts.
- **A kit for writing your own programs**, in `sdk/`, with a guide, a template and a list of every system call.
- **On an iPhone or iPad, inside an app.** `SE-OpenOS-3.0.utm.zip` opens in UTM SE, a free emulator from the App Store. iOS is not changed. See `documentation/ON-YOUR-IPHONE.md`. Nobody has tried it on a real device yet.
- **SE OpenOS for Windows.** Double-click `windows/SE-OpenOS.bat`. It checks the PC, starts and stops the system, and makes, checks, backs up and restores disks. It downloads and installs nothing and never talks to a phone.

![The Windows app](documentation/screenshots/alpha-3.0-windows-app.png)

## Changed

- A click or tap on "SE OpenOS" in the status bar opens the launcher.
- Pasted text no longer loses its end when it arrives faster than a program reads it.
- The ten bugs from the independent review of 2.5 are fixed here too. See `documentation/INDEPENDENT-REVIEW-2.5.md`.
- `disk.img` files from 2.5 still work, but they have no programs. To add them: `python tools/sefs.py putdir disk.img kernel/bin /bin`, and the same with `kernel/apps /apps`.

## Test results

| Check | Result |
| --- | --- |
| QEMU scenarios | 89 of 89 passed |
| Self-tests inside the kernel | 154 of 154 passed, with screen, pointer and disk |
| Python tests | 381 passed, 3 skipped because they need Windows. Five more full runs passed on GitHub |
| Planted bugs | All 304 caught: 230 in the kernel and 74 in the commands. On GitHub 302 of 303 were caught. The missed one is caught since its test was made stronger, and one was added later |
| Real Windows, on GitHub | The Windows app and the three launchers opened, worked and closed cleanly; 86 of 86 scenarios and 189 Python tests passed |
| Web demo in Chromium | All checks passed, also offline |
| iPhone demo app, on GitHub | Built, and 17 of 17 interface tests passed, on an Intel Mac |
| Kernel rebuilt from the same source | Byte for byte the same |

Real Windows found three things that no other test had shown. QEMU for Windows does not lock its disk, so the app now does. One test tried to write a terabyte. Another waited for ever. All are fixed.

## Not tested

- The package for iPhone and iPad in the UTM app itself. Only its settings were tested, on a PC.
- The Windows app on an ordinary PC, with other screen sizes, screen readers or virus scanners.
- The iPhone demo app on Apple's ARM Macs. GitHub never had one free.
- Installing anything on a real iPhone, which this project does not do.
- All planted bugs in one run on the very last version. The changes after that run were tested with their own planted bugs.

## Known limits

- **Any program can read and change every file and start every other program.** Permissions are planned for 3.5.
- There is no network and no sound.
- No copy and paste, no undo in the editor, and files over 256 KiB cannot be edited.
- `sort`, `tail` and `edit` hold the text in memory. A file of a few megabytes is refused with a message.
- Arrow keys do not recall earlier lines in the shell at the console. They do in the terminal window.
- Error messages of programs go to the same place as their output, so `> file` catches them too.
- If `cp` or `edit` is killed at the wrong moment, a file called `.new-` and a number stays behind.
- A power cut can lose what was written since a file was last closed.
- Windows screen readers cannot read the Windows app.
- Timer tests can fail on a very busy computer.
- Hardware-only fixes, such as cache handling, cannot be tested in QEMU.

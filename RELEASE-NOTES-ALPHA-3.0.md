# SE OpenOS Alpha 3.0 release notes: windows, applications and a Windows app

The desktop now has real windows and programs you can use, and a Windows app starts it all. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

![Desktop](documentation/screenshots/alpha-3.0-desktop.png)

## New

- **Windows.** Move, resize, minimise and close them with a pointer or with the keyboard alone. `Alt+Space` or `F1` opens the launcher.
- **Applications.** Terminal, file manager, text editor, task monitor, settings (colour, clock, pointer speed), message history and a clock.
- **Programs on the disk.** They no longer have to be part of the kernel. New disks come with 19 commands, among them `ls cp mv rm find grep sort edit calc date`, and two small games, `lantern` and `lamps`. A command opened from the launcher gets a terminal.
- **A better shell.** Files with `<`, `>` and `>>`, quotes, `cd`, `&&`, `||`, `$?`, history and scripts.
- **A kit for writing your own programs**, in `sdk/`, with a guide, a template and a list of every system call.
- **SE OpenOS for Windows.** Double-click `windows/SE-OpenOS.bat`. It checks the PC, starts and stops the system, and makes, checks, backs up and restores disks. It downloads and installs nothing and never talks to a phone.

![The Windows app](documentation/screenshots/alpha-3.0-windows-app.png)

## Changed

- The ten bugs from the independent review of 2.5 are fixed here too. See `documentation/INDEPENDENT-REVIEW-2.5.md`.
- `disk.img` files from 2.5 still work, but they have no programs. To add them: `python tools/sefs.py putdir disk.img kernel/bin /bin`, and the same with `kernel/apps /apps`.

## Test results

@@RESULTS@@

## Not tested

@@UNTESTED@@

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

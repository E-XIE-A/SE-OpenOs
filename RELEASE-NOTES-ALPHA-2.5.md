# SE OpenOS Alpha 2.5 release notes: system services and a first desktop

SE OpenOS now has a desktop, a disk and a command shell. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

![Desktop](documentation/screenshots/alpha-2.5-desktop.png)

## New

- **Desktop.** Console window, live memory graph and process list, with keyboard input. Crash reports appear on the screen too.
- **Files.** An original filesystem, SEFS, that survives power cuts. Commands: `ls`, `cat`, `write`, `rm`, `mkdir`, `df`. `tools/sefs.py` copies files in and out of `disk.img`.
- **Shell.** `run sh` gives pipelines such as `echo hello | upper | wc`, background programs, and Ctrl+C.
- **Service manager.** `run init` starts services and restarts the ones that crash.
- **Pipes, handles and a kernel log.** See `documentation/IPC-AND-SHELL.md`.

## Fixed

A separate AI agent reviewed the Alpha 2.0 kernel and proved six bugs, all fixed here. The worst could leave a program impossible to kill. See `documentation/INDEPENDENT-REVIEW-2.0.md`. One program can also no longer fill the whole process table.

## Test results

| Check | Result |
| --- | --- |
| QEMU scenarios | 58 of 58 passed |
| Tests inside the kernel | 116 of 116 with screen, keyboard and disk attached; 103 of 103 without |
| Planted bugs caught | 163 of 163 |
| Power cut after every disk sector, in QEMU | 1,030 of 1,030 recovered (run on the storage branch before merging) |
| Python suite, including storage and drawing tests with memory checking | 110 passed, 69 subtests passed |
| Virtual lab | 7 of 7 passed |
| Web app in Chromium | All checks passed, including offline |

The planted bugs ran in two halves. One entry was missed because of a wrong test label and was caught once the label was fixed.

## Not tested

- The new `Run-Desktop.bat`, on Windows.
- The iPhone app build. GitHub had no Mac available either time.
- Anything on a real iPhone.

## Known limits

- A power cut can lose what was written since a file was last closed. To replace a file safely, write a new one and rename it.
- Programs are built into the kernel. They cannot yet be started from the disk.
- `cat` in the shell reads only piped or typed input, not files. Use the main console's `cat` for files.
- The desktop is a fixed layout: no mouse, movable windows or settings.
- There are no users, permissions, network or sound.
- Timer tests can fail on a very busy computer.
- The merged code has not had an independent review. The review above covered the 2.0 kernel only.
- Hardware-only fixes, such as cache handling, cannot be tested in QEMU.

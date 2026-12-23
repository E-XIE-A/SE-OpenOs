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

## Fixed after the first 2.5 package, 23 December 2026

- A separate AI agent reviewed the merged code and proved ten bugs, all fixed here. The worst: one busy program could keep the others off the disk, and a crash while printing a crash report never ended. It found no way for a program to reach protected memory. See `documentation/INDEPENDENT-REVIEW-2.5.md`.
- On real Windows, QEMU lost typed characters. The launchers and tests now type at a pace it accepts.

## Test results

| Check | Result |
| --- | --- |
| QEMU scenarios | 62 of 62 passed, after the review |
| Tests inside the kernel | 116 of 116 with screen, keyboard and disk attached; 103 of 103 without |
| Planted bugs caught | 163 of 163 before the review; the 13 from the review were caught too |
| Power cut after every disk sector, in QEMU | 1,030 of 1,030 recovered (run on the storage branch before merging) |
| Python suite, including storage and drawing tests with memory checking | 110 passed, 69 subtests passed |
| Virtual lab | 7 of 7 passed |
| Web app in Chromium | All checks passed, including offline |
| Real Windows, on GitHub | All three launchers, 59 of 59 scenarios and 106 Python tests passed, after the review |
| iPhone demo app, on GitHub | Built and passed 17 of 17 interface tests on an Intel Mac |

The planted bugs ran in two halves. One entry was missed because of a wrong test label and was caught once the label was fixed.

## Not tested

- The iPhone demo app on Apple's ARM Macs. GitHub never had one free.
- Anything on a real iPhone.
- After the review, only 3 of the 163 older planted bugs were run again.

## Known limits

- A power cut can lose what was written since a file was last closed. To replace a file safely, write a new one and rename it.
- Programs are built into the kernel. They cannot yet be started from the disk.
- `cat` in the shell reads only piped or typed input, not files. Use the main console's `cat` for files.
- The desktop is a fixed layout: no mouse, movable windows or settings.
- There are no users, permissions, network or sound.
- Timer tests can fail on a very busy computer.
- Hardware-only fixes, such as cache handling, cannot be tested in QEMU.

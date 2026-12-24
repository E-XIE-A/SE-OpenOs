# SE OpenOS Alpha 4.0 release notes: the virtual laboratory, add-ons and a guide

This release is about trust. A laboratory now starts SE OpenOS on many different virtual computers and breaks things on purpose, to see whether your files survive. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

![The report of the laboratory](documentation/screenshots/alpha-4.0-laboratory.png)

## New

- **The virtual laboratory.** Double-click `windows/Run-Lab.bat`. In about five minutes it starts the system on many computers, keeps each one busy, and breaks something: the disk reports errors, the power goes off, memory runs out, the network loses packets, somebody clicks everywhere. After each test it checks that the system still works and that every saved file is there. A report opens at the end. [How to read it](documentation/VIRTUAL-LAB.md).
- **Add-ons.** Extra programs in `/addons` that you can switch on, off and remove with one command: `addons`. Two small games are included, `lamps` and `lantern`. `tools/addon.py` turns a program of your own into one. [How it works](documentation/ADD-ONS.md).
- **[How to use SE OpenOS](documentation/USER-GUIDE.md)**, for beginners. A test runs every command in it.
- **Speed test.** `bench` in the shell, and `tests/performance.py`, which compares the numbers with the last version.
- **Release check.** `tools/check_release.py` checks a finished release: checksums, contents, papers, stored results, no private keys. With `--build` it also builds the kernel again and compares every byte. Only `--build` and `--boot` start anything from the ZIP.
- **Bugs fixed.** The laboratory found eight, most of them already fixed in 3.5. A review by a separate AI agent found eight more in the new parts of 4.0. The worst: a script on somebody else's disk could run with one click in the launcher. See `documentation/INDEPENDENT-REVIEW-4.0.md`.
- **Less work for your PC.** A processor that SE OpenOS does not use now sleeps. Before, it could keep a whole core of your PC busy.

## If you come from 3.5

Your disks keep working. The app puts the new programs on them before the next start. The two games move from `/bin` to `/addons`.

## Test results

| Check | Result |
| --- | --- |
| QEMU scenarios | 161 of 161 passed |
| Self-tests inside the kernel | 230 of 230 passed, with screen, pointer and disk |
| Python tests | 518 passed, 3 skipped because they need Windows |
| Virtual laboratory, quick run | 35 of 35 cases passed: 54 starts, 165 disk images checked. On GitHub it passed on Linux and on Windows |
| Planted bugs of the new parts | All caught. The full list of more than 500 ran on 3.5 |
| Real Windows, on GitHub | The Windows app and the launchers opened, worked and closed cleanly; 154 of 154 scenarios and 298 Python tests passed. One new test expected something that Python does differently on Windows. It is corrected, and GitHub repeats it |
| Speed | Nothing is much slower than in the first measurement |
| Web demo in Chromium | 50 of 50 checks passed, and 9 of 9 offline |
| Kernel rebuilt from the same source | Byte for byte the same |

## Not tested

- **The laboratory's own kernel parts have not been reviewed by anybody else.** They only start when QEMU is told to (`test=lab-`).
- Long runs of the laboratory on this version. The longest together were about 43 minutes, on 3.5.
- 3 of the 59 faults that are planted to test the laboratory itself: one was missed, and two were noticed for the wrong reason. It was adjusted for all three, but not tried again.
- The laboratory on an ordinary Windows PC. GitHub runs it on Windows.
- The package for iPhone and iPad in the UTM app itself. Only its settings were tested, on a PC.
- Installing anything on a real iPhone, which this project does not do.

## Known limits

- Everything in [the limits of 3.5](RELEASE-NOTES-ALPHA-3.5.md#known-limits) still holds.
- The laboratory finds faults. It cannot prove that there are none, and it says nothing about real hardware.
- The speed test runs in an emulator. Its numbers say as much about your PC as about the system.
- An add-on has to come from the same build, or be signed, like every other program.

# SE OpenOS Alpha 4.0 release notes: the virtual laboratory, add-ons and a guide

This release is about trust. A laboratory now starts SE OpenOS on many different virtual computers and breaks things on purpose, to see whether your files survive. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

@@PICTURE@@

## New

- **The virtual laboratory.** Double-click `windows/Run-Lab.bat`. In about five minutes it starts the system on many computers, keeps each one busy, and breaks something: the disk reports errors, the power goes off, memory runs out, the network loses packets, somebody clicks everywhere. After each test it checks that the system still works and that every saved file is there. A report opens at the end. [How to read it](documentation/VIRTUAL-LAB.md).
- **Add-ons.** Extra programs in `/addons` that you can switch on, off and remove with one command: `addons`. Two small games are included, `lamps` and `lantern`. `tools/addon.py` turns a program of your own into one. [How it works](documentation/ADD-ONS.md).
- **[How to use SE OpenOS](documentation/USER-GUIDE.md)**, for beginners. A test runs every command in it.
- **Speed test.** `bench` in the shell, and `tests/performance.py`, which compares the numbers with the last version.
- **Release check.** `tools/check_release.py` checks a finished release: checksums, contents, papers, stored results, no private keys. With `--build` it also builds the kernel again and compares every byte. Only `--build` and `--boot` start anything from the ZIP.
- **Less work for your PC.** A processor that SE OpenOS does not use now sleeps. Before, it could keep a whole core of your PC busy.

## If you come from 3.5

Your disks keep working. The app puts the new programs on them before the next start. The two games move from `/bin` to `/addons`.

## Test results

@@RESULTS@@

## Not tested

@@UNTESTED@@

## Known limits

- Everything in [the limits of 3.5](RELEASE-NOTES-ALPHA-3.5.md#known-limits) still holds.
- The laboratory finds faults. It cannot prove that there are none, and it says nothing about real hardware.
- The speed test runs in an emulator. Its numbers say as much about your PC as about the system.
- An add-on has to come from the same build, or be signed, like every other program.

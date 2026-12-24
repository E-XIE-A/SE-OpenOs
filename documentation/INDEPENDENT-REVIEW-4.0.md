# Independent review of the new parts of Alpha 4.0

Reviewed: commit `f39cfcf`. Only the parts that are new since 3.5: add-ons, the release check, the speed test, the guide for beginners and the draft of the release notes.

This review was done by a separate AI agent that did not write these parts. **It was not done by a human.** It was a short one, of about 35 minutes, because the release was wanted sooner. Nothing was run on real hardware or on Windows, and no phone was touched.

**Result:** eight bugs were demonstrated and fixed. Two of them are serious: a disk from somebody else could run commands, and the tool that checks a downloaded release started a program from that download.

## Bugs, demonstrated and fixed

Each was shown before its fix and has a test. Numbers 1 and 4 also have planted bugs, `review40:` in `tests/kernel_planted_bugs.py`. The others are in Python programs, where the new test was seen to fail on the old code.

| # | Severity | Problem | Fix |
| --- | --- | --- | --- |
| 1 | High | **A script in `/addons` or `/bin` of somebody else's disk ran with everything a shell may do.** The kernel refuses unknown programs, but a script is only text for the shell. The disk can switch its own add-ons on, so one click in the launcher was enough. In the test, the click overwrote a file. | `sh.c`: scripts in these two folders are refused, like unknown programs. `sh FILE` still runs one on purpose. |
| 2 | High | **`check_release.py` ran `tools/version.py` from the ZIP that it was checking**, and said PASS. A false release could do anything on the PC of whoever checked it. | The tool reads the labels itself. Only `--build` and `--boot` start anything from the ZIP, and it says so. |
| 3 | Medium | **On a disk from 3.5, `addons off lamps` had no effect.** The game was still in `/bin` and started from there. | `new_disk.py`: the two games are moved, as the release notes promise. |
| 4 | Low | **One odd add-on hid all others in `addons`**: a folder called `about`, or a line without an end. | `addons.c` reads only the start of the description, and goes on. |
| 5 | Low | **Something else called `/addons`, such as a file, kept the programs of the system from being renewed.** None of them would have started. | `new_disk.py` leaves it alone and renews the rest. |
| 6 | Low | `addon.py list` printed control codes from the disk in the window of the PC, and one odd folder ended the list. | They are shown as dots. |
| 7 | Low | `check_release.py` accepted two names that are the same on Windows, such as `kernel.elf` and `KERNEL.elf`. An odd results file crashed it. It had no limit for the number of files or the size of a ZIP. | All are reported now. The last line says what was not checked, for example `RELEASE: PASS (not built again, not started)`. |
| 8 | Low | `performance.py --new-baseline` replaced the old numbers even if something had not been measured. | Only a complete measurement is stored. |

## A test that failed before this review

`tools-full-disk` failed on `f39cfcf`. The larger reserve of the kernel (160 KiB, from the 3.5 review) and the new programs together left no room on its small disk. The filler file is smaller now. The test checks the same things as before.

## Statements in the guide and the release notes

The commands in the guide are run by a test. The names of buttons and pages, keys, folders and messages were compared with the code.

| Statement | What was found |
| --- | --- |
| "A changed or unsigned add-on does not run" | Not true for scripts. True since number 1 |
| "The two games move from `/bin`" | Not true. True since number 3 |
| "`ping example.org` tests the connection" | Doubtful: QEMU cannot always pass a ping on, probably never on Windows. This is from knowledge of QEMU, not from a test. The guide now uses `ping 10.0.2.2` |
| "`fetch` shows a page as text" | It shows the source of the page. Corrected |
| The release check shows "that building it again gives the same bytes" | Only with `--build`. Corrected |
| "A processor that SE OpenOS does not use now sleeps" | **Not confirmed.** Nothing about it changed on this branch. It may come with the laboratory |
| The link to `VIRTUAL-LAB.md` | The file is not on this branch yet |

## Checked and found sound

- **Names from a hostile disk.** `;rm -r home`, `../home`, zero bytes and noise in the list of add-ons do nothing. The terminal types only plain names. An add-on cannot take the place of a command of the system. The kernel's console shows control codes as dots.
- **ZIP files** that leave their folder, hold links or are too large when unpacked are refused before anything is unpacked.
- **`bench`** was read for endless loops; none was found. Its numbers are what their names say. "Download" and "upload" include about 0.02 of 0.2 seconds in which the test program types. Stopped halfway, `bench` leaves `/home/.bench`; the next run removes it.
- **A program file cannot be changed between its check and its start.** By reading: the file is copied once while the disk is locked, and everything after that uses the copy. There is still no test for it.

## `tools/sefs.py`

Its 73 conditions were taken out one at a time, and a quick selection of tests was run. 44 were noticed and 29 were not. Two of the 29 keep half a journal, left by a power cut, from being written over a user's disk. They have a test now. The other 27 were only looked at briefly. Most of them choose a message or refuse a file that is not a disk.

## Known, not fixed

- A very long list of add-ons can push the commands in `/bin` out of the launcher, which shows 80 entries. The programs of the system come first and stay.
- Two runs of `bench` at the same time disturb each other, because they use the same file.
- The release check cannot tell who made a release. Its own text says so.

## What was run at the end

| Test | Result |
| --- | --- |
| 47 of the 161 scenarios: commands, windows, shell, permissions, self-tests | 47 of 47 passed |
| The 3 planted bugs of this review | 3 of 3 caught |
| 9 of the Python test files: the changed tools, the app, the commands, permissions, project rules | 387 passed, 3 skipped |

The first Python run had two failures. Both were mistakes of this review: `addons` no longer reported a disk error, and the release check disturbed a test that ran after it. Both are fixed. The add-on, command and permission scenarios and the self-tests were then repeated and passed.

**The other 114 scenarios and all other planted bugs were not run.**

## Not looked at

- **The virtual laboratory**, including the question whether its kernel part can be reached in a normal start.
- The five checks in `perm_audit.c` from the 3.5 review, against the longer audit scenarios.
- Windows, real hardware and the UTM app.

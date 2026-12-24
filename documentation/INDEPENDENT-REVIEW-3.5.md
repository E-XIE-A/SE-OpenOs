# Independent review of Alpha 3.5

Reviewed: commit `ad54a0f`, everything that is new since 2.5: permissions, signing and the audit log, the network, windows and applications, the user library, the shell and the commands, and the Windows app.

This review was done by a separate AI agent that did not write the code. **It was not done by a human.** It read the code, then tried to break it in QEMU. Nothing here was run on real hardware, and no phone was touched.

**Result:** no way was found for a program to get a right that nobody gave it, to leave its own memory, or to pass off a forged program as signed. Nine bugs, two untrue claims and five test weaknesses were demonstrated and fixed.

## Bugs, demonstrated and fixed

Each one was shown on the code before its fix. Numbers 1 to 5, 7 and 8 have a regression test and an entry starting with `review35:` in `tests/kernel_planted_bugs.py`. Numbers 6 and 9 have a test in `tests/test_app.py` and `tests/test_sdk.py`.

| # | Severity | Problem | Evidence before the fix | Fix |
| --- | --- | --- | --- | --- |
| 1 | High | **The network could turn itself off for good under load.** The network thread used the send queue with interrupts on, so a program that sent at that moment used it too. | With a thread switch forced at that place, which can happen there at any time, the kernel reported "the device broke the protocol, network turned off". | `net_dev.c`: the queue is only used with interrupts masked. The kernel stops with a message if that is ever forgotten. |
| 2 | High | **A full disk stopped the audit log, and `audit verify` still called it "complete and unchanged".** Any program with a right to write could fill the disk. | The log on the disk ended at record 415 while 696 had been written. The console could not write files either. | `perm.h`: 160 KiB stay reserved, not 64. `perm_audit.c`: `audit verify` says when the log on the disk has stopped. |
| 3 | Medium | **`fetch` wrote past a buffer** when the web address was long. | A server in the test received 302 bytes from a buffer of 256. | `fetch.c`: the buffer fits every line that can be typed. |
| 4 | Medium | **Tab in a full file hung the editor for ever**, and unsaved work was lost. | A file of 256 KiB. | `app_editor.c` |
| 5 | Low | **The file manager forgot the 13th program it started.** It stayed in the process table until the file manager was closed. | It was still listed as finished. | `applib.c`: room for 16. |
| 6 | Low | **The Windows app and the test runner could start a `qemu-system-aarch64` from the current folder.** On Windows, Python looks there first. | Shown on Linux with a search path that begins with the current folder. On Windows, known from the source of Python's own function. | `checks.py`, `run_kernel_qemu.py`: only full paths from the search path count. |
| 7 | Medium | **A disk error while saving `> file` went unnoticed.** The file is saved when the program that wrote it ends, and nobody was told. | `echo hello > /dst && echo COPIED` printed COPIED, and the file was empty. | `sh.c`: the shell looks at the file afterwards, prints the error and returns status 1. |
| 8 | Low | **A program could answer the system's own DHCP question** by sending to `127.0.0.1`. It would have chosen the address, router and name server for everybody. It had to guess a 32-bit number first. | Shown in the host test, which knows the number. | `net_udp.c`: DHCP answers are never taken from this machine itself. |
| 9 | Low | **`sdk/build.py` could start a `clang` from the current folder**, like number 6. People build examples in the folder they came in. | Shown on Linux in the same way. | `sdk/build.py` |

## Can a failed `close` hide a damaged copy?

The coordinator asked this about `cp`, because `copy_file()` ignores the result of `close`. For each number n, QEMU made the n-th disk request fail, and the disk was then compared with what the user had been told.

| Command | Moments with an error | Said "done" although it was not |
| --- | --- | --- |
| `cp` | 41 | 0 |
| `mv` | 6 | 0 |
| `edit` | 24 | 0 |
| Editor window | 29 flushes | 0 |
| `cat a > b`, `echo x > b` | 53 after the fix | 0. Before the fix it happened at 1 of 5 flushes, and at 3 of 13 writes of `echo`. This is number 7 |

`cp`, `mv` and both editors rename the new file as their last step. After a failed save the disk stays off, so the rename fails and is reported. `fetch` has no option to write a file. It uses `>` and is covered by number 7.

## Claims that were not true, corrected

| Claim | What happens |
| --- | --- |
| A refresh of an old disk leaves the user's own programs alone. | One with the name of a system program, like `/bin/calc`, is replaced. |
| The longest web address `fetch` takes. | It depends on where it is typed. The document now says so. |

## Test weaknesses, demonstrated and fixed

Single checks (`if … return`) were taken out of the code, one at a time, to see whether any test notices. This was done for 55 checks in the packet code, 30 in the rest of the kernel, and the 41 conditions in the app's disk code.

| Problem | Fix |
| --- | --- |
| **The test for strong random numbers could not fail.** It accepted "refused" and "given" alike, though two documents promise a refusal without an entropy device. | The self-test now expects the one right answer. |
| **No test noticed if the app replaced an existing disk without asking**, or kept a copy that the drive had not stored correctly. The code was right. | Two new tests. |
| No test noticed if a program could lend the console to a program that does not exist. Without that check the kernel crashes. | New step in the shell self-test. |
| No host test noticed a DHCP option cut off at the end of a packet, or a TCP call that opened without a proper answer. | New exact cases. |
| No host test noticed answers to pings for everybody, or frames for other machines. | New exact cases. |

The first version of the last one was too weak, and its planted bugs showed it.

All patterns in the lists of planted bugs still match. Six match more than once, and in all six the first match is the intended line.

## What was run at the end

On commit `dff582b`, which contains `alpha-3.5` up to `e844e9e`:

| Test | Result |
| --- | --- |
| All scenarios: `python3 tests/run_kernel_qemu.py` | 155 of 155 passed |
| The 16 planted bugs of this review | 16 of 16 caught |
| `python3 -m pytest -q` | 422 passed, 3 skipped, and 69 subtests |

After merging the last small test change (`204c71b`), the self-tests with and without a disk and the permission scenarios were run once more: all passed. The other planted bugs, more than 450, were not run here. They were only checked for whether the code they change still exists.

The cryptography was also compared with OpenSSL and with Python's own integers, twice with different random numbers. There was no unexpected difference:

- 120,000 field calculations with values at the edges, and 20,021 reductions.
- SHA-256 and SHA-512 for every length up to 1,099 bytes, and up to 16 MiB. 3,000 ChaCha20 blocks.
- 3,001 signatures, half of them damaged by one bit, one for a message of 5 MB.
- 3,512 odd signatures: too large numbers, mixed and small-order keys. The kernel accepted none that OpenSSL refuses. It refuses all keys of small order, some of which OpenSSL accepts. This is intended.

## Suspected or known, not fixed

- **"The bytes that are checked are the bytes that run"** is true by design: the file is copied once and only the copy is used. No test changes a file at that moment. The self-review called it tested and now says that it is not.
- **"607 power cuts"** for the audit log was a single run. The project has no command to repeat it. The 26 cuts of every test run were repeated.
- **Some checks were only tried against part of the tests.** Without them the full self-test still passes, and the longer audit scenarios were not tried: four for damaged audit files, and one that keeps the limits of one family apart when another ends (`perm_audit.c`, `perm_audit_tree_ended`). They look right.
- **A file handed over by the shell uses the disk limit of whoever opened it.** So a signed program that writes to its output can make the disk fuller than its own limit allows.
- **A network with only two addresses (mask /31) is accepted**, but the other machine cannot be reached.
- **Refreshing a disk makes no backup first.** It writes a whole new file and then swaps, so an interruption is safe.
- **A family of four programs can open all 15 windows.** Then the launcher cannot open until one is closed. Windows can always be closed with the keyboard.
- **A background command (`&`) with `>`** still reports no disk error. The next command that uses the disk does.

## Not looked at

- Real hardware, a real Windows computer, real networks, and the UTM app.
- The web pages, `simulator.py`, `native-ios` and the virtual device lab.
- The changes that came with `e844e9e` (window fixes, device pages). They were merged and tested, not reviewed.
- `tools/make_font.py` and `tools/version.py`.
- The Windows `.bat` files were not run, and only two of them were read. Windows' command line also looks in the current folder first.
- Attacks through timing or speculative execution.

## For 4.0

- Take out the remaining single checks in the same way: programs from the disk, windows, network calls and `tools/sefs.py`.
- A test that changes a file between its check and its start.
- A command that repeats the power cuts of the audit log.

## Checked and found sound

By reading, and by tests where the text above says so:

- **Permissions:** every system call has a rule. Children, passed handles, renamed and replaced files, full tables, a parent that ends, limits near their largest values.
- **Signatures:** the footer, the manifest, wrong and extra bytes, the key check.
- **Programs from the disk:** `elf.c` and `app_load.c` with short, too large and damaged files.
- **Network:** every length and position from a packet in Ethernet, ARP, IP, ICMP, UDP, TCP, DHCP and DNS. Sequence numbers that wrap, timers, closing.
- **Windows:** sizes, coordinates, memory limits, programs that end while they draw.
- **The shell's parser and quoting, and the shared code of the commands.**
- **The Windows app's disks:** nothing is written before the new file is complete, read back and checked.

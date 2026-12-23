# Independent review of the Alpha 2.5 kernel

Reviewed: commit `2bbb117` (the merged 2.5 kernel: pipes, jobs, shell, disk, files, screen and keyboard).

This review was done by a separate AI agent that did not write the kernel. **It was not done by a human.** It read the code added since 2.0, then tried to break it in QEMU. Nothing here was run on real hardware.

**Result:** no way was found for a program to read or change kernel memory or another program's memory. Ten kernel and shell bugs and three test weaknesses were demonstrated and fixed. Most of the bugs were where separately written parts meet.

## Bugs, demonstrated and fixed

Each one was shown on the code before its fix. Each fix has a regression test and an entry starting with `review:` in `tests/kernel_planted_bugs.py`. The entry for number 3 is called `open empties the file, then finds no free handle`.

| # | Severity | Problem | Evidence before the fix | Fix |
| --- | --- | --- | --- | --- |
| 1 | High | **One program could keep everyone else away from the disk.** It took the storage lock back before a waiting program could run. | One wait lasted 225 ticks (2.25 s). Another run got no further than this test in 90 s. With the fix taken out again, the busy program went first up to 2,196 times during one wait. With the fix: 0 times. | `file.c`: giving up the lock lets a waiting program run first. |
| 2 | High | **A fault while printing a panic looped for ever** instead of powering off. The 2.0 review had suspected this. | With the serial port removed before a panic, QEMU was still running after 90 s. With the fix it ends in under a second. | `lib.c`: a fourth panic in a row powers off without printing. |
| 3 | High | **A failed `open` could destroy a file.** With no free handle, opening with "truncate" returned an error but had already emptied the file. | New step in the `limits` file test. | `file.c`: looks for a free handle first. |
| 4 | Medium | **`close` did not report that the disk had failed** while it was saving the file. | With an injected disk error, the program saw no error. | `handle.c`: returns `E_IO`. The handle is still closed. |
| 5 | Medium | **`cat` at the kernel console lost typing.** It read the serial port itself, in competition with the input thread. | Ctrl+C did not stop `cat` in 3 of 3 runs. A command typed meanwhile was damaged in 2 of 3. | `input.c`, `filecmd.c`: only the input thread reads the port. |
| 6 | Medium | **The end of a long line could run as a second command.** This happened if a program was stopped while you were typing a line for it. | New input self-test. | `input.c`: the rest of the line is dropped. |
| 7 | Medium | **`write FILE` without text overwrote the end marker of the file name.** The kernel then read and printed whatever followed in memory. | It printed part of an earlier command. | `filecmd.c`: the text is no longer changed. An empty line is written. |
| 8 | Low | **One family of programs could use up every open file**, so the console could not open any. | New file self-test. | `file.c`: two of the 64 places are kept for the console. |
| 9 | Low | **Ctrl+\\ did not work on the screen's keyboard.** It is the only key that stops a program that ignores Ctrl+C. | New step in the keyboard self-test. | `kbd.c` |
| 10 | Low | **The shell forgot its 11th background program.** When that ended, it held a process slot until the shell closed. | New shell self-test. | `sh.c`: room for 16. |

The same code as in number 3 also left a new, empty file behind when "create" failed. That half was found by reading. The new test checks that it no longer happens.

## Test weaknesses, demonstrated and fixed

| Problem | Evidence | Fix |
| --- | --- | --- |
| `kernel_planted_bugs.py fs.c` tested nothing, although its instructions offer file names. | It reported "missed 0 of 0" and success. | File names work. No match is now an error. |
| The planted-bug script checked the unchanged kernel only against the usual tests, not the disk, screen or host tests. A broken disk test made every disk bug look caught. | With one disk scenario broken on purpose, a "bug" that changed nothing was reported as caught. | The unchanged kernel must now pass every test the chosen bugs rely on. |
| The test with three programs sharing the disk never checked that all three made progress, so it could not see bug 1. | It passed on the old kernel. | A new test counts how often a busy program goes first. |

Two of the new tests were too weak at first, and their planted bugs showed it. The test for bug 1 measured time, which depends on the computer. It now counts turns. The test for bug 5 typed one command during `cat`. It now types 25, and caught the planted bug in 6 of 6 extra runs.

Changes to the test tools:

- Shell prompts printed by a self-test are no longer taken for a prompt that waits for typing.
- A self-test with a screen now gets the same 90 seconds as the others, not 20.
- `LIMIT=90` gives the planted-bug script more time on a busy computer.

## New stress test

Programs do random mixtures of file, pipe, start and kill operations and are stopped at varying moments. Afterwards nothing may be running, open or locked. The normal self-test does 8 rounds. One long run of 3,000 rounds found no further bug and left a clean disk. It was made before the fix for number 4. A planted bug that no earlier test notices shows that this test works.

## What was run at the end

| Test | Result |
| --- | --- |
| `bash kernel/run-qemu-test.sh` | 62 of 62 scenarios passed |
| `python3 -m pytest -q` | 110 passed, and 69 subtests |
| The 13 planted bugs that belong to this review | 13 of 13 caught |

An earlier full run had two failures. Both came from the first two test tool problems listed above, not from the kernel.

Of the 162 other planted bugs, three were run: one that relies on the disk, one on the screen and one on the host tests. All three were caught. **The remaining 159 were not run again.** They were only checked for whether the code they change still exists.

## Suspected, not demonstrated

- **A panic at the exact moment the screen thread takes a key** could make the panic screen distrust the keyboard. The serial port would still work. The window is a few instructions.
- **Process numbers used again after two billion starts** could disturb the pipe count or the job of a long-lived program.
- **A failed start with files or pipes as its handles** looks correct, but no test makes memory run out at that point.

## Open concerns

These were found by reading, except the last.

- **`init` counts a full process table as a failure of the service.** Five in a row and the service is given up for good.
- **Programs can still use up the 62 open files for each other.** Only the console is protected.
- **There is no call to save a file without closing it.** Until then a power cut can lose what was written.
- **Long pauses with interrupts off remain** while printing up to 512 bytes. They were not measured.
- **The clock test can fail on a very busy computer.** This happened twice during this review.

## Checked and found sound

By reading, and by the stress test where it applies:

- **Lock order.** Nothing waits for the storage lock while holding another lock. Printing never takes it.
- **Kills.** A program is stopped only on its way back to user mode, so it never dies holding the lock.
- **Screen thread.** It copies process and thread data with interrupts off, or reads single values. Names are never freed.
- **Devices.** Buffer numbers, lengths and counts from the disk, keyboard and `fw_cfg` are checked before use.
- **Journal.** The order of writes and flushes is right, including reuse of freed blocks. The existing host tests cut the power after every sector and fail every request. They passed.
- **System calls.** No integer overflow was found in the new ones.

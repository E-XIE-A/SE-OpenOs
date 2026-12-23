# Independent review of the Alpha 2.5 kernel

Reviewed: commit `2bbb117` (the merged 2.5 kernel: pipes, jobs, shell, disk, files, screen and keyboard).

This review was done by a separate AI agent that did not write the kernel. **It was not done by a human.** It read the code added since 2.0, then tried to break it in QEMU. Nothing here was run on real hardware.

**Result:** no way was found for a program to read or change kernel memory or another program's memory. Ten kernel and shell bugs and three test weaknesses were demonstrated and fixed. Most of the bugs were where separately written parts meet.

## Bugs, demonstrated and fixed

Each one was shown on the old code first. Each fix has a regression test and an entry starting with `review:` in `tests/kernel_planted_bugs.py`, except number 3, whose entry is `open empties the file, then finds no free handle`.

| # | Severity | Problem | Evidence on the old kernel | Fix |
| --- | --- | --- | --- | --- |
| 1 | High | **One program could keep everyone else away from the disk.** It took the storage lock back before a waiting program could run. | With one busy program, one wait lasted 225 ticks (2.25 s). In another run the test never finished in its 90 s. Fixed: 0 ticks. | `file.c`: giving up the lock lets a waiting program run first. |
| 2 | High | **A fault while printing a panic looped for ever** instead of powering off. The 2.0 review had suspected this. | With the serial port removed before a panic, QEMU was still running after 90 s. Fixed: it ends in under a second. | `lib.c`: after three panics it powers off without printing. |
| 3 | High | **A failed `open` could destroy a file.** With no free handle, opening with "truncate" returned an error but had already emptied the file. With "create" it left a new file behind. | New step in the `limits` file test. | `file.c`: looks for a free handle first. |
| 4 | Medium | **`close` reported success when the disk failed** while saving the file. | With an injected disk error, `close` returned 0. | `handle.c`: returns `E_IO`. The handle is still closed. |
| 5 | Medium | **`cat` at the kernel console lost typing.** It read the serial port itself, in competition with the input thread. Typed characters disappeared, and Ctrl+C often did nothing. | Failed in 3 of 3 runs. Fixed: passed in 3 of 3. | `input.c`, `filecmd.c`: only the input thread reads the port. |
| 6 | Medium | **The end of a long line could run as a second command.** This happened if a program was stopped while you were typing a line for it. | New input self-test. | `input.c`: the rest of the line is dropped. |
| 7 | Medium | **`write FILE` without text overwrote the end marker of the file name.** The kernel then read and printed whatever followed in memory. | It printed part of an earlier command. | `filecmd.c`: the text is no longer changed. An empty line is written. |
| 8 | Low | **One family of programs could use up every open file**, so the console could not open any. | New file self-test. | `file.c`: two of the 64 places are kept for the console. |
| 9 | Low | **Ctrl+\\ did not work on the screen's keyboard.** It is the only key that stops a program that ignores Ctrl+C. | New step in the keyboard self-test. | `kbd.c` |
| 10 | Low | **The shell forgot its 11th background program.** When that ended, it held a process slot until the shell closed. | New shell self-test. | `sh.c`: room for 16. |

## Test weaknesses, demonstrated and fixed

| Problem | Evidence | Fix |
| --- | --- | --- |
| `kernel_planted_bugs.py fs.c` tested nothing, although its instructions offer file names. | It reported "missed 0 of 0" and success. | File names work. No match is now an error. |
| The planted-bug script checked the unchanged kernel only against the usual tests, not the disk, screen or host tests. A broken disk test made every disk bug look caught. | With one disk scenario broken on purpose, a "bug" that changed nothing was reported as caught. | The unchanged kernel must now pass every test the chosen bugs rely on. |
| The test with three programs sharing the disk never checked that all three made progress, so it could not see bug 1. | It passed on the old kernel. | New test that measures the wait. |

Two changes to the test runner were needed. Shell prompts printed by a self-test are no longer taken for a prompt that waits for typing. Self-tests with a screen now get the same 90 seconds as the others, not 20.

## New stress test

Programs now do random mixtures of file, pipe, start and kill operations and are stopped at varying moments. Afterwards nothing may be running, open or locked, and the disk must be clean. A long run of 3,000 rounds found no further bug. The normal self-test does 8 rounds.

## Suspected, not demonstrated

- **A panic at the exact moment the screen thread takes a key** could make the panic screen distrust the keyboard. The serial port would still work. The window is a few instructions.
- **Process numbers used again after two billion starts** could disturb the pipe count or the job of a long-lived program.
- **A failed start with files or pipes as its handles** looks correct, but no test makes memory run out at that point.

## Open concerns

- **`init` counts a full process table as a failure of the service.** Five in a row and the service is given up for good.
- **Programs that share the disk can still exhaust the 62 open files for each other.** Only the console is protected.
- **There is no call to save a file without closing it.** Until then a power cut can lose what was written.
- **Long pauses with interrupts off remain** while printing up to 512 bytes. They were not measured.
- **The clock tests can fail on a very busy computer.** This happened during this review.

## Checked and found sound

By reading, and by the stress test where it applies:

- **Lock order.** Nothing waits for the storage lock with interrupts off or while holding another lock. Printing never takes it.
- **Kills.** A program is stopped only on its way back to user mode, so it never dies holding the lock.
- **Screen thread.** It copies process and thread data with interrupts off, or reads single values. Names are never freed.
- **Devices.** Buffer numbers, lengths and counts from the disk, keyboard and `fw_cfg` are checked before use.
- **Journal.** The order of writes and flushes is right, including reuse of freed blocks. The existing tests cut the power after every sector and fail every request.
- **System calls.** No integer overflow was found in the new ones.

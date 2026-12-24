# Independent review of Alpha 3.5

Reviewed: commit `ad54a0f`, everything that is new since 2.5: permissions, signing and the audit log, the network, windows and applications, the user library, the shell and the commands, and the Windows app.

This review was done by a separate AI agent that did not write the code. **It was not done by a human.** It read the code, then tried to break it in QEMU. Nothing here was run on real hardware, and no test left the emulator.

**Result:** no way was found for a program to get a right that nobody gave it, to leave its own memory, or to pass off a forged program as signed. Six bugs were demonstrated and fixed.

## Bugs, demonstrated and fixed

Each one was shown on the code before its fix. Numbers 1 to 5 each have a regression test and an entry starting with `review35:` in `tests/kernel_planted_bugs.py`. Number 6 has a test in `tests/test_app.py`.

| # | Severity | Problem | Evidence before the fix | Fix |
| --- | --- | --- | --- | --- |
| 1 | High | **The network could turn itself off for good under load.** The network thread used the send queue with interrupts on, so a program that sent at that moment used it too. | With a thread switch forced at that place, which can happen there at any time, the kernel reported "the device broke the protocol, network turned off". | `net_dev.c`: the queue is only used with interrupts masked. The kernel now stops with a message if that is ever forgotten. |
| 2 | High | **A full disk stopped the audit log, and `audit verify` still called it "complete and unchanged".** Any program with a right to write could fill the disk. | The log on the disk ended at record 415 while 696 had been written. The console could not write files either. | `perm.h`: 160 KiB stay reserved, not 64. `perm_audit.c`: `audit verify` says when the log on the disk has stopped. |
| 3 | Medium | **`fetch` wrote past a buffer** when the web address was long. | A server in the test received 302 bytes from a buffer of 256. | `fetch.c`: the buffer fits every line that can be typed. |
| 4 | Medium | **Tab in a full file hung the editor for ever**, and unsaved work was lost. | A file of 256 KiB. | `app_editor.c` |
| 5 | Low | **The file manager forgot the 13th program it started.** It stayed in the process table until the file manager was closed. | It was still listed as finished. | `applib.c`: room for 16. |
| 6 | Low | **The Windows app and the test runner could start a `qemu-system-aarch64` from the current folder.** On Windows, Python looks there first. | Shown on Linux with a search path that begins with the current folder. On Windows, known from the source of Python's own function. | `checks.py`, `run_kernel_qemu.py`: only full paths from the search path count. |

## Claims that were not true, corrected

| Claim | What happens |
| --- | --- |
| A refresh of an old disk leaves the user's own programs alone. | One with the name of a system program, like `/bin/calc`, is replaced. |
| The longest web address `fetch` takes. | It depends on where it is typed. The document now says so. |

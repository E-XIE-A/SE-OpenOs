# SE OpenOS Alpha 2.0 release notes: memory and processes

The kernel now runs separate programs that cannot harm it or each other. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

## New

- **Processes.** Up to 16 at once, each with private memory. A faulting program is stopped and the kernel carries on.
- **System calls.** 12 calls to print, sleep, start and stop programs, and manage memory.
- **Limits and accounting.** Each process is limited to 4 MiB. The kernel tracks its memory, CPU time and system calls.
- **Program loader.** Every program file is checked in full before it is loaded.
- **Console commands.** `programs`, `run`, `ps`, `kill`, and Ctrl+C.
- **Four programs.** `hello`, `counter`, `spin` and `probe` (the attack tester).
- **Licence.** Apache License 2.0.

## Changed

- The kernel moved to high memory addresses, leaving the low half for programs.
- Waiting threads now sleep until woken, where they used to check every tick.
- CPU problems found before startup are now reported from assembly code.

## Test results

| Check | Result |
| --- | --- |
| Tests inside the kernel | 50 of 50 passed; 49 on one core, where the second-CPU test is skipped |
| Hostile programs stopped, each for the expected reason | 23 of 23 |
| Random system calls from a program | 20,000, with no harm to the kernel |
| QEMU scenarios | 14 of 14 passed |
| Repeat boots under CPU load | 40 of 40 passed |
| Planted kernel bugs caught | 41 of 41 |
| Corrupted program files | 200,000, with no memory errors and nothing unsafe accepted |
| Corrupted device trees | 300,000, with no memory errors |
| Python suite | 99 passed, 69 subtests passed |
| Virtual lab | 7 of 7 passed |
| Web app in Chromium | 54 of 54, plus 9 of 9 offline checks |

**Not run:** the Windows `.bat` files, GitHub Actions, the Xcode build, the Swift calculator test, and anything on a real iPhone.

## Build

Linux or WSL: `bash kernel/install-qemu-deps-ubuntu.sh`, then `bash kernel/run-qemu-test.sh`. Built here with Clang 18.1.3 and tested on QEMU 8.2.2.

# Independent review of the Alpha 2.0 kernel

Reviewed: commit `e0c83cb` (Alpha 2.0 plus the new handle table).

This review was done by a separate AI agent that did not write the kernel. **It was not done by a human.** It read every kernel source file and the kernel tests, then tried to break the kernel in QEMU. Nothing here was run on real hardware.

**Result:** no way was found for a program to read or change kernel memory or another program's memory. Six kernel bugs and four test weaknesses were demonstrated and fixed.

## Kernel bugs, demonstrated and fixed

Each fix has a regression test and a matching entry in `tests/kernel_planted_bugs.py`.

| # | Severity | Problem | Evidence on the old kernel | Fix |
| --- | --- | --- | --- | --- |
| 1 | High | **A process could become impossible to kill.** If the kill arrived after a program called `sleep` but before it was asleep, the program slept anyway. Later kills were ignored, and anyone waiting for it could wait forever. | With exact timing in QEMU, 3 of 401 tries hung. A second kill did nothing. The same experiment on the fixed kernel: 0 of 600. | `sched.c`: a thread that has been killed never sleeps again. |
| 2 | Medium | **One program could take most of the CPU** by giving up its turn just before each clock tick. The other program was then stopped by that tick. | With exact timing: 540 ms against 59 ms. Fixed: 240 ms against 359 ms. | `sched.c`: a thread that started less than half a tick ago is not stopped by the next tick. |
| 3 | Medium | **Released memory was not fully given back to the program.** Every `map` used new addresses and, in time, new page tables, even after `unmap` or a refused `map`. | `map` failed for good after 246,785 map and unmap pairs, or after 1,906 refused maps. | `proc.c`: addresses at the end of the heap are reused. See the limit below. |
| 4 | Low | **Programs could use the CPU's debug channel**, which should be privileged. | A program read `MDCCSR_EL0` and wrote `DBGDTRTX_EL0` without being stopped. | `entry.S`: access now stops the program. |
| 5 | Low | **Process numbers went negative after 2,147,483,647 starts.** The program started but its number looked like an error, so nobody could wait for it. | Shown by starting the counter near the limit. | `proc.c`: numbers start again from 1 and skip any still in use. |
| 6 | Low | **The console `selftest` command reported false failures** if a program was running. | 3 false failures with `spin` in the background. | `console.c`: it now asks you to stop programs first. |

## Test weaknesses, demonstrated and fixed

| Problem | Evidence | Fix |
| --- | --- | --- |
| The planted-bug script never checked that the unchanged kernel passes. A slow machine or a broken tree made every planted bug look caught. | A "bug" that changed nothing, with a 1-second limit, was reported as caught. | The script now tests the unchanged kernel first and stops if that fails. |
| The test that a child cannot touch its siblings had no living sibling to try. | A kernel that let siblings kill each other passed. | A sibling is now kept alive during the test. |
| Closing handles, and children inheriting them, had no test. | A kernel where `close` did nothing passed. So did one where children ignored closed handles. | New `handles` test. |
| Cleaning of program output had no test. | A kernel that printed raw terminal codes passed. | New `escape` test. |

A new scenario, `selftest-exact-timing`, ties time to the number of instructions run. It shows timing bugs that normal QEMU hides.

## Hardware-only fixes, not demonstrated

QEMU cannot show these. The architecture rules are clear and the changes are small, but they are **untested on hardware**.

- **Stale cache lines at boot.** Early memory writes bypass the caches. Old cache contents could have hidden them. The lines are now dropped before the caches go on.
- **Unknown control bits at boot.** Alignment checks, write-means-no-execute and byte order were left at whatever value the CPU started with. They are now set.
- **Performance counters.** User access is now switched off explicitly, if the CPU has counters.
- **Stack alignment.** The first stack pointer for a new program was aligned only because of how the compiler happened to lay out memory. Alignment is now guaranteed.
- **Leftover code.** The zeroed end of a code page was not pushed out to instruction memory, so old code might have been runnable there. The whole page is now covered.

## Open concerns

- **`read` has no real test.** No handle supports reading yet. A kernel that skipped the check on the `read` buffer still passed every test. Whoever adds the first readable handle must test bad and read-only buffers.
- **Blocking code must check for a kill itself.** Only `sleep` is protected automatically. Code that calls `thread_block` must check the kill flag with interrupts masked, before and after blocking.
- **Heap addresses are reused only at the end of the heap.** A program that releases its oldest memory first can still use up its own addresses. It harms only itself.
- **Long pauses with interrupts off.** Console output holds interrupts off for up to 512 bytes at a time. By calculation that is about 44 ms on a real 115200-baud port. Not measured.
- **A hardware memory error (SError) while a program runs stops the whole kernel.** No way for a program to cause one was found.
- **The timer tests can fail on a very busy computer.** This happened when several copies ran at once.
- **A fault inside the panic message itself could loop** instead of powering off. Found by reading only.

## Checking the old review

`SECURITY-REVIEW-ALPHA-2.0.md` is mostly accurate. These claims are wrong or too strong:

| Claim | Finding |
| --- | --- |
| "Programs cannot reach ... privileged instructions" | Wrong for the debug channel (bug 4). |
| Only children can be stopped or waited for, "tried on every other pid" | The rule was right, but the test only met one living process: the parent. |
| "13 kinds of bad pointer tried" | The test has 12, and none of them covers `read`. |
| "Nothing leaks when a program ends" | True for programs that end. Bug 1 could leave one that never ends. |
| 20,000 random system calls do no harm | True, but weak. `write` and `sleep` are skipped, and `spawn`, `info`, `read` and `close` always get arguments that are refused. |

These were checked and hold up:

- Every trap path restores all registers from the program's own saved copy. No kernel values leak.
- Page and handle counts balance, including when a start fails after handles are inherited. Handles were counted in a temporary build.
- A stack overflow that happens as an interrupt arrives is reported correctly. This was tried in a temporary build.
- The program file parser survived 200,000 corrupted files, and the device tree parser 300,000, with memory checking on.
- Address tags, page-table changes and memory flushes follow the architecture rules, by reading.

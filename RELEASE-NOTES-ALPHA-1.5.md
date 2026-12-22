# SE OpenOS Alpha 1.5 release notes: kernel foundations

Alpha 1.5 turns the boot stub into a small working kernel. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

## New in the kernel

- Fault reports with the cause, address, registers and call trace. Stack overflows name the thread.
- Physical page allocator that rejects double frees and bad addresses.
- Virtual memory with 16 KiB pages. Code is read-only and data cannot be executed.
- 100 Hz timer and interrupt controller.
- Preemptive threads, each with a stack guard page.
- Serial console. Type `help`.
- Clean power off, so tests finish instead of timing out.

## Fixed since Alpha 1.2

- The QEMU boot test failed before the kernel started, because the kernel overlapped the device tree. The kernel now loads at `0x40200000`.
- Five different version numbers. `VERSION` is now the only source, and a test checks every label.
- Virtual lab: `cat toString` exposed JavaScript, `/proc/meminfo` disagreed with `free`, and boot skipped recovery cleanup.
- `Run-Release-Validation.bat` hid Python test failures.
- The offline web app test opened an address where offline caching is switched off, so it could never finish.
- One kernel test needed a `python3` command that Windows often lacks.

## Changed

- QEMU now uses `cortex-a76`, because `cortex-a53` has no 16 KiB page support.
- Four tests that only searched the old source text were removed. Tests that run the kernel replace them.
- GitHub Actions now runs the virtual lab tests and every kernel scenario.

## Test results

| Check | Result |
| --- | --- |
| Tests inside the kernel | 29 of 29 passed (512 MB and 2 GB); 28 on one core, where the second-CPU test is skipped |
| QEMU scenarios | 12 of 12 passed |
| Repeat boots under CPU load | 25 of 25 passed |
| Planted kernel bugs caught | 16 of 16 |
| Corrupted device trees | 300,000 with no memory errors |
| Python suite | 99 passed, 69 subtests passed |
| Virtual lab | 7 of 7 passed |
| Web app in Chromium | 54 of 54 checks passed |
| Web app offline and security headers | 9 of 9 checks passed |

The repeat boots ran just before the last test (voluntary yield) was added.

**Not run:** the Windows `.bat` files, GitHub Actions, the Xcode build, the Swift calculator test, and anything on a real iPhone.

## Build

Linux or WSL: `bash kernel/install-qemu-deps-ubuntu.sh`, then `bash kernel/run-qemu-test.sh`. Built here with Clang 18.1.3 and tested on QEMU 8.2.2.

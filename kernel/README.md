# Generic AArch64 kernel (Alpha 2.5)

This kernel runs on QEMU's generic `virt` machine. It is **not an iPhone boot image** and has no A13 support. Never write `kernel.elf` to a phone.

## Run it

Windows 11: install [QEMU](https://www.qemu.org/download/#windows), then double-click `windows/Run-Kernel.bat`. The built `kernel.elf` is included, so no compiler is needed.

Linux or WSL:

```sh
bash kernel/install-qemu-deps-ubuntu.sh   # once
bash kernel/run-qemu-test.sh              # build and run every test
python3 tests/run_kernel_qemu.py --interactive
python3 tests/run_kernel_qemu.py --screen  # in a window, with a keyboard
```

On Windows, `windows/Run-Desktop.bat` opens the window. Page Up and Page Down look back through the console. If the kernel panics, the report stays on the screen until you press a key.

At the `openos>` prompt, type `help`. Type `off` to shut down.

## What it does

| File | Job |
| --- | --- |
| `entry.S` | Boot, exception vectors, thread switching, entering user mode |
| `trap.c` | Fault reports: cause, address, registers, call trace |
| `fdt.c` | Reads RAM size and boot arguments from the device tree |
| `proc.c` | Processes, memory limits, system calls |
| `elf.c` | Checks program files before loading them |
| `syscall.h` | System call numbers and errors, shared with programs |
| `user/` | User programs and their small library |
| `pmm.c` | Physical page allocator |
| `vmm.c` | Page tables, 16 KiB pages, kernel and per-process memory |
| `timer.c` | GICv2 interrupt controller, 100 Hz timer |
| `sched.c` | Preemptive round-robin threads, each with a stack guard page |
| `console.c` | Serial diagnostic console |
| `selftest.c` | Tests that run inside the kernel |
| `desktop.c`, `theme.h` | The screen: status bar, console, memory graph, process list, panic report |
| `term.c` | Text terminal; stores everything printed, with history |
| `gfx.c`, `font.c` | Clipped drawing and the font (drawn in `tools/make_font.py`) |
| `fwcfg.c`, `kbd.c` | QEMU's `ramfb` display and virtio keyboard; both are optional |
| `lib.c` | Serial port, printing, power off |

## Programs

Try these at the prompt:

```
run hello world
run counter &
ps
run spin            (stop it with Ctrl+C)
run probe read-kernel
```

The last one attacks the kernel. It is stopped, and the kernel keeps running.

To add a program, write `kernel/user/NAME.c`, add NAME to `PROGRAMS` in the Makefile and to `programs.S`, then rebuild.

| Call | Does |
| --- | --- |
| `exit`, `getpid`, `yield`, `sleep`, `ticks` | Basics |
| `write` | Prints to the console |
| `spawn`, `wait`, `kill` | Start a program, collect its status, stop it (own children only) |
| `map`, `unmap` | Get and release memory |
| `info` | Own memory, CPU time and call counts |

## Physical memory

| Address | Contents |
| --- | --- |
| `0x08000000` | Interrupt controller |
| `0x09000000` | PL011 serial port |
| `0x40000000` | Start of RAM; QEMU puts the device tree here (mapped read-only) |
| `0x40200000` | Kernel: code (read-only), constants (read-only), data (no-execute) |
| after the kernel | Free pages |

The kernel sees all of this at its physical address plus `0xfffffff000000000`. Each program has its own low addresses: code from `0x400000`, heap from `0x400000000`, stack below `0xff0000000`.

## Limits

One CPU, first RAM bank only, at most 4 GiB. Up to 16 processes with one thread and 4 MiB each. Programs are built into the kernel and cannot use floating point or read input. There is no storage or network. Cache maintenance has only been exercised in QEMU, which does not model caches.

# Generic AArch64 kernel (Alpha 4.0)

This kernel runs on QEMU's generic `virt` machine. It is **not an iPhone boot image** and has no A13 support. Never write `kernel.elf` to a phone.

## Run it

Windows 11: install [QEMU](https://www.qemu.org/download/#windows), then double-click `windows/Run-Kernel.bat`. The built `kernel.elf` is included, so no compiler is needed.

Linux or WSL:

```sh
bash kernel/install-qemu-deps-ubuntu.sh   # once
bash kernel/run-qemu-test.sh              # build and run every test
python3 tests/run_kernel_qemu.py --interactive
python3 tests/run_kernel_qemu.py --screen  # in a window, with a keyboard and a pointer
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
| `virtio.c`, `blk.c` | Virtio devices and the disk |
| `fs.c`, `fs.h` | The SEFS filesystem; its on-disk format is described in `fs.h` |
| `file.c`, `filecmd.c` | Open files, file system calls, console file commands |
| `selftest_fs.c` | Storage tests that run inside the kernel |
| `selftest.c` | Tests that run inside the kernel |
| `handle.c`, `pipe.c` | Handles and pipes |
| `input.c` | Console input: line editing and who may read |
| `log.c` | Kernel log |
| `desktop.c`, `theme.h` | The desktop: status bar, memory graph, process list, console window, panic report |
| `app_window.c`, `app_screen.c`, `app_pointer.c`, `app_note.c`, `app_load.c`, `app.h` | Windows, drawing them, tablet and mouse, messages and settings, programs from the disk. See `documentation/APPLICATIONS.md` |
| `user/app.h`, `user/applib.c`, `user/app_*.c` | Library for programs with a window, and those programs |
| `perm.c`, `perm_programs.h`, `perm_abi.h` | Permissions, allowed folders, limits per family of programs, and what each program of the system may do |
| `perm_sign.c`, `perm_exec.c` | Which programs from the disk may run, and the console commands for them |
| `perm_sha.c`, `perm_ed25519.c`, `perm_chacha.c` | Hashes, signature checks, random stream |
| `perm_audit.c`, `perm_random.c` | Audit log, random numbers |
| `term.c` | Text terminal; stores everything printed, with history |
| `gfx.c`, `font.c` | Clipped drawing and the font (drawn in `tools/make_font.py`) |
| `fwcfg.c`, `kbd.c` | QEMU's `ramfb` display and virtio keyboard; both are optional |
| `net_*.c`, `net.h` | [Networking](../documentation/NETWORKING.md) |
| `lib.c` | Serial port, printing, power off |

## Programs

Try these at the prompt:

```
run hello world
run counter &
ps
run spin            (stop it with Ctrl+C)
run sh              (then: echo hello | upper)
run /apps/clock     (from the disk, needs a screen)
run probe read-kernel
```

The last one attacks the kernel. It is stopped, and the kernel keeps running.

To add a program, write `kernel/user/NAME.c`, add NAME to `PROGRAMS` in the Makefile and to `programs.S`, then rebuild. It may only use the console until it gets a line in the table in `perm.c`.

| Call | Does |
| --- | --- |
| `exit`, `getpid`, `yield`, `sleep`, `ticks`, `time` | Basics |
| `write` | Prints to the console |
| `spawn`, `wait`, `kill` | Start a program, collect its status, stop it (own children only) |
| `map`, `unmap` | Get and release memory |
| `info` | Own memory, CPU time and call counts |
| `pipe`, `procs`, `log_read`, `foreground` | See [pipes, input, shell and services](../documentation/IPC-AND-SHELL.md) |
| `read`, `close` | Use an open file; `write` works on files too |
| `net_connect`, `net_listen` and others | See [networking](../documentation/NETWORKING.md) |
| `open`, `stat`, `list`, `mkdir`, `rename`, `remove` | Files and directories |
| `random`, `perm_get`, `perm_drop` | Random numbers; see and give up own permissions |

What each program may do, and how to run signed programs from the disk: [permissions and signed programs](../documentation/PERMISSIONS-AND-SIGNING.md).

## Programs on the disk

A new `disk.img` has these in `/bin`: `ls cp mv rm mkdir head tail grep sort uniq find hexdump date uptime calc edit addons bench`, and `tooltest`, which checks the library. `bench` measures how fast things are. `/apps` has `clock`, an example with a window. A wrong option prints how to use a program. The kernel starts them only if they come from the same build. `--interactive`, `--screen` and the Windows app therefore replace those on an older disk before each start; your own files stay.

`date` prints UTC from the clock of the QEMU board; there are no time zones. `sort`, `tail` and `edit` hold text in memory, and a process has 4 MiB. If memory is short they say so and change nothing. `cp` and `edit` write a new file and then rename it; if they are killed in between, a file named `.new-` and a number stays behind.

`/addons` has two small games, `lantern` and `lamps`. [Add-ons](../documentation/ADD-ONS.md) explains how they work.

To write your own, see [the developer kit](../sdk/README.md). Tests: `python3 -m pytest tests/test_tools.py tests/test_sdk.py`, `python3 tests/run_kernel_qemu.py --only tools`, and `python3 tests/tool_planted_bugs.py`.

## Files

`--interactive` creates a 16 MB disk, `disk.img`, in the project folder and keeps it between runs. The kernel also works without one (`--no-disk`), and without a network (`--no-net`).

```
mkdir /home
write /home/note remember this
cat /home/note
ls /home
```

Also: `rm`, `df`. Copy files in and out while the kernel is not running:

```sh
python3 tools/sefs.py put disk.img photo.jpg /photo.jpg
python3 tools/sefs.py get disk.img /home/note note.txt
python3 tools/sefs.py check disk.img
```

Names have up to 31 printable characters, files up to 4 MiB, disks up to 1 GiB. A power cut never breaks the filesystem, but what a program wrote since it last closed the file may be missing. To replace a file safely, write a new one and rename it over the old.

Storage tests: `python3 -m pytest tests/test_storage.py` on the host, `python3 tests/run_kernel_qemu.py --only disk` in QEMU, and `--cuts 1` to cut the power after every sector (several minutes).

## Physical memory

| Address | Contents |
| --- | --- |
| `0x08000000` | Interrupt controller |
| `0x09000000` | PL011 serial port |
| `0x09010000` | PL031 clock, UTC |
| `0x0a000000` | Virtio devices, including the disk |
| `0x40000000` | Start of RAM; QEMU puts the device tree here (mapped read-only) |
| `0x40200000` | Kernel: code (read-only), constants (read-only), data (no-execute) |
| after the kernel | Free pages |

The kernel sees all of this at its physical address plus `0xfffffff000000000`. Each program has its own low addresses: code from `0x400000`, heap at a random place from `0x400000000`, stack at a random place below `0xff0000000`.

## Limits

One CPU, first RAM bank only, at most 4 GiB. Up to 16 processes with one thread and 4 MiB each. Programs cannot use floating point; one from the disk may be up to 1 MiB. The network has no encryption and no IPv6. There are no file dates, and only one disk. Permissions belong to programs, not to files, and there are no users. Cache maintenance has only been exercised in QEMU, which does not model caches.

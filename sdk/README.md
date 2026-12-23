# Write a program for SE OpenOS

You need Python 3 and LLVM (`clang` and `ld.lld`). Linux: install the packages `clang` and `lld`. Windows: install [LLVM](https://releases.llvm.org) and let it add itself to the PATH. The programs run in QEMU, never on a phone.

## Build and copy

```sh
sdk/build.sh sdk/template/greet.c                        # makes build/greet
sdk/build.sh sdk/template/greet.c --install disk.img     # and copies it to /bin/greet
```

On Windows use `sdk\build.bat` in the same way. Do not change `disk.img` while QEMU is using it. Files can also be copied by hand:

```sh
python3 tools/sefs.py put disk.img build/greet /bin/greet
python3 tools/sefs.py putdir disk.img kernel/bin /bin    # the supplied programs, for an older disk
```

Then start the kernel and type `run sh` and `greet world`. If a program is built into the kernel under the same name, that one starts; `/bin/greet` always means the one on the disk. If the shell says "this kernel cannot start programs from the disk", the kernel is too old for this.

## What a program looks like

Start with `template/greet.c`. `main(arg, leftovers)` gets one text of at most 255 characters; its result, 0 to 255, is the exit status, and 0 means success. Include `openos.h` for system calls only, or `lib/tool.h` for the library:

| Header | Contents |
| --- | --- |
| `tool_str.h` | Strings, memory, numbers, texts for errors |
| `tool_fmt.h` | `tool_format`, like `snprintf` without floating point |
| `tool_io.h` | `tool_printf`, buffered output and input |
| `tool_heap.h` | `tool_alloc`, `tool_resize`, `tool_free`; damage stops the program with status 90 |
| `tool_line.h` | Lines and files of any length, "each named file or standard input" |
| `tool_args.h` | Words, quotes and options |
| `tool_path.h`, `tool_walk.h` | Building paths, visiting a directory tree |
| `tool_match.h`, `tool_sort.h` | Patterns, sorting |

Rules that are easy to miss:

- End `main` with `return tool_done(status);`. Output is buffered and would be lost otherwise. Call `tool_flush(&tool_out)` before you wait for typing.
- There is no separate handle for error messages: they go to standard output.
- The kernel takes only absolute paths. The shell makes names absolute for the programs it knows (the list `rules` in `kernel/user/sh.c`) and, for other programs, words that start with `./` or `../`.
- No floating point. The stack has 64 KiB: make large buffers `static`. A process can use 4 MiB in all.
- `read` returns at most 512 bytes at a time, and 0 at the end.
- A new file is safest written under a temporary name (`tool_path_temp`) and then renamed.

[SYSCALLS.md](SYSCALLS.md) lists every system call, error and structure. It is made from `kernel/syscall.h`: run `python3 sdk/make_syscalls.py` after a change; a test fails until you do.

## Test on Linux with memory checks

`python3 tests/tool_build.py NAME disk.img ARGUMENT` builds one of the supplied programs for Linux with address and undefined-behaviour checks and runs it on a disk image. `tests/test_tools.py` has many examples.

To add a program to the supplied ones, put it in `kernel/user/bin/`, add its name to `TOOLS` in `kernel/tools.mk` and to the last line of `kernel/programs_tools.S`, and run `make -C kernel`.

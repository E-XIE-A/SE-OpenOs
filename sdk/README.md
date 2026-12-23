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
```

The supplied programs in `/bin` and `/apps` are replaced before every start if they come from another version. Yours stay.

## Run it

The kernel starts a program without a question only if it comes from the same build, or if it is signed with a key that the kernel was built with. There are two ways to run yours.

**To try it out:** at the `openos>` prompt, type `run-unsigned /bin/greet world`. The program gets the console and nothing else: no files, no windows, no network. The shell and the launcher refuse it.

**With files, windows or the network:** make a key of your own once, sign the program, and build a kernel that trusts this key:

```sh
python3 tools/sign.py keygen                             # makes keys/developer.key; keep it to yourself
python3 tools/sign.py sign build/greet greet.signed --name greet --allow console,files-read --path r:/home
python3 tools/sefs.py put disk.img greet.signed /bin/greet
make -C kernel PERM_TRUSTED_KEY=$(python3 tools/sign.py public)
```

Now `greet world` works in the shell and gets what you allowed when you signed it, or less if whoever starts it may do less. A program that writes also needs room: `--disk-kib 100`. Start it with `python3 tests/run_kernel_qemu.py --screen`, or `windows\Run-Desktop.bat`: the Windows app of a release ZIP accepts only the kernel it came with. A kernel built this way trusts everything signed with your key, so do not give it to others. More: [permissions and signing](../documentation/PERMISSIONS-AND-SIGNING.md).

If a program is built into the kernel under the same name, that one starts; `/bin/greet` always means the one on the disk.

To give it a place in the launcher and a name in the shell, make it [an add-on](../documentation/ADD-ONS.md).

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

To add a program to the supplied ones, put it in `kernel/user/bin/`, add its name to `TOOLS` in `kernel/tools.mk` and a line with its permissions to `kernel/perm_programs.h`, and run `make -C kernel`.

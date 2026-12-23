# Security review: Alpha 3.0

This is a self-review by Claude, who also wrote the code. The independent review in `documentation/INDEPENDENT-REVIEW-2.5.md` covered 2.5. **Nobody else has reviewed the windows, the applications, loading programs from the disk or the Windows app yet.**

## New protections, each tested

| Protection | Test |
| --- | --- |
| A program can draw only in its own windows | Other window numbers, places outside the window and bad addresses, all tried from a program |
| Pictures are copied, never shared | By design. Killed while drawing, a program leaves no memory behind |
| The number of windows and their memory are limited, for each program and in all | Limits reached and held |
| Programs that never stop drawing cannot keep the others out | Three at once; the lock goes to whoever asked first |
| A program cannot take the keyboard from the window in use | Tried from a program that opens a window late |
| The user can always close a window, also if its program hangs | Tried with programs that ignore the user |
| A file is copied into kernel memory before it is checked and loaded | A program that changes the file meanwhile gains nothing |
| Damaged, cut-short and too large program files are refused | 64 kinds of damage in the headers, and files cut at every sixteenth of their length |
| Only the monitor that is part of the kernel may stop other programs | A file on the disk with the same name was refused |
| Messages show the sender the kernel knows, are limited in number and cannot contain control characters | Each tried |
| A damaged settings file does no harm | Random bytes and wrong values |
| On Windows the app keeps the disk locked while QEMU runs, because QEMU does not | On real Windows |
| Names from the disk cannot become shell commands when the launcher or file manager opens them | A file called `a b;c 'd` |
| The library for commands notices damage to its memory | Eight kinds of damage |
| The Windows app checks its files, refuses a damaged disk and keeps a backup before it replaces one | Each tried, also with odd names and folders, and with a full disk |

Earlier protections are kept and still tested.

## Known limits

1. **There are no permissions.** Any program can read, change and delete every file, and start every other program. Whatever is put on the disk can run. This is the most important gap, and it is the goal of Alpha 3.5.
2. **A window can pretend to be another program.** A file may have the same name as a built-in program, and the status bar shows that name.
3. **The window in use gets every key**, except the desktop's own shortcuts. There is no protected way to type a secret.
4. **Checksums in the release find damage, not an attacker** who can replace the files and the list together. The ZIP is not signed.
5. **One family of programs can use most of the shared places** for processes, windows and open files. Only the console keeps some for itself.
6. **The Windows app trusts the QEMU it finds** in the usual folders or in `PATH`.
7. Addresses are fixed. There is no address randomisation, stack canary or pointer authentication.
8. Attacks through speculative execution are not addressed, and QEMU cannot show them.
9. Nothing here has run on real hardware.

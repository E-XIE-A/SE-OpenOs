# Permissions and signed programs

This page describes what programs may do in SE OpenOS, how programs from the disk are checked, and what is recorded. The code is in the `kernel/perm*` files and `tools/sign.py`.

**Read this first:** the cryptography here was written for this project. Its results match published examples and OpenSSL, but no expert has audited it. Do not protect anything valuable with it.

## Permissions

Each program has a set of permissions. The kernel checks them at every system call.

| Permission | Allows |
| --- | --- |
| `files-read` | Open files for reading, list folders, look up file details |
| `files-write` | Create, change, rename and delete files and folders |
| `spawn` | Start other programs |
| `console` | Read the keyboard and print on the console |
| `screen` | Windows, messages on the screen, colour and clock settings |
| `network` | Connections, names and ping |
| `inspect` | See all programs, their messages and connections, the kernel log and the audit files |
| `system` | Stop any program, and change the programs in `/bin` and `/apps` |

- **Folders.** Both file permissions work only inside a list of up to 4 folders. Each folder has its own read and write rights. `/a` includes `/a/b`, but not `/ab`.
- **Children get less, never more.** A started program gets what its parent may give, reduced to what that program needs.
- **Giving up is final.** A program can drop permissions for itself, or only for programs it starts later. It can never get them back.
- **Refusals.** A refused call returns `E_PERM` and is recorded.
- **Open files and pipes can be passed on.** A program that receives an open file from its parent can use that one file, even without file permissions. The parent chose to share it.

**One list says what each program may do:** `kernel/perm_programs.h`. It counts for the programs in the kernel and for those on the disk. The command `perms` shows it. The shell, the terminal, the file manager and the launcher hold almost everything, because a child never gets more than its parent. The programs they start get far less: `grep` can read files and nothing else, and `fetch` has the network but no files. Only the launcher and the task monitor hold `system`.

## Limits for a family of programs

A program and everything started from it form a family. What you open from the launcher or the file manager begins a family of its own, so one program cannot use up the limits of another.

- **Disk space.** A signed program and its family can make the disk at most a set amount fuller. Deleting files gives that room back. Each file also counts as one 4 KiB block. The programs of the system have no such limit.
- **Open files.** The number of files open at once is limited for the whole family: 24 for the programs of the system.
- **Kernel reserve.** 2 open files and 40 disk blocks (160 KiB) stay free for the kernel, so the console and the audit log work whatever programs do.

The disk limit is counted while the family runs. It is not stored, so a program that is started again gets a new allowance.

## Programs from the disk

The kernel copies the file into its own memory, checks that copy, and starts that copy. There are three cases.

| The file | What happens |
| --- | --- |
| Made by the same build as the kernel | It starts, with its line in `perm_programs.h` |
| Signed with the trusted key | It starts, with the permissions in its manifest |
| Anything else | "not from this build, and not signed". Only `run-unsigned` at the `openos>` prompt starts it, with the console and nothing else |

**How the kernel knows its own programs.** The build puts the SHA-256 of each file in `kernel/bin` and `kernel/apps` into the kernel. One changed byte is enough to refuse the file. The file name counts too, so `rm` cannot stand in for `ls`.

**`/bin` and `/apps` belong to the system.** Without the permission `system` no program can change them, not even a shell session. The kernel console can.

**An older disk.** Its programs come from another build, so this kernel refuses them. The Windows app, `run_kernel_qemu.py --screen` and `--interactive` put the current ones on the disk before each start. Your own files are not touched, with one exception: a program of your own in `/bin` or `/apps` that has the name of a program of the system is replaced. A damaged disk, or one in use, is left alone. By hand, `python3 tools/sefs.py putdir disk.img kernel/bin /bin` does the same, and once more for `apps`.

| Command | What it does |
| --- | --- |
| `run FILE [ARGUMENT]` | Runs a program of this build or a signed one |
| `run-unsigned FILE [ARGUMENT]` | Runs any program with the console and nothing else |
| `perms FILE` | Shows what the kernel thinks of a file, and its permissions |
| `perms PROGRAM` | Shows the permissions of a program in the kernel |

A file with a wrong signature is always refused, also by `run-unsigned`. Anybody can remove a signature, but the program is then unsigned and gets only the console.

### Signing a program

```
python3 tools/sign.py keygen                      # once; makes keys/developer.key
python3 tools/sign.py public                      # prints the public key
make -C kernel PERM_TRUSTED_KEY=<public key>
python3 tools/sign.py sign app.elf app --name app --allow console,files-read --path r:/data
python3 tools/sefs.py put disk.img app /app
```

- **The default kernel trusts no key.** Every signed program is refused until you build a kernel with your public key.
- **The private key stays on your computer.** `keys/` and `*.key` are ignored by git, and the tool refuses to write a key where git could pick it up. `release-build.py` leaves them out of the ZIP and refuses a kernel that trusts a key. Tests make new keys each time.
- **The signature covers everything:** the program, its name and version, its permissions, folders and limits.

The file format is described at the top of `kernel/perm_sign.c`.

## Audit log

The kernel records refusals, bad signatures, starts of signed and unsigned programs from the disk, the first use of the network, screen and system permissions, kills, crashes and limits that were reached.

| Command | What it does |
| --- | --- |
| `audit` | Shows the last 128 records and the last hash |
| `audit verify` | Checks the records in memory and on the disk |
| `audit find HASH` | Looks for a hash you wrote down earlier |

- Each record contains a hash of itself and the record before it. A changed, removed or added record breaks the chain.
- With a disk, records are kept in `/audit`. No program can write there, whatever its permissions.
- The kernel checks the files at start-up. Damaged files are kept as `/audit/bad.*`, and a new chain begins.
- The log cannot fill the disk: it uses two files of 256 records each. Each family of programs can add about 16 records at once, then one a second. The rest is counted, and the count is recorded.

## Random numbers

Programs ask for random numbers with `SYS_RANDOM`. The kernel also uses them to place each program's stack and heap, and to detect overrun stack buffers in the kernel and in programs.

The numbers are strong only if the machine has a virtio entropy device. Without one the kernel prints `WEAK`, and a program that asks for `PERM_RANDOM_STRONG` is refused. `run_kernel_qemu.py --interactive` and `--screen` add the device.

## For kernel developers

- Before using something protected: `if (!perm_check(PERM_NETWORK)) return E_PERM;`
- Before using a path from a program: `if (!perm_check_path(path, PERM_FILES_READ)) return E_PERM;`
- **A new system call needs a line in the `needs` table in `kernel/perm.c`.** Without it the call is refused, and the self-test fails.
- **A new program needs a line in `kernel/perm_programs.h`.** Without it a program for the disk does not build, and the self-test names a program in the kernel that has none.
- `proc_spawn` starts a program by name or by path and does all of the checks above. `proc_spawn_unsigned` is only for the console.

## Honest limits

- **The cryptography is not audited.** Tests can show that it accepts and refuses the right examples. They cannot show that there are no other mistakes.
- **`tools/sign.py` is a slow reference version.** Its timing depends on the private key. Use it only on your own computer.
- **One trusted key, and no way to cancel a signature.** An old signed version of a program still runs. The version number is shown but not enforced.
- **A signed program can choose any name**, also that of a program of the system, and the status bar shows it. Trust a key only if you trust its owner.
- **A shell session can do almost everything you can.** A script that you run from it can read your files and send them over the network.
- **A family shares its limits.** A signed program with a small disk limit, started late in a long shell session, may find the limit already used up.
- **The log says that a program used the network, not where it connected to.**
- **Somebody who can change the disk while the machine is off can replace the whole audit log**, including its hashes. The kernel cannot notice that. `audit find` with a hash you wrote down can.
- **The audit log forgets.** After 512 records the oldest are gone. A patient program can push old records out.
- **The last half second of the audit log can be lost** in a crash or power cut, because records are written in groups.
- **The kernel itself is not checked at start-up.** Whoever can replace the kernel file can switch all of this off.
- **The console has no login.** Anyone at the console can run every command and read every file.
- **An unsigned program can still print anything and read what you type to it.** It could imitate a system message.
- **Program code always loads at the same address.** Only the stack and heap move, by about 19 and 17 bits. Kernel addresses are fixed.
- **Attacks that measure time or use CPU guessing (such as Spectre) are not addressed.**
- **Nothing here was tested on real hardware.**

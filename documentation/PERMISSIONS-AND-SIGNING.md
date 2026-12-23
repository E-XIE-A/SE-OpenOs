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
| `screen` | Windows and drawing (reserved for the window code) |
| `network` | Network connections (reserved for the network code) |
| `inspect` | See all programs, the kernel log and the audit files |
| `system` | System control, such as shutting down (nothing uses it yet) |

- **Folders.** Both file permissions work only inside a list of up to 4 folders. Each folder has its own read and write rights. `/a` includes `/a/b`, but not `/ab`.
- **Children get less, never more.** A started program gets what its parent may give, reduced to what that program needs.
- **Giving up is final.** A program can drop permissions for itself, or only for programs it starts later. It can never get them back.
- **Refusals.** A refused call returns `E_PERM` and is recorded.
- **Open files and pipes can be passed on.** A program that receives an open file from its parent can use that one file, even without file permissions. The parent chose to share it.

Built-in programs get only what the table at the top of `kernel/perm.c` lists. A program missing from the table gets the console and nothing else. The test programs `probe`, `fstest`, `ipctest` and `permtest` get more, because their job is to try things.

## Limits for a family of programs

A program and everything started from it form a family.

- **Disk space.** A family can make the disk at most a set amount fuller. Deleting files gives that room back. Each file also counts as one 4 KiB block.
- **Open files.** The number of files open at once is limited for the whole family.
- **Kernel reserve.** 8 open files and 16 disk blocks stay free for the kernel.

The disk limit is counted while the family runs. It is not stored, so a program that is started again gets a new allowance.

## Programs from the disk

| Command | What it does |
| --- | --- |
| `runfile FILE [ARGUMENT]` | Runs a program signed with the trusted key, with the permissions in its manifest |
| `run-unsigned FILE [ARGUMENT]` | Runs an unsigned program with the console and nothing else |
| `perms FILE` | Shows the signature result and permissions of a file |
| `perms PROGRAM` | Shows the permissions of a built-in program |

A file with a wrong signature is always refused, also by `run-unsigned`. Anybody can remove a signature, but the program is then unsigned and gets only the console.

### Signing a program

```
python3 tools/sign.py keygen                      # once; makes keys/developer.key
python3 tools/sign.py public                      # prints the public key
make -C kernel clean all PERM_TRUSTED_KEY=<public key>
python3 tools/sign.py sign app.elf app --name app --allow console,files-read --path r:/data
python3 tools/sefs.py put disk.img app /app
```

- **The default kernel trusts no key.** Every signed program is refused until you build a kernel with your public key.
- **The private key stays on your computer.** `keys/` and `*.key` are ignored by git, and the tool refuses to write a key where git could pick it up. Tests make new keys each time.
- **The signature covers everything:** the program, its name and version, its permissions, folders and limits.

The file format is described at the top of `kernel/perm_sign.c`.

## Audit log

The kernel records refusals, bad signatures, programs started from the disk, first use of the network, screen and system permissions, kills, crashes and limits that were reached.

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
- **A new built-in program needs a line in the `builtins` table** if it needs more than the console.
- To load a program from the disk:
  1. Read the whole file into kernel memory.
  2. Call `perm_check_program(image, size, &granted)`. 0 means signed. `E_NOSIG` means unsigned: run it only if the user explicitly asked. `E_BADSIG` means never run it.
  3. Pass the same memory and `granted` to `proc_spawn_image`.

## Honest limits

- **The cryptography is not audited.** Tests can show that it accepts and refuses the right examples. They cannot show that there are no other mistakes.
- **`tools/sign.py` is a slow reference version.** Its timing depends on the private key. Use it only on your own computer.
- **One trusted key, and no way to cancel a signature.** An old signed version of a program still runs. The version number is shown but not enforced.
- **Somebody who can change the disk while the machine is off can replace the whole audit log**, including its hashes. The kernel cannot notice that. `audit find` with a hash you wrote down can.
- **The audit log forgets.** After 512 records the oldest are gone. A patient program can push old records out.
- **The last half second of the audit log can be lost** in a crash or power cut, because records are written in groups.
- **The kernel itself is not checked at start-up.** Whoever can replace the kernel file can switch all of this off.
- **The console has no login.** Anyone at the console can run every command and read every file.
- **An unsigned program can still print anything and read what you type to it.** It could imitate a system message.
- **Program code always loads at the same address.** Only the stack and heap move, by about 19 and 17 bits. Kernel addresses are fixed.
- **Attacks that measure time or use CPU guessing (such as Spectre) are not addressed.**
- **Nothing here was tested on real hardware.**

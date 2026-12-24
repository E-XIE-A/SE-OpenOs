# SE OpenOS Alpha 3.5 release notes: permissions, checked programs and a network

Every program now gets only the rights it needs, the kernel checks where a program comes from before it starts it, and there is a network. It runs only in QEMU. It is not iPhone firmware, and no phone was connected or changed.

![A web page from a program next door, and a command that may not change the system](documentation/screenshots/alpha-3.5-network.png)

## New

- **Permissions.** One list says what each program may do: read files, change files, start programs, use windows, the console or the network. `grep` can read files and nothing else. `fetch` has the network but no files. A program can never give another one more than it holds. `perms` shows the list.
- **Only known programs start.** A program on the disk must come from the same build as the kernel, or be signed with a key that you built into it. Anything else starts only with `run-unsigned` at the console, and gets nothing but the console.
- **Signed programs.** `tools/sign.py` makes a key and signs a program together with what it may do.
- **Audit log.** The kernel records refusals, crashes, stopped programs and more, in memory and on the disk. The records form a chain, so a changed or missing one is noticed. `audit` shows them.
- **Network.** IPv4 inside QEMU: `ping`, `fetch` for web pages, `serve` as a small web server, `netstat`. It is all unencrypted. Nothing can reach SE OpenOS from outside.
- **Harder to attack.** Strong random numbers, stacks and heaps at another place in every start, and a check that stops a program or the kernel when a buffer on the stack overruns.
- **The Windows app** has a switch for the network and shows what it means.
- **Bugs fixed.** An independent AI review of everything since 2.5 found nine, and automatic stress tests found eight more. The worst: the network could switch itself off under load, a full disk stopped the audit log unnoticed, and an editor that was made very large closed and lost unsaved text. See `documentation/INDEPENDENT-REVIEW-3.5.md`.

## If you come from 3.0

- **Your disks keep working.** The kernel refuses programs from another build, so the Windows app and the runner put the current ones in `/bin` and `/apps` before each start. Nothing else on the disk is changed. A program of your own there with the same name as one of ours is replaced, so rename it first.
- **Your own programs** need `run-unsigned` or a signature now. `sdk/README.md` shows both ways.
- `/bin` and `/apps` can no longer be changed from the shell or the file manager.
- What you open from the launcher has limits of its own and does not share them with other programs.

## Test results

@@RESULTS@@

## Not tested

@@UNTESTED@@

- Real networks and real network cards. QEMU's network and test programs in Python stood in for them.
- The network switch with a QEMU that was built without network support.

## Known limits

- **The cryptography was written for this project and nobody has audited it.** Do not protect anything valuable with it.
- **Nothing on the network is encrypted.** Never send passwords or private data.
- **With the network on, programs can reach your own PC and your home network**, also services that only listen on your PC. Switch it off in the app, or use `--no-net`.
- **The shell can do almost everything you can.** A script that you run from it can read your files and send them away.
- Permissions belong to programs, not to people. There are no users and no login.
- One trusted key, and a signature cannot be cancelled.
- The audit log says that a program used the network, not where it connected to.
- No IPv6, no `https`, no sound. The machine for the UTM app has no network at all.
- No copy and paste, no undo in the editor, and files over 256 KiB cannot be edited.
- `sort`, `tail` and `edit` hold the text in memory. A file of a few megabytes is refused with a message.
- Error messages of programs go to the same place as their output, so `> file` catches them too.
- A power cut can lose what was written since a file was last closed, and the last half second of the audit log.
- Windows screen readers cannot read the Windows app.
- Timer tests can fail on a very busy computer.
- Hardware-only fixes, such as cache handling, cannot be tested in QEMU.

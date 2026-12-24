# Security review: Alpha 3.5

This is a self-review by Claude, who also wrote the code. The independent review in `documentation/INDEPENDENT-REVIEW-2.5.md` covered 2.5. Another AI agent that wrote none of the code then reviewed 3.5: `documentation/INDEPENDENT-REVIEW-3.5.md`. **No human has reviewed the permissions, the cryptography, the network, the windows or the way they were joined.** The network and the permissions were written apart from each other. The join was checked by whoever made it.

## New protections and their tests

| Protection | Test |
| --- | --- |
| Every system call asks for its permission first | A program without any permission tries all of them, with good and bad arguments. A call without a rule fails the self-test |
| A child never gets more than its parent holds, and what is given up never comes back | Tried over three generations |
| File rights end at the borders of their folders | `..`, similar names, renaming in and out, moving the folder itself |
| Only programs of this build start from the disk | One changed byte, one byte more or less, another program under the same name |
| The bytes that are checked are the bytes that run | By design, without a test: the file is copied once; the check and the start use that copy |
| No program can change `/bin` and `/apps` without the permission `system` | Tried from the shell with `cp`, `mv`, `rm`, `mkdir` and `>` |
| A signature covers the program and its permissions | Nine kinds of forged file, published test vectors, and OpenSSL as a second opinion |
| Whoever may not read a file cannot start it, and cannot find out whether it exists | Tried |
| Only a program with the permission `system` can stop strangers | A signed program called `monitor` with every other permission it needs |
| Limits for open files and disk space, for each family of programs | Reached and held. Deleting other people's files gives no extra room |
| The console can still work when programs have taken all they can get | Three families that hold every open file they can |
| Audit records form a chain | A byte changed in every part of a record; records removed; an older copy put back; a record changed behind the last known one. 26 power cuts at different moments in every test run, and 607 once |
| Random numbers come from an entropy device, through ChaCha20 | Published test vectors; without the device the kernel says `WEAK` and refuses to give strong ones |
| Overrun stack buffers are noticed, in the kernel and in programs | Overrun on purpose in both |
| Network packets are treated as hostile | Wrong lengths, checksums, addresses and numbers; false answers from DHCP and DNS servers; a flood of half-open calls; random packets with memory checks |
| The web server shows `/www` and nothing else | `../` from a visitor. It also has no permission to read anything else |
| Replacing the programs on an older disk is all or nothing | Stopped at three moments; damaged, busy and full disks; a full drive |

Earlier protections are kept and still tested.

## Found and closed while joining the parts

- **File names as commands.** The launcher opens a program from `/bin` in a terminal, which types its path. A disk from somebody else could hold a file called `x;rm -r home`. The terminal now types plain names only.
- **A name was enough to be the monitor.** The right to stop any program was tied to a built-in program with the right name. It is a permission now.
- **Starting a file did not need the right to read it**, and the answer told whether it existed.
- **Everything opened from the launcher shared one set of limits**, so one program could use up the open files of all others.
- **Network numbers came from the clock.** They now come from the kernel's random numbers.
- **A release could have contained a private key.** `tools/sign.py` keeps keys in the project folder, and the release builder packed everything it found there. It now leaves keys out, stops if it finds one elsewhere, and refuses a kernel that trusts a key.

## Found by the independent review, all fixed

It found nine bugs, two of them serious, and no way around the permissions, the memory protection or the signatures.

- **The network could switch itself off under load**, because two parts of the kernel used its send queue at once.
- **A full disk stopped the audit log, and it still called itself complete.** Every program with a right to write could do that.
- `fetch` wrote past a buffer when a web address was long.
- A program could answer the system's own question for a network address, if it guessed a 32-bit number.
- A disk error while saving `> file` went unnoticed.
- The Windows app, the test runner and `sdk/build.py` could start a program from the current folder.
- Two smaller ones in the editor and the file manager. The report has the details.

## Weaknesses that exist only because the parts are together

1. **A program can read files and send them away.** That takes both permissions. The shell, the terminal, the file manager and the launcher hold both, because they hand them on to what they start. The commands do not: `cat` has no network and `fetch` has no files. But a script that you run in the shell can combine them, and a program that you sign with both can do it alone. A test fails when another program in the list gets both.
2. **The network reaches your PC and your home.** QEMU connects from your computer. A program in SE OpenOS can call services that listen only on your PC, at `10.0.2.2`, and devices in your home, such as the router. Many of them trust whoever can reach them. The switch in the app turns all of it off. There is nothing in between.
3. **Windows, keys and the network.** The window in use gets every key. A signed program with a window and the network can look like a terminal or the launcher, choose their name, and send away what you type.
4. **The launcher is the most powerful program.** It reads file names from the disk and holds every permission, because the monitor needs `system` from its parent. A mistake in it would be worth more to an attacker than a mistake anywhere else outside the kernel.
5. **`system` means two things:** stop any program, and change the programs in `/bin` and `/apps`. The monitor needs the first and gets the second as well, though it has no permission for files.
6. **Connections are limited for each program, not for each family.** A program that may start others can take all 64 connections.
7. **A handle carries its right with it.** A program without the network can use a connection that its parent gives it, and one without files an open file. This is intended, and it means that `perms` does not show everything a running program can do.
8. **`ping` measures in microseconds.** The kernel hides its fine timer from programs, because it helps attacks that measure time. Programs with the network get a little of it back.
9. **All packets are read inside the kernel.** A mistake there would bypass every permission. The code is tested with hostile packets and memory checks, but it is new.
10. **The log shows that the network was used, not for what.** After data has left, the log cannot say where it went.

11. **A file that the shell hands over counts against whoever opened it.** So a signed program that writes to its output can use more of the disk than its own limit allows.
12. **One family of four programs can open all 15 windows.** The launcher then has to wait until one is closed. The keyboard can always close them.

## Known limits

1. **The cryptography is home-made and not audited.** Tests show that it agrees with published examples and with OpenSSL. They cannot show that nothing else is wrong.
2. **Nothing on the network is encrypted**, and no server can prove who it is.
3. **One trusted key.** A signature cannot be cancelled, and an old signed version keeps working.
4. **The kernel file itself is not signed.** Whoever can replace it can switch all of this off. Checksums in the release find damage, not an attacker who replaces the files and the list together.
5. **Whoever has the disk while the system is off can read everything on it**, change your files, and replace the whole audit log. Only a hash that you wrote down shows the last one.
6. **The console has no login.** It can run every command and read every file.
7. **An unsigned program can imitate messages of the system** and read what you type to it.
8. **Kernel addresses are fixed**, and program code always loads at the same place. Only stacks and heaps move. There is no pointer authentication.
9. Attacks through speculative execution are not addressed, and QEMU cannot show them.
10. The Windows app trusts the QEMU it finds in the usual folders or in `PATH`.
11. Nothing here has run on real hardware.

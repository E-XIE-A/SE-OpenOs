# The virtual laboratory

The laboratory starts SE OpenOS on many virtual computers, one after the other. It keeps each one busy, and on purpose it breaks things: the disk reports errors, the power goes off, memory runs out, packets get lost, somebody clicks everywhere, somebody changes files behind the system's back. After each test it checks that the system still works, that saved files are still there, and that nothing was left behind.

Everything happens inside QEMU on your PC. It never touches a phone, and it does not use the internet: the other end of every connection is the laboratory itself, on your PC.

## Start it on Windows 11

You need Python and QEMU. `windows/SE-OpenOS.bat` tells you if one is missing and where to get it.

Double-click `windows/Run-Lab.bat`. It takes about five minutes. Each line is one test. At the end the report opens in your browser.

The same as a command, on Windows or Linux:

```
python lab/run.py quick
```

## Read the report

- **The top right corner** says "all passed", how many tests failed, or how many were not checked. On Windows a few are never checked, see below.
- **failures** is only there when something went wrong. It says what happened and shows the command that repeats the test.
- **measurements** compares this run with the last good one: time to start, speed, memory and size. "same" and "better" are fine. "look" means a change that somebody should know about. "worse" fails the run. The last column shows how much worse is too much. A slow or busy PC does not matter, because time is counted in instructions of the virtual computer.
- **cases** lists every test. **not run** lists tests for which there was no time left. They did not pass, they were simply not tried.

Everything is in a new folder in `lab-results`: `report.html`, `results.json`, and for each test a file with all that the system printed. You can delete old folders.

## Repeat one test

Every test has a name such as `io-error:17`. The number decides everything that is random in it, so the name is enough to do the same again:

```
python lab/run.py --case io-error:17
```

If it fails again, open the `.log` file in the new folder in `lab-results` and look for `LAB-FAIL` or `KERNEL PANIC`. If a disk was involved, its image is next to it, and `python tools/sefs.py check FILE` looks at it.

A test makes the same choices every time, but your PC does not run at exactly the same speed every time. A rare fault may need a few tries. Tests with "exact timing" in their description come closest to being identical.

## What is tested

| Name | What happens |
| --- | --- |
| `shape` | Starts on a computer with 64 MB to 4 GB of memory, 1 to 8 processors, eight kinds of processor, and any mix of screen, keyboard, disk, pointer, network card and a source of random numbers. Then types a few commands, or runs all self-tests |
| `refuse` | A processor that cannot run the system: one clear message, nothing else |
| `measure`, `idle` | The numbers in the report, and that a computer with nothing to do needs almost no power |
| `stress`, `shortage` | Programs start, end, talk to each other and write files, while memory and the list of programs fill up |
| `windows`, `wild` | A very fast user opens, moves, resizes and closes windows, also with programs from the disk. In `wild` this user may also delete files and stop programs |
| `desktop` | The same through the virtual keyboard and pointer, from outside |
| `net` | A good network: programs talk to each other, to your PC and to visitors who call, and check every byte. Every connection must come to its proper end |
| `bad-link` | A network that loses, repeats, mixes up and damages packets, and sometimes lets nothing through. Connections may break, but nobody may ever read a wrong byte |
| `hostile` | Neighbours with awkward but correct manners check every packet from the system against the rules, while strangers send noise, false calls and forged packets |
| `silent` | Neighbours are switched off in the middle of a conversation |
| `lease` | The system loses its network address, and gets it or another one back |
| `rights` | Programs with random permissions try what they may do and what they may not. Every refusal must be in the audit log |
| `program` | Program files that are damaged, cut short or made up. None may start by itself |
| `signed` | Programs with right signatures get exactly what they were signed for. Programs with forged ones never start. Needs the tools that build the kernel |
| `audit` | While the computer is off, somebody changes the audit log. The next start must notice it and keep the evidence |
| `settings` | The settings file is full of noise |
| `io-error`, `short-io`, `slow-io`, `stall`, `vanish` | The disk reports errors, stores only a part, answers late or not at all, or is unplugged |
| `shrink`, `missing`, `damage` | The disk is cut short, not there, or damaged |
| `cut-kill`, `cut-log` | The power goes off. `cut-log` tries many moments, and loses whatever the disk had not stored for good |
| `pause`, `freeze` | The computer stands still for a moment, so that everything comes late |

After each kind of trouble the system must start again. Every file that it had confirmed as saved must be there, complete. Two programs check this independently: one inside the system and one on your PC. At the end of each round the numbers of memory pages, programs, open files, connections and windows must be the same as at the beginning, and the audit log must be whole.

The network tests make the same choices for the same number too, but packets never travel at exactly the same moment twice. If one of these tests fails, repeat it a few times.

## More

```
python lab/run.py long --minutes 60      new tests until the time is up
python lab/run.py matrix                 all 576 mixes of memory, processors, screen, keyboard and disk
python lab/run.py quick --seed 5         choose the first number yourself
python lab/run.py quick --compare lab-results/NAME/results.json
python lab/planted.py                    does the laboratory notice when something is wrong?
```

The last one plants about sixty faults in a copy of the system, one at a time, and checks that the laboratory finds each of them. It needs the tools that build the kernel (Linux or WSL). On GitHub, the workflow "Virtual laboratory" runs `quick` for every change. You can also start it there by hand, with `long`, `matrix` or `planted`.

## What it cannot tell you

- QEMU is not an iPhone. These tests say nothing about real hardware.
- Tests with random numbers find faults, but they never prove that there are none.
- On Windows, `freeze`, `signed` and the power measurement in `idle` are skipped, because Windows has no simple way to do them.
- The permissions are compared with a second program that was written from the same rules. If a rule itself is not wise, both agree.
- Somebody who can change the whole disk can also write a new audit log that is right in itself. `audit` does not count that as a mistake of the system.

## For developers: adding something

- **A device**: one line in `DEVICES` in `lab/machine.py`.
- **Something that must come back to where it started**: one line in `books[]` in `kernel/lab.c`.
- **A new kind of load**: a function and one line in `actions[]` in `kernel/lab.c`. The programs are `lab_work` (memory, pipes, files), `lab_net` (connections) and `lab_rights` (permissions) in `kernel/user/`.
- **A new system call or permission**: one line in the list of calls in `kernel/user/lab_rights.c`, with the rule as you understand it. Do not copy it from `perm.c`.
- **A habit of a network partner**: `Neighbour` in `lab/town.py`. Something that a cable does to packets: `Cable` in `lab/net.py`.
- **A new kind of test**: a function with `(lab, seed)` and one line in `KINDS` in `lab/cases.py`. Faults go into `FAULTS` too.
- **Proof that it is noticed**: one line in `FAULTS` in `lab/planted.py`.

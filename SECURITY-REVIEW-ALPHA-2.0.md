# Security review: Alpha 2.0 kernel

This is a self-review by Claude, who also wrote the code. An independent review is still needed.

## Protections in place, each tested

| Protection | Test |
| --- | --- |
| Programs cannot read, write or run kernel memory | Each attempted from a program |
| Programs cannot reach devices, timers or privileged instructions | Each attempted from a program |
| Memory is never both writable and executable | Attempted in the kernel and in programs |
| Programs cannot see each other's memory or registers | Two copies store different values at one address |
| New programs and new memory start clean | Registers, stack, data and heap checked |
| The kernel never follows a program's pointer | Pointers are looked up and checked; 13 kinds of bad pointer tried |
| The CPU blocks accidental kernel access to program memory (PAN) | Attempted from the kernel |
| Programs can only wait for or stop their own children | Tried on every other pid |
| Memory per process is limited | Limit reached and held |
| Nothing leaks when a program ends or fails to start | 200 runs, plus a forced failure of each start-up allocation |
| Program output cannot send terminal control codes | By design: unprintable bytes become `.`. No dedicated test |

Alpha 1.5 protections (stack guards, page checks, fault reports) are kept and still tested.

## Known limits

1. **One program can fill the process table.** The limit of 16 is shared, so a hostile program can stop others from starting until it is killed.
2. **Any program can start any other program.** There are no users or permissions yet; those are planned for Alpha 3.5.
3. **Program output can imitate system messages**, because everything shares one console.
4. **Per-process TLB tags are only checked by reading the page entry.** QEMU clears its TLB on every process switch, so it cannot show a tagging mistake in action.
5. **Speculative-execution attacks** such as Spectre and Meltdown are not addressed. QEMU cannot show them.
6. **QEMU does not check stack-pointer alignment**, so that protection is switched on but untested.
7. Addresses are fixed. There is no address randomisation, stack canary or pointer authentication.
8. A kernel function with a stack frame larger than 16 KiB could jump over the guard page. No current function comes close.
9. Cache handling is untested on real hardware.
10. The console has no login. Anyone at the serial port can run every command.

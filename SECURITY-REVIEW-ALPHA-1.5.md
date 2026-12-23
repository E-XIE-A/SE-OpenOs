# Security review: Alpha 1.5 kernel

This is a self-review by Claude, who also wrote the code. An independent review is still needed.

## Protections in place, each tested

| Protection | Test |
| --- | --- |
| Code and constants cannot be written | Attempted writes fault |
| Data and constants cannot be executed | Attempted jumps fault |
| Null pointers fault | Attempted read faults |
| Stack overflow hits an unmapped guard page | Overflowed on the main stack and a thread stack |
| Pages are cleared before reuse | Every page checked |
| Double, misaligned and reserved frees are rejected | Each attempted |
| Device tree parsing is bounds-checked | 300,000 corrupted inputs under AddressSanitizer |
| Console input is length-limited | 200-character line sent |

## Known limits

1. A function with a stack frame larger than 16 KiB could jump over the guard page. No current function comes close.
2. Addresses are fixed. There is no address randomisation, stack canary or pointer authentication.
3. Everything runs with full kernel privilege. Isolation arrives with processes in Alpha 2.0.
4. The console has no login, and `crash` and `off` are open to anyone at the serial port.
5. Physical and virtual addresses are the same. Alpha 2.0 should move the kernel to high addresses before adding user processes.
6. `TPIDR_EL0` and `TPIDRRO_EL0` are used as scratch during faults. User programs will need them, so this must change in Alpha 2.0.
7. Cache handling is untested on real hardware, because QEMU does not model caches.

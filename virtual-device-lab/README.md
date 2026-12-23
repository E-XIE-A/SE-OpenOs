# SE OpenOS Virtual Device Lab — Alpha 3.0

Open `index.html` in Edge or Chrome on Windows 11. No installation, WSL, GitHub, server, or internet connection is required.

## What is implemented

- Deterministic in-memory boot state machine (`OFF`, `BOOTING`, `READY`, `RECOVERY`).
- Simulated core service startup (`init`, `console`, `settings`, `files`, `launcher`).
- A bounded 512 MB virtual memory budget and service-state accounting.
- Read-only virtual files: `/etc/os-release`, `/etc/motd`, `/proc/cpuinfo`, `/proc/meminfo`.
- Console commands: `help`, `status`, `ps`, `free`, `ls`, `cat PATH`, `reboot`, `clear`.
- Fault injection at service startup and a safe recovery cleanup path.
- Five invariant checks, with deterministic Node.js tests in `core.test.js`.

Run the automated model tests from the project root:

```sh
node --test virtual-device-lab/core.test.js
```

## Strict limitations

This is a software-behavior model. It does not execute `kernel/kernel.elf`, emulate the Apple A13, run iOS, emulate Apple secure boot, or validate real drivers. The 512 MB figure and six-core CPU text are model parameters, not measurements of a real device. Passing model tests proves only that the model behaves as specified.

## Isolation and privacy

- No network requests or external scripts.
- No localStorage, sessionStorage, IndexedDB, cookies, or filesystem writes.
- No USB, phone, backup, firmware, or physical-device access.
- State exists only in the open browser tab and resets on reload.
- The virtual filesystem is fixed and read-only.

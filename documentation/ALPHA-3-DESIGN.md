# Alpha 3.x working design

The rules in `ALPHA-2.5-DESIGN.md` still apply. In addition:

- Four areas are built in parallel: applications and windows, permissions and signing, networking, and the A13 platform study. A fifth agent reviews the merged 2.5 code.
- Own new code in new files. Keep edits to shared files small and additive.
- Give names in user programs and tests a prefix for your area (`app_`, `perm_`, `net_`, `a13_`), because merged branches share headers.
- User programs may be loaded from disk. A program file is hostile until it has been checked.
- A test must stop with a clear failure when the build fails.
- Kernel self-tests must pass with any mix of devices attached, and skip cleanly when a device is missing.
- Timer tests are sensitive to load. If only a timer check fails on a busy machine, rerun it before drawing conclusions, and say so.
- Do not update `TEST-RESULTS` or `VERSION` on a work branch.
- Never touch a phone. Never add exploit code or Apple firmware.

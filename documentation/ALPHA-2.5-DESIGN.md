# Alpha 2.5 and 3.0 working design

Rules for everyone working on this branch.

- C11, `-Wall -Wextra -Werror`, no floating point in the kernel, no copied third-party code.
- `handle.h` is the contract. Files, pipes and the console are all `struct handle_ops`.
- The kernel never follows a user pointer. Use `uvm_copy_in`, `uvm_copy_out` and `copy_user_string`.
- `irq_save` is the kernel lock (one CPU). Blocking code uses `thread_block`, loops on its condition, and must also stop waiting when the process is killed.
- Data from a disk, device or program is hostile. Check it before use.
- Every feature gets tests that run in the kernel or a user program, and planted bugs that prove those tests work.
- New system calls: add the number before `SYS_COUNT`, one dispatch line in `proc.c`, one wrapper in `user/openos.h`. Put the code in your own file.
- Never touch a real phone, and never weaken a test to make it pass.

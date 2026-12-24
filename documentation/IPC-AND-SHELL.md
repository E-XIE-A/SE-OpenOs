# Pipes, console input, shell and services

## System calls

| Call | Does |
| --- | --- |
| `pipe(int32_t out[2])` | `out[0]` reads what is written to `out[1]` |
| `spawn(name, arg, in, out)` | `in` and `out` become the child's handles 0 and 1; -1 means the same as ours. The child gets no other handle. |
| `wait(pid, flags)` | `WAIT_NOW` gives `E_AGAIN` instead of waiting |
| `procs(index, struct proc_entry *)` | One process; `E_NOENT` for an empty slot, `E_INVAL` past the last |
| `log_read(number, struct log_entry *)` | The oldest message from `number` on; returns the number to ask for next, 0 when there is no more |
| `foreground(pid)` | Lends the console to a child, takes it back with our own pid, or with 0 declares that we are a shell |

## Pipes

A pipe is one 16 KiB page. A read waits until there is data and returns what is there; it returns 0 when the pipe is empty and every writer has closed. A write waits until all of its bytes fit, up to 512 at a time, so writes of up to 512 bytes are never mixed. A write fails with `E_PIPE` when every reader has closed.

A process can have 8 live pipes that it created, even if their handles now belong to others. These pages are on top of its 4 MiB limit. If the creator ends first, a pipe lives until its last handle closes, so the whole system can never hold more than 128 pipes (16 processes with 8 handles), which is 2 MiB.

## Who gets the keyboard

Drivers call `input_push(c)` from any context, including interrupts. The line editor handles Enter, backspace and Ctrl+D.

Every process belongs to a job. A child joins its parent's job, except that each child of a shell gets its own. One job is in front. Only its processes can read the console; others wait and take nothing. Job 0 is the kernel console. When a job ends, the job that lent it the console gets it back.

- Ctrl+C stops the front job and all its descendants. If the front job is a shell at its prompt, it only clears the line.
- Ctrl+\ stops the front job and every job that lent it the console, and returns to the kernel console. A program cannot refuse this.

A shell started with `run sh &` waits for ever for input, because there is no command to bring a job to the front. Use `kill`.

## Process limits

There are 16 process slots.

- Everything descended from one program started by the kernel console, including programs whose parent has gone, can use at most 12 slots.
- The last 2 slots are only for the kernel console, however many programs run.

Both limits are reported as `E_AGAIN`. A process that is being killed cannot start another.

## Kernel log

The last 128 messages of up to 79 characters: boot steps, program faults and kills. A program that keeps crashing can push out older messages. Read it with `log`, at the kernel console or in the shell.

## Shell and services

Start the shell with `run sh`. It takes `PROGRAM [ARGUMENT] [| PROGRAM ...] [&]` with up to 6 programs in a pipeline.

- Built in: `help`, `cd`, `pwd`, `exit [STATUS]`, `history`, `source FILE` and `kill`. `kill` is not a separate program because a process may only kill its own children.
- `< FILE`, `> FILE` and `>> FILE` work on every program of a pipeline.
- `;`, `&&` and `||` join pipelines. `$?` is the last status: 137 for killed, 139 for a fault, 127 if it could not start.
- `'text'` keeps everything as it is. In `"text"` and outside quotes, `\` keeps the next character.
- A file that starts with `#!` or ends in `.sh` runs as a script, except from `/bin` and `/addons`: those may have come with somebody else's disk, and the kernel cannot check a script; `$1` to `$9` and `$#` are its words, `#` starts a comment. It stops at a line with a mistake and when a program in it is killed.
- `!!` repeats the last line, `!5` line 5 of `history`. The arrow keys do not work: the kernel's line editor does not pass them on.

A name without `/` is first looked up among the built-in programs, then in `/bin`.

The kernel accepts only absolute paths and gives a program one text as its argument. So the shell itself keeps the current directory, and makes paths absolute before it starts a program. It knows which words are paths for the supplied programs (the list `rules` in `user/sh.c`); for other programs it changes only words that start with `./` or `../`. The text can have at most 255 characters after this. Quotes are passed on, and the program's library removes them.

A program has no separate output for error messages, so with `> FILE` they end up in the file.

`run init` starts the services listed in `user/init.c` and reports every change. A service that fails is restarted after 0.5, 1, 2 and 4 seconds, and given up after 5 failures in a row. Running for 10 seconds clears the count. If `init` itself is killed with `kill`, its services keep running; Ctrl+C stops them too.

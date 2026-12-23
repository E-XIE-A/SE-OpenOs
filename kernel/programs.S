/* User programs are complete ELF files stored inside the kernel until there is a filesystem. */
.macro PROGRAM name
.section .rodata.programs, "a"
.balign 16
image_\name: .incbin "user/\name\().elf"
end_\name:
.section .rodata.names, "a"
name_\name: .asciz "\name"
.section .rodata.table, "a"
    .quad name_\name, image_\name, end_\name
.endm
.section .rodata.table, "a"
.balign 8
.global programs
programs:
PROGRAM hello
PROGRAM counter
PROGRAM spin
PROGRAM probe
PROGRAM sh
PROGRAM echo
PROGRAM cat
PROGRAM upper
PROGRAM wc
PROGRAM ps
PROGRAM sleep
PROGRAM log
PROGRAM init
PROGRAM service
PROGRAM ipctest
PROGRAM fstest
#ifdef TOOL_BUILTIN                         /* kernel-tools.elf, only for tests */
.macro TOOL names:vararg
.irp name, \names
.section .rodata.programs, "a"
.balign 16
image_tool_\name: .incbin "bin/\name"
end_tool_\name:
.section .rodata.names, "a"
name_tool_\name: .asciz "\name"
.section .rodata.table, "a"
    .quad name_tool_\name, image_tool_\name, end_tool_\name
.endr
.endm
TOOL ls, cp, mv, rm, mkdir, head, tail, grep, sort, uniq, find, hexdump, date, uptime, calc, edit, lantern, lamps, tooltest
#endif
.section .rodata.table, "a"
    .quad 0, 0, 0

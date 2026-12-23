/* The programs of user/bin inside the kernel. Only for kernel-tools.elf, see tools.mk. */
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

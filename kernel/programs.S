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
PROGRAM permtest
PROGRAM ping
PROGRAM fetch
PROGRAM serve
PROGRAM netstat
PROGRAM nettest
PROGRAM lab_work
PROGRAM lab_net
PROGRAM lab_rights
/* Programs with a window: user/app_NAME.c */
.macro APP name
.section .rodata.programs, "a"
.balign 16
image_\name: .incbin "user/app_\name\().elf"
end_\name:
.section .rodata.names, "a"
name_\name: .asciz "\name"
.section .rodata.table, "a"
    .quad name_\name, image_\name, end_\name
.endm
APP launcher
APP terminal
APP files
APP editor
APP monitor
APP settings
APP notices
APP apptest
.section .rodata.table, "a"
    .quad 0, 0, 0

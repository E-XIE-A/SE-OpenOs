ENTRY(_start)
PHDRS { all PT_LOAD FLAGS(7); }
SECTIONS
{
  . = 0x40200000;
  .text : { *(.text.boot) *(.text .text.*) *(.rodata .rodata.*) } :all
  .words : { *(.words) } :all
  .user : { *(.user) } :all
  .data : { *(.data .data.*) } :all
  .bss : { *(.bss .bss.* COMMON) . = ALIGN(16); . += 65536; stack_top = .; } :all
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

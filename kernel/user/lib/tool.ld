/* For programs on the disk. The same memory layout as user.ld, without the padding in the file. */
ENTRY(_start)
PHDRS { text PT_LOAD FLAGS(5); rodata PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); }
SECTIONS
{
  . = 0x400000;
  .text : { *(.text.start) *(.text .text.*) } :text
  . = ALIGN(16384);
  .rodata : { *(.rodata .rodata.*) } :rodata
  . = ALIGN(16384);
  .data : { *(.data .data.*) } :data
  .bss : { *(.bss .bss.* COMMON) } :data
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

ENTRY(_start)
PHDRS { text PT_LOAD FLAGS(5); rodata PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); }
SECTIONS
{
  . = 0x400000;
  .text : { *(.text.start) *(.text .text.*) } :text
  .rodata : ALIGN(16384) { *(.rodata .rodata.*) } :rodata
  . = ALIGN(16384);         /* also when .data is empty: .bss must not share the page above */
  .data : { *(.data .data.*) } :data
  .bss : { *(.bss .bss.* COMMON) } :data
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

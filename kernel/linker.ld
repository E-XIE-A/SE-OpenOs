/* Generic QEMU virt RAM load address. Never use this as an iPhone memory map.

 * The kernel is linked in the upper half and loaded at 0x40200000.
 * 0x40000000-0x401fffff is left free because QEMU puts the device tree there. */
KERNEL_BASE = 0xfffffff000000000;
_start_physical = _start - KERNEL_BASE;
ENTRY(_start_physical)
PHDRS
{
  text   PT_LOAD FLAGS(5); /* R | X */
  rodata PT_LOAD FLAGS(4); /* R */
  data   PT_LOAD FLAGS(6); /* R | W */
  stack  PT_GNU_STACK FLAGS(6);
}
SECTIONS
{
  . = KERNEL_BASE + 0x40200000;
  __kernel_start = .;
  .text : AT(ADDR(.text) - KERNEL_BASE) { KEEP(*(.text.boot)) *(.text .text.*) . = ALIGN(16384); } :text
  __text_end = .;
  __rodata_start = .;
  .rodata : AT(ADDR(.rodata) - KERNEL_BASE) ALIGN(16384) { *(.rodata .rodata.*) . = ALIGN(16384); } :rodata
  __rodata_end = .;
  __data_start = .;
  .data : AT(ADDR(.data) - KERNEL_BASE) ALIGN(16384) { *(.data .data.*) . = ALIGN(16); } :data
  .bss (NOLOAD) : AT(ADDR(.bss) - KERNEL_BASE) ALIGN(16384) {
    __bss_start = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(16384);
    __boot_guard = .;  . += 16384;
    __stack_bottom = .; . += 65536; __stack_top = .;
    __fault_guard = .; . += 16384;
    . += 16384; __fault_stack_top = .;
    __bss_end = .;
  } :data
  __kernel_end = .;
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}

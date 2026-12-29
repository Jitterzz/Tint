/* Tint: the worker is one flat, position independent block of code. It must
 * not need relocations or writable data, because it is copied as it is. */
ENTRY(tint_entry)
SECTIONS
{
  . = 0;
  .text : {
    *(.text.entry)
    *(.text .text.*)
    . = ALIGN(16);
    *(.rodata .rodata.*)
  }
  .got : { *(.got .got.*) }
  .data : { *(.data .data.*) }
  .bss : { *(.bss .bss.*) *(COMMON) }
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.debug*) *(.llvm*) }
}
ASSERT(SIZEOF(.got) == 0, "the worker must not use a GOT")
ASSERT(SIZEOF(.data) == 0, "the worker must not have writable data")
ASSERT(SIZEOF(.bss) == 0, "the worker must not have writable data")
ASSERT(SIZEOF(.text) <= 0x4000, "the worker must fit in one page")

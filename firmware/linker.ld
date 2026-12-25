MEMORY
{
  FLASH (rx) : ORIGIN = 0x08002800, LENGTH = 0xD800
  RAM  (rwx) : ORIGIN = 0x20000000, LENGTH = 0x1A20
}
SECTIONS
{
  .vectors : { KEEP(*(.vectors)) } > FLASH
  .text : { *(.text*) } > FLASH
  .rodata : { *(.rodata*) } > FLASH
  .data : { *(.data*) } > RAM AT > FLASH
  .bss : { *(.bss*) *(COMMON) } > RAM
  _estack = 0x20001A20;
}

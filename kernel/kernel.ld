ENTRY(KernelMain)

KERNEL_BASE = 0xffffffff80000000;
KERNEL_PHYS = 0x100000;

SECTIONS {
  . = KERNEL_BASE + KERNEL_PHYS;

  .text : AT(ADDR(.text) - KERNEL_BASE) {
    *(.text .text.*)
  }

  . = ALIGN(4096);
  .rodata : AT(ADDR(.rodata) - KERNEL_BASE) {
    *(.rodata .rodata.*)
  }

  . = ALIGN(4096);
  .data : AT(ADDR(.data) - KERNEL_BASE) {
    *(.data .data.*)
  }

  .bss : AT(ADDR(.bss) - KERNEL_BASE) {
    *(.bss .bss.*) *(COMMON)
  }

  /DISCARD/ : {
    *(.comment) *(.eh_frame) *(.note.*)
  }
}

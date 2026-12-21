bits 64
section .rodata
align 16
global unifont_table
unifont_table:
    incbin "kernel/graphics/font/unifont.bin"

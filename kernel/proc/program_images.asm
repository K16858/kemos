; 組み込みユーザプログラムのELFイメージ(user/build/*.elf)
bits 64
section .rodata

%macro PROGRAM 1
align 16
global prog_%1_start
global prog_%1_end
prog_%1_start:
    %defstr file_name %1
    %strcat file_path file_name, ".elf"
    incbin file_path
prog_%1_end:
%endmacro

PROGRAM hello
PROGRAM fault
PROGRAM sleeper
PROGRAM spin
PROGRAM ask
PROGRAM fpu
PROGRAM cat
PROGRAM ls
PROGRAM writefile
PROGRAM launch
PROGRAM mkdir
PROGRAM rm
PROGRAM tail
PROGRAM fsloop
PROGRAM errtest
PROGRAM nicdrv
PROGRAM e1000d
PROGRAM rtl8168d
PROGRAM httpget
PROGRAM svcdemo
PROGRAM libctest
PROGRAM shellrun
PROGRAM cfgtest
PROGRAM sockfault
PROGRAM edit
PROGRAM termtest
PROGRAM iobench
PROGRAM cwdtest
PROGRAM yes
PROGRAM head
PROGRAM wc
PROGRAM more
PROGRAM grep
PROGRAM sort
PROGRAM find
PROGRAM du
PROGRAM ksh
PROGRAM trusttest
PROGRAM agent

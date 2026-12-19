; syscall/sysret の入口と、特権レベル3への最初の突入
;
; 単一コア前提で swapgs は使わない。SYSCALL は RSP を切り替えないので、
; FMASK で IF を落としたまま、ユーザRSPを大域変数へ退避してからすぐ現在タスクの
; カーネルスタック(g_kernel_stack_top)へ移り、ユーザRSPをそのスタックへ積み直す。
; 割り込みを許可するのはその後なので、大域変数は他タスクに上書きされない。
bits 64
section .text

extern SyscallDispatch
extern g_kernel_stack_top

; cpu/segment.hpp の kUserSS / kUserCS と一致させる
USER_SS equ (3 << 3) | 3
USER_CS equ (4 << 3) | 3

; SyscallFrame (proc/syscall.cpp) と同じ並びで、低アドレスから r9 ... ユーザRSP
global SyscallEntry
align 16
SyscallEntry:
    mov [rel g_syscall_user_rsp], rsp
    mov rsp, [rel g_kernel_stack_top]
    push qword [rel g_syscall_user_rsp]
    push rcx
    push r11
    push rax
    push rdi
    push rsi
    push rdx
    push r10
    push r8
    push r9

    mov rdi, rsp
    sti
    call SyscallDispatch
    cli

    pop r9
    pop r8
    pop r10
    pop rdx
    pop rsi
    pop rdi
    pop rax
    pop r11
    pop rcx
    pop rsp
    o64 sysret

; [[noreturn]] void EnterUserMode(uint64_t rip, uint64_t rsp);
global EnterUserMode
EnterUserMode:
    push qword USER_SS
    push rsi
    push qword 0x202
    push qword USER_CS
    push rdi
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor esi, esi
    xor edi, edi
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq

section .bss
align 8
g_syscall_user_rsp: resq 1

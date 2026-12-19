; System V AMD64 ABI helpers for freestanding kernel

bits 64
section .text

global LoadIDT
global IntHandlerInt40
global IntHandlerTimer
global IntHandlerKeyboard
global IntHandlerSpurious
extern IntHandlerInt40_C
extern IntHandlerTimer_C
extern IntHandlerKeyboard_C
extern ExceptionHandler_C
extern DynamicInterruptDispatch

; void LoadIDT(uint16_t limit, void* offset);
; rdi = limit, rsi = offset
LoadIDT:
    push rbp
    mov rbp, rsp
    sub rsp, 10
    mov [rsp], di
    mov [rsp + 2], rsi
    lidt [rsp]
    add rsp, 10
    pop rbp
    ret

; void LoadGDT(uint16_t limit, void* offset);
global LoadGDT
LoadGDT:
    push rbp
    mov rbp, rsp
    sub rsp, 10
    mov [rsp], di
    mov [rsp + 2], rsi
    lgdt [rsp]
    add rsp, 10
    pop rbp
    ret

; void SetCSSS(uint16_t cs, uint16_t ss);
global SetCSSS
SetCSSS:
    push rbp
    mov rbp, rsp
    mov ss, si
    mov rax, .next
    push rdi
    push rax
    o64 retf
.next:
    mov rsp, rbp
    pop rbp
    ret

; void SetDSAll(uint16_t value);
global SetDSAll
SetDSAll:
    mov ds, di
    mov es, di
    mov fs, di
    mov gs, di
    ret

; void LoadTR(uint16_t selector);
global LoadTR
LoadTR:
    ltr di
    ret

; Software interrupt stub for vector 0x40 (no error code)
align 16
IntHandlerInt40:
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11

    call IntHandlerInt40_C

    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    iretq

align 16
IntHandlerTimer:
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11

    mov rdi, [rsp + 11 * 8 + 8]
    call IntHandlerTimer_C

    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    iretq

align 16
IntHandlerKeyboard:
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11

    call IntHandlerKeyboard_C

    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    iretq

align 16
IntHandlerSpurious:
    iretq

; void IoOut8(uint16_t addr, uint8_t data);
; rdi = addr, rsi = data
global IoOut8
IoOut8:
    mov dx, di
    mov al, sil
    out dx, al
    ret

; uint8_t IoIn8(uint16_t addr);
; rdi = addr, return al
global IoIn8
IoIn8:
    mov dx, di
    in al, dx
    ret

; uint16_t IoIn16(uint16_t addr);
global IoIn16
IoIn16:
    mov dx, di
    in ax, dx
    ret

; void IoOut16(uint16_t addr, uint16_t data);
global IoOut16
IoOut16:
    mov dx, di
    mov ax, si
    out dx, ax
    ret

; void IoOut32(uint16_t addr, uint32_t data);
global IoOut32
IoOut32:
    mov dx, di
    mov eax, esi
    out dx, eax
    ret

; uint32_t IoIn32(uint16_t addr);
global IoIn32
IoIn32:
    mov dx, di
    in eax, dx
    ret

; void LoadCR3(uint64_t value);
; rdi = value
global LoadCR3
LoadCR3:
    mov cr3, rdi
    ret

; uint64_t GetCR3(void);
global GetCR3
GetCR3:
    mov rax, cr3
    ret

; uint64_t GetCR2(void);
global GetCR2
GetCR2:
    mov rax, cr2
    ret

%macro EXCEPTION_STUB 2
ExceptionStub%1:
%if %2 == 0
    push qword 0
%endif
    push qword %1
    jmp ExceptionCommon
%endmacro

ExceptionCommon:
    pop rdi
    pop rsi
    mov rdx, [rsp]
    mov rcx, [rsp + 8]
    mov r8, [rsp + 16]
    mov r9, [rsp + 24]
    and rsp, -16
    call ExceptionHandler_C

%assign i 0
%rep 32
%if i == 8 || i == 10 || i == 11 || i == 12 || i == 13 || i == 14 || i == 17 || i == 21 || i == 29 || i == 30
EXCEPTION_STUB i, 1
%else
EXCEPTION_STUB i, 0
%endif
%assign i i+1
%endrep

%macro DYNAMIC_STUB 1
DynamicStub%1:
    push qword %1
    jmp DynamicCommon
%endmacro

DynamicCommon:
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11

    mov rdi, [rsp + 88]
    sub rsp, 8
    call DynamicInterruptDispatch
    add rsp, 8

    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    add rsp, 8
    iretq

%assign i 0x50
%rep 0xa0
DYNAMIC_STUB i
%assign i i+1
%endrep

section .rodata
align 8
global DynamicStubs
DynamicStubs:
%assign i 0x50
%rep 0xa0
    dq DynamicStub %+ i
%assign i i+1
%endrep

global ExceptionStubs
ExceptionStubs:
%assign i 0
%rep 32
    dq ExceptionStub %+ i
%assign i i+1
%endrep

; void SwitchContext(Task* from, Task* to);
; rdi = from, rsi = to. Task::rsp must be the first member.
global SwitchContext
SwitchContext:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    pushfq
    mov [rdi], rsp
    mov rsp, [rsi]
    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

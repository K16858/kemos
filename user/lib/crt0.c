// SysV ABI の初期スタック: [rsp]=argc, [rsp+8]=argv[0..argc-1], NULL, envp(NULL)
__asm__(
    ".globl _start\n"
    "_start:\n"
    "  xor %ebp, %ebp\n"
    "  mov (%rsp), %rdi\n"
    "  lea 8(%rsp), %rsi\n"
    "  and $-16, %rsp\n"
    "  call main\n"
    "  mov %eax, %edi\n"
    "  call exit\n");

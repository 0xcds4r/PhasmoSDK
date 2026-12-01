// SysV -> Microsoft x64 call shims.
//
// The game is a Windows PE running inside Wine, so its exported functions obey
// the Microsoft calling convention (rcx, rdx, r8, r9 + 32 bytes of shadow
// space), while this layer is ordinary Linux code (rdi, rsi, rdx, rcx). These
// shims translate the registers so the layer can call il2cpp directly.
//
// Only integer/pointer arguments are supported, which covers every il2cpp and
// Unity entry point used here (vector results are written through pointers).

    .text

// uint64_t win_call0(void *fn)
    .globl win_call0
    .type win_call0, @function
win_call0:
    mov %rdi, %rax
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call0, .-win_call0

// uint64_t win_call1(void *fn, uint64_t a)
    .globl win_call1
    .type win_call1, @function
win_call1:
    mov %rdi, %rax
    mov %rsi, %rcx
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call1, .-win_call1

// uint64_t win_call2(void *fn, uint64_t a, uint64_t b)
    .globl win_call2
    .type win_call2, @function
win_call2:
    mov %rdi, %rax
    mov %rsi, %rcx
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call2, .-win_call2

// uint64_t win_call3(void *fn, uint64_t a, uint64_t b, uint64_t c)
    .globl win_call3
    .type win_call3, @function
win_call3:
    mov %rdi, %rax
    mov %rcx, %r8
    mov %rsi, %rcx
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call3, .-win_call3

// uint64_t win_call4(void *fn, uint64_t a, uint64_t b, uint64_t c, uint64_t d)
    .globl win_call4
    .type win_call4, @function
win_call4:
    mov %rdi, %rax
    mov %r8, %r9        // d -> r9
    mov %rcx, %r8       // c -> r8
    mov %rsi, %rcx      // a
    // rdx already holds b
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call4, .-win_call4

    .section .note.GNU-stack,"",@progbits

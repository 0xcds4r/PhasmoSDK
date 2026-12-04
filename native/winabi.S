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

// uint64_t win_call_v3(void *fn, uint64_t object, const float *value)
// Calls a member taking a Vector3 by value (MS ABI: first eightbyte in xmm0,
// second in xmm1).
    .globl win_call_v3
    .type win_call_v3, @function
win_call_v3:
    mov %rdi, %rax
    mov %rsi, %rcx
    movq (%rdx), %xmm0
    movss 8(%rdx), %xmm1
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call_v3, .-win_call_v3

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

// uint64_t win_call6(void *fn, a, b, c, d, e, f)
// Microsoft x64 passes arguments 5 and 6 on the stack, after 32 bytes of
// shadow space.
    .globl win_call6
    .type win_call6, @function
win_call6:
    push %rbp
    mov %rsp, %rbp
    mov %rdi, %rax
    sub $0x40, %rsp
    mov %r9, 0x20(%rsp)      // e
    mov 16(%rbp), %r10       // f (7th SysV argument)
    mov %r10, 0x28(%rsp)
    mov %r8, %r9             // d
    mov %rcx, %r8            // c
    mov %rsi, %rcx           // a
    call *%rax
    leave
    ret
    .size win_call6, .-win_call6

// Entry point for a thread created with kernel32!CreateThread: the Windows
// loader calls it with the Microsoft convention, then it calls the SysV
// function stored in win_thread_target.
    .globl win_thread_entry
    .type win_thread_entry, @function
win_thread_entry:
    mov %rcx, %rdi
    mov win_thread_target@GOTPCREL(%rip), %rax
    mov (%rax), %rax
    sub $8, %rsp
    call *%rax
    add $8, %rsp
    xor %eax, %eax
    ret
    .size win_thread_entry, .-win_thread_entry

    .data
    .globl win_thread_target
    .type win_thread_target, @object
    .size win_thread_target, 8
win_thread_target:
    .quad 0

    .section .note.GNU-stack,"",@progbits

// float win_call1_f(void *fn, uint64_t obj)
// Instance getter with no arguments: this in rcx, float result in xmm0 (same in
// both ABIs).
    .globl win_call1_f
    .type win_call1_f, @function
win_call1_f:
    mov %rdi, %rax
    mov %rsi, %rcx
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call1_f, .-win_call1_f

// void win_call2_f(void *fn, uint64_t obj, float value)
// Instance setter: this in rcx, the float goes to xmm1 under the MS ABI.
    .globl win_call2_f
    .type win_call2_f, @function
win_call2_f:
    mov %rdi, %rax
    mov %rsi, %rcx
    movss %xmm0, %xmm1
    sub $0x28, %rsp
    call *%rax
    add $0x28, %rsp
    ret
    .size win_call2_f, .-win_call2_f

// Detour stub for Camera.Render.
//
// The Windows x64 calling convention passes `this` in rcx, so the camera
// pointer is captured at the very first instruction. rax is preserved around
// the store so the original code still sees a clean register file, and the
// trampoline continues with the instructions that were copied out of the
// prologue.

    .text

    .globl camera_hook
    .type camera_hook, @function
camera_hook:
    push %rax
    mov camera_hook_value@GOTPCREL(%rip), %rax
    mov %rcx, (%rax)
    pop %rax
    mov camera_hook_trampoline@GOTPCREL(%rip), %rax
    jmp *(%rax)
    .size camera_hook, .-camera_hook

    .data
    .globl camera_hook_value
    .type camera_hook_value, @object
    .size camera_hook_value, 8
camera_hook_value:
    .quad 0

    .globl camera_hook_trampoline
    .type camera_hook_trampoline, @object
    .size camera_hook_trampoline, 8
camera_hook_trampoline:
    .quad 0

    .section .note.GNU-stack,"",@progbits

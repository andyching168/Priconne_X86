// SPDX-License-Identifier: MIT
// Generic AAPCS64 native call dispatcher for jni_fake's invoke_guest_native callback.
//
// void jni_invoke_a64_raw(
//     void*           fn_ptr,      // x0
//     const uint64_t* x_regs,      // x1 (8 entries -> x0..x7)
//     const uint64_t* d_regs,      // x2 (8 entries -> d0..d7)
//     const uint64_t* stack_args,  // x3 (n_stack entries -> [sp, #0..])
//     size_t          n_stack,     // x4
//     uint64_t*       out_x0,      // x5
//     uint64_t*       out_d0       // x6
// );

.text
.align 4
.global jni_invoke_a64_raw
.type jni_invoke_a64_raw, %function
jni_invoke_a64_raw:
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]

    mov x21, x0     // fn_ptr
    mov x9,  x1     // x_regs
    mov x10, x2     // d_regs
    mov x19, x5     // out_x0
    mov x20, x6     // out_d0

    // Allocate 16-byte aligned stack space for overflow args if n_stack > 0
    cbz x4, .Lload_regs
    add x11, x4, #1
    bic x11, x11, #1
    lsl x11, x11, #3
    sub sp, sp, x11
    mov x12, sp
    mov x13, x3
    mov x14, x4
.Lcopy_stack:
    ldr x15, [x13], #8
    str x15, [x12], #8
    subs x14, x14, #1
    b.ne .Lcopy_stack

.Lload_regs:
    ldp d0, d1, [x10, #0]
    ldp d2, d3, [x10, #16]
    ldp d4, d5, [x10, #32]
    ldp d6, d7, [x10, #48]

    ldp x0, x1, [x9, #0]
    ldp x2, x3, [x9, #16]
    ldp x4, x5, [x9, #32]
    ldp x6, x7, [x9, #48]

    blr x21

    cbz x19, .Lstore_d0
    str x0, [x19]
.Lstore_d0:
    cbz x20, .Lepilogue
    str d0, [x20]

.Lepilogue:
    mov sp, x29
    ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x29, x30, [sp], #48
    ret
.size jni_invoke_a64_raw, .-jni_invoke_a64_raw

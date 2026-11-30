/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Native -> HLE trampolines (see hle_adapter.h). Offsets below are checked by _Static_asserts in hle_adapter.c. */

#define POOL        2048
#define CPU_SIZE    904
#define FRAME       (24 + CPU_SIZE)  /* x29, x30, 8 bytes of padding, then the CPU: 928, a multiple of 16 */
#define CPU_OFF     24               /* puts CPU.v (280) on a 16-byte boundary for q-register loads and stores */
#define OFF_X(n)    (CPU_OFF + 8 * (n))
#define OFF_V(n)    (CPU_OFF + 280 + 16 * (n))
#define OFF_TPIDR   (CPU_OFF + 800)

    .text
    .align 4

/* POOL entries of 8 bytes: x16 = slot index, then the common stub. x16/x17 are the call-scratch registers. */
    .global hle_adapter_tramp_base
    .type hle_adapter_tramp_base, %object
hle_adapter_tramp_base:
    .set idx, 0
    .rept POOL
    mov x16, #idx
    b hle_adapter_stub
    .set idx, idx + 1
    .endr
    .global hle_adapter_tramp_end
hle_adapter_tramp_end:

    .align 4
    .type hle_adapter_stub, %function
hle_adapter_stub:
    .cfi_startproc
    sub sp, sp, #FRAME
    .cfi_def_cfa_offset FRAME
    stp x29, x30, [sp]
    .cfi_offset 29, -FRAME
    .cfi_offset 30, -FRAME + 8
    mov x29, sp
    .cfi_def_cfa_register 29

    /* x17 = &hle_adapter_slots[x16] */
    adrp x17, hle_adapter_slots
    add x17, x17, :lo12:hle_adapter_slots
    add x17, x17, x16, lsl #4

    /* zero the whole CPU (x0-x7 and q0-q7 are untouched: x9-x10 only) */
    add x9, sp, #CPU_OFF
    mov x10, #(CPU_SIZE / 16)
1:  stp xzr, xzr, [x9], #16
    subs x10, x10, #1
    b.ne 1b
    str xzr, [x9]                    /* CPU_SIZE is 8 more than a multiple of 16 */

    /* arguments */
    stp x0, x1, [sp, #OFF_X(0)]
    stp x2, x3, [sp, #OFF_X(2)]
    stp x4, x5, [sp, #OFF_X(4)]
    stp x6, x7, [sp, #OFF_X(6)]
    str x8, [sp, #OFF_X(8)]
    ldp x9, x10, [sp]                /* the caller's x29, x30 */
    stp x9, x10, [sp, #OFF_X(29)]
    add x9, sp, #FRAME               /* the caller's SP: its stack arguments start here */
    str x9, [sp, #OFF_X(31)]
    stp q0, q1, [sp, #OFF_V(0)]
    stp q2, q3, [sp, #OFF_V(2)]
    stp q4, q5, [sp, #OFF_V(4)]
    stp q6, q7, [sp, #OFF_V(6)]
    mrs x9, tpidr_el0
    str x9, [sp, #OFF_TPIDR]

    /* handler(&cpu, data) */
    ldp x16, x1, [x17]
    add x0, sp, #CPU_OFF
    blr x16

    /* results */
    ldp x0, x1, [sp, #OFF_X(0)]
    ldr q0, [sp, #OFF_V(0)]
    ldp x29, x30, [sp]
    add sp, sp, #FRAME
    .cfi_def_cfa_offset 0
    ret
    .cfi_endproc
    .size hle_adapter_stub, . - hle_adapter_stub

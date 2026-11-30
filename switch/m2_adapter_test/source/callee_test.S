/* SPDX-License-Identifier: GPL-3.0-or-later */
/* void m2a_callee_saved_check(void* fn, uint64_t out[20]): sets x19-x28 and d8-d15, calls fn(), stores what they hold
   afterwards in out[0..17], and SP and x29 before/after in out[18], out[19] as (sp_before ^ sp_after) and
   (fp_before ^ fp_after) (both 0 when preserved). Itself AAPCS64-clean. */
    .text
    .global m2a_callee_saved_check
    .type m2a_callee_saved_check, %function
m2a_callee_saved_check:
    stp x29, x30, [sp, #-160]!
    mov x29, sp
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    stp x27, x28, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    mov x9, x1                  /* out */
    mov x10, x0                 /* fn */
    mov x11, sp
    mov x12, x29
    movz x19, #0x1913
    movz x20, #0x1a14
    movz x21, #0x1b15
    movz x22, #0x1c16
    movz x23, #0x1d17
    movz x24, #0x1e18
    movz x25, #0x1f19
    movz x26, #0x201a
    movz x27, #0x211b
    movz x28, #0x221c
    movz x13, #0xd8
    fmov d8, x13
    movz x13, #0xd9
    fmov d9, x13
    movz x13, #0xda
    fmov d10, x13
    movz x13, #0xdb
    fmov d11, x13
    movz x13, #0xdc
    fmov d12, x13
    movz x13, #0xdd
    fmov d13, x13
    movz x13, #0xde
    fmov d14, x13
    movz x13, #0xdf
    fmov d15, x13
    /* x9-x13 are caller-saved: park what we need in the frame's padding-free slots via callee-saved copies */
    stp x9, x11, [sp, #-32]!    /* out, sp_before */
    stp x12, xzr, [sp, #16]     /* fp_before */
    blr x10
    ldp x9, x11, [sp]
    ldp x12, xzr, [sp, #16]
    add sp, sp, #32
    mov x13, sp
    eor x11, x11, x13
    eor x12, x12, x29
    stp x19, x20, [x9, #0]
    stp x21, x22, [x9, #16]
    stp x23, x24, [x9, #32]
    stp x25, x26, [x9, #48]
    stp x27, x28, [x9, #64]
    fmov x13, d8
    fmov x14, d9
    stp x13, x14, [x9, #80]
    fmov x13, d10
    fmov x14, d11
    stp x13, x14, [x9, #96]
    fmov x13, d12
    fmov x14, d13
    stp x13, x14, [x9, #112]
    fmov x13, d14
    fmov x14, d15
    stp x13, x14, [x9, #128]
    stp x11, x12, [x9, #144]
    ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x23, x24, [sp, #48]
    ldp x25, x26, [sp, #64]
    ldp x27, x28, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    ldp x29, x30, [sp], #160
    ret
    .size m2a_callee_saved_check, . - m2a_callee_saved_check

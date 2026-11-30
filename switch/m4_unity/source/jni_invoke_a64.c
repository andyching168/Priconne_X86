// SPDX-License-Identifier: MIT
// Marshal JNI jf_value arguments according to a JNI method signature and call native AArch64 guest code.

#include "bionic.h"
#include "jni_fake.h"
#include "jni_varargs_nx.h"

#include <stdint.h>
#include <string.h>

extern void jni_invoke_a64_raw(
    void*           fn_ptr,
    const uint64_t* x_regs,
    const uint64_t* d_regs,
    const uint64_t* stack_args,
    size_t          n_stack,
    uint64_t*       out_x0,
    uint64_t*       out_d0
);

int32_t jni_invoke_guest_a64(
    void*           fn_ptr,
    void*           env,
    void*           this_or_class,
    const char*     signature,
    const jf_value* args,
    int32_t         argc,
    jf_value*       ret_out
) {
    if (!fn_ptr || !signature || signature[0] != '(') return -1;

    // Ensure the calling thread has bionic TLS (TPIDR_EL0) installed before entering guest code.
    bionic_thread_attach();

    uint64_t x_regs[8] = { 0 };
    uint64_t d_regs[8] = { 0 };
    uint64_t stack_args[32];
    size_t xi = 0, di = 0, si = 0;

    x_regs[xi++] = (uint64_t)(uintptr_t)jni_fake_nx_get_env();
    x_regs[xi++] = (uint64_t)(uintptr_t)this_or_class;

    const char* p = signature + 1;
    int32_t ai = 0;
    while (*p && *p != ')') {
        char ty = *p;
        if (ty == 'L') {
            while (*p && *p != ';') p++;
            if (*p == ';') p++;
        } else if (ty == '[') {
            while (*p == '[') p++;
            if (*p == 'L') {
                while (*p && *p != ';') p++;
                if (*p == ';') p++;
            } else if (*p) {
                p++;
            }
        } else {
            p++;
        }

        jf_value v;
        memset(&v, 0, sizeof v);
        if (args && ai < argc) v = args[ai];
        ai++;

        if (ty == 'F') {
            uint32_t bits = 0;
            memcpy(&bits, &v.f, 4);
            if (di < 8)
                d_regs[di++] = (uint64_t)bits;
            else if (si < 32)
                stack_args[si++] = (uint64_t)bits;
        } else if (ty == 'D') {
            uint64_t bits = 0;
            memcpy(&bits, &v.d, 8);
            if (di < 8)
                d_regs[di++] = bits;
            else if (si < 32)
                stack_args[si++] = bits;
        } else {
            uint64_t val = 0;
            switch (ty) {
                case 'Z': val = (uint64_t)v.z; break;
                case 'B': val = (uint64_t)(int64_t)v.b; break;
                case 'C': val = (uint64_t)v.c; break;
                case 'S': val = (uint64_t)(int64_t)v.s; break;
                case 'I': val = (uint64_t)(int64_t)v.i; break;
                case 'J': val = (uint64_t)v.j; break;
                default:  val = (uint64_t)(uintptr_t)v.l; break;
            }
            if (xi < 8)
                x_regs[xi++] = val;
            else if (si < 32)
                stack_args[si++] = val;
        }
    }

    char ret_ty = (*p == ')') ? p[1] : 'V';

    uint64_t out_x0 = 0, out_d0 = 0;
    jni_invoke_a64_raw(fn_ptr, x_regs, d_regs, stack_args, si, &out_x0, &out_d0);

    if (ret_out) {
        memset(ret_out, 0, sizeof *ret_out);
        switch (ret_ty) {
            case 'V': break;
            case 'Z': ret_out->z = (jf_boolean)(out_x0 & 0xff); break;
            case 'B': ret_out->b = (jf_byte)(out_x0 & 0xff); break;
            case 'C': ret_out->c = (jf_char)(out_x0 & 0xffff); break;
            case 'S': ret_out->s = (jf_short)(out_x0 & 0xffff); break;
            case 'I': ret_out->i = (jf_int)(out_x0 & 0xffffffffu); break;
            case 'J': ret_out->j = (jf_long)out_x0; break;
            case 'F': {
                uint32_t bits = (uint32_t)(out_d0 & 0xffffffffu);
                memcpy(&ret_out->f, &bits, 4);
                break;
            }
            case 'D':
                memcpy(&ret_out->d, &out_d0, 8);
                break;
            default:
                ret_out->l = (jf_object)(uintptr_t)out_x0;
                break;
        }
    }
    return 0;
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// wscpu.c: the WonderSwan's CPU, a NEC V30MZ (an 80186 without its
// peripherals, most instructions one cycle): its flags, its tables and a
// slice of it. The instructions are in wsops.c.
#include "ws.h"

#include <string.h>

uint32_t ws_flags(void) {
    ws_t *const c = &ws;
    return 0xF002u | c->cf | ws_parity(c->res) | (c->af & 0x10) | ((uint16_t)c->res == 0 ? 0x40u : 0) | (c->res < 0 ? 0x80u : 0) | (uint32_t)c->tflag << 8 |
           (uint32_t)c->iflag << 9 | (uint32_t)c->dflag << 10 | (((c->of >> 15) ^ (c->of >> 16)) & 1u) << 11;
}

void ws_flags_set(uint32_t f) {
    ws_t *const c = &ws;
    c->cf = f & 1;
    c->af = f & 0x10;
    c->of = (f >> 11 & 1) << 15;
    uint32_t r = f & 0x40 ? 0 : 1;                      // bits 0-15: zero or not
    if (((f & 0x40) != 0) != ((f & 4) != 0)) r |= 0x10000;   // the parity as asked (1 is odd, 0 even)
    if (f & 0x80) r |= 0x80000000u;
    c->res = (int32_t)r;
    c->tflag = f >> 8 & 1;
    c->iflag = f >> 9 & 1;
    c->dflag = f >> 10 & 1;
}

// into the instructions, that run until the slice's cycles are used up
static inline void go(ws_op_t f, ws_t *c, const uint8_t *pc, int32_t icount, const uint32_t *bp) {
#if defined(__arm__)
    register ws_t *r0 __asm__("r0") = c;
    register const uint8_t *r1 __asm__("r1") = pc;
    register int32_t r2 __asm__("r2") = icount;
    register const uint32_t *r3 __asm__("r3") = bp;
    register ws_op_t ip __asm__("ip") = f;
    __asm__ volatile("blx %[f]" : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3), [f] "+r"(ip) : : "r4", "r5", "r6", "r8", "r9", "lr", "cc", "memory",
                     "s0", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8", "s9", "s10", "s11", "s12", "s13", "s14", "s15");
#else
    f(c, pc, icount, bp);
#endif
}

void WS_HOT ws_cpu_run(int32_t cycles) {
    ws_t *const c = &ws;
    int32_t icount = c->icount + cycles;
    const uint32_t *const bp = c->base;
    const uint8_t *pc;

    c->loop_pc = NULL;                                  // (a loop's reads can change between slices)
    if (icount <= 0) {
        c->icount = icount;
        return;
    }
    if (c->halted) {
        if (!c->irq && !WS_MAME) {                      // (MAME's goes on at the next line, whatever waits)
            c->idle += (uint32_t)icount;
            c->icount = 0;
            return;
        }
        c->halted = 0;
    }
    const uint32_t a = c->base[CS] + c->ip;
    pc = c->page[a >> 16] + a;
    c->csb = pc - c->ip;
    if (c->irq && c->iflag) go(ws_op_irq, c, pc, icount, bp);
    else {
#ifdef WS_TRACE
        ws_trace(c->s[CS], c->ip, pc, icount);
#endif
        const uint32_t op = *pc++;
        go(c->op[op], c, pc, icount, bp);
    }
}

void ws_cpu_init(void) {
    memcpy(ws.op, ws_ops, sizeof ws.op);
    static const uint8_t A[8] = {BX, BX, BP, BP, RZERO, RZERO, BP, BX};
    static const uint8_t B[8] = {SI, DI, SI, DI, SI, DI, RZERO, RZERO};
    for (int m = 0; m < 256; m++) {
        const int mod = m >> 6, reg = m >> 3 & 7, rm = m & 7;
        uint32_t a = (uint32_t)A[rm] * 2, seg = rm == 2 || rm == 3 || rm == 6 ? SS : DS, disp = mod == 1 ? 1 : mod == 2 ? 2 : 0;
        if (mod == 0 && rm == 6) a = RZERO * 2, seg = DS, disp = 2;
        ws.mr[m].ad = a | (uint32_t)B[rm] * 2 << 8 | seg << 18 | (uint32_t)(rm < 4) << 24 | disp << 25;
        ws.mr[m].rg = (uint32_t)((reg & 3) * 2 + (reg >> 2)) | (uint32_t)reg * 2 << 8 | (uint32_t)((rm & 3) * 2 + (rm >> 2)) << 16 | (uint32_t)rm * 2 << 24;
    }
}

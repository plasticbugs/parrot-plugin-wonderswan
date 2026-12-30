// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// wsops.c: the V30MZ's instructions, written for the cart's M33 from the
// chip's documentation. Their results, flags and cycles were checked against
// MAME 0.288's v30mz an instruction at a time (test/README.md).
//
// How they go fast:
// - The program counter is a pointer into the ROM or the RAM.
// - The flags are kept as the last result and worked out when asked for.
// - A segment prefix takes PFX off the cycles left, so the one test each
//   instruction ends with also finds it, and costs the rest nothing.
// - A short loop that only reads and tests is taken to the end of the slice
//   at once. Nothing changes under it before then.
// - The cart's build gives this file alone r4-r6, r8 and r9 to use without
//   saving them (-fcall-used-r4 and so on in CMakeLists.txt). So nothing
//   here but ws_ops and ws_op_irq may be called from another file, and those
//   only through ws_cpu_run() (wscpu.c), which knows.
#include "ws.h"

#include <string.h>

#ifndef WS_SKIP                         // 0: every turn of a wait loop is run (the tests' check of the skipping)
#define WS_SKIP 1
#endif
#define WS_IRQ_T (WS_MAME ? 2 : 25)     // cycles an interrupt takes to start

// A conditional jump that is taken: 4 cycles by NEC's manual. MAME 0.288
// has 10, so the tests against MAME build with that.
#ifndef WS_JCC_TAKEN
#define WS_JCC_TAKEN (WS_MAME ? 10 : 4)
#endif

#define ZF()  ((uint16_t)c->res == 0)
#define SF()  (c->res < 0)
#define OF()  (((c->of >> 15) ^ (c->of >> 16)) & 1u)
#define PF()  ws_parity(c->res)

#define W(off)  (*(uint16_t *)(void *)(c->r.b + (off)))
#define B(off)  (c->r.b[off])
#define PFX     0x100000

// ---- memory -------------------------------------------------------------------------------
#if defined(__arm__)
typedef uint16_t __attribute__((aligned(1), may_alias)) u16u;   // the M33 reads a halfword anywhere
#else
typedef uint16_t __attribute__((aligned(1), may_alias)) u16u;
#endif
#define FETCH8()   (*pc++)
#define FETCH16()  (pc += 2, (uint32_t)*(const u16u *)(const void *)(pc - 2))

static inline uint32_t rd8_(const ws_t *c, uint32_t a) { return c->page[a >> 15][a]; }
static inline uint32_t rd16_(const ws_t *c, uint32_t a) { return *(const u16u *)(const void *)(c->page[a >> 15] + a); }
static inline void wr8_(ws_t *c, uint32_t a, uint32_t v) {
    if (a < c->iram_top) ((uint8_t *)(uintptr_t)c->page[0])[a] = (uint8_t)v;
    else ws_write_slow(a, v);
}
static inline void wr16_(ws_t *c, uint32_t a, uint32_t v) {
    if (a < c->iram_top) {
        *(u16u *)(void *)((uint8_t *)(uintptr_t)c->page[0] + a) = (uint16_t)v;
    } else {
        ws_write_slow(a, v & 0xFF);
        ws_write_slow((a + 1) & 0xFFFFF, v >> 8 & 0xFF);
    }
}

#define rd8(a)      rd8_(c, a)
#define rd16(a)     rd16_(c, a)
#define wr8(a, v)   wr8_(c, a, v)
#define wr16(a, v)  wr16_(c, a, v)

// ---- the arithmetic -----------------------------------------------------------------------
#define FL(r_, fx_, n)  (c->res = (n) == 8 ? (int32_t)(int8_t)(r_) : (int32_t)(int16_t)(r_), \
                         c->of = (n) == 8 ? (fx_) << 8 : (fx_), c->af = (fx_))
static inline uint32_t add_(ws_t *c, uint32_t a, uint32_t b, uint32_t cy, int n) {
    const uint32_t r = a + b + cy, fx = a ^ b ^ r;
    c->cf = r >> n;
    FL(r, fx, n);
    return r;
}
static inline uint32_t sub_(ws_t *c, uint32_t a, uint32_t b, uint32_t cy, int n) {
    const uint32_t r = a - b - cy, fx = a ^ b ^ r;
    c->cf = r >> 31;
    FL(r, fx, n);
    return r;
}
static inline uint32_t log_(ws_t *c, uint32_t r, int n) {
    c->cf = c->of = c->af = 0;
    c->res = n == 8 ? (int32_t)(int8_t)r : (int32_t)(int16_t)r;
    return r;
}
static inline uint32_t inc_(ws_t *c, uint32_t a, int n) { const uint32_t r = a + 1, fx = a ^ 1 ^ r; FL(r, fx, n); return r; }
static inline uint32_t dec_(ws_t *c, uint32_t a, int n) { const uint32_t r = a - 1, fx = a ^ 1 ^ r; FL(r, fx, n); return r; }
// k: ADD OR ADC SBB AND SUB XOR CMP, as the opcodes number them
static inline uint32_t alu_(ws_t *c, int k, uint32_t a, uint32_t b, int n) {
    switch (k) {
    case 0: return add_(c, a, b, 0, n);
    case 1: return log_(c, a | b, n);
    case 2: return add_(c, a, b, c->cf, n);
    case 3: return sub_(c, a, b, c->cf, n);
    case 4: return log_(c, a & b, n);
    case 6: return log_(c, a ^ b, n);
    default: return sub_(c, a, b, 0, n);
    }
}

#define ADD(a, b, cy, n)  add_(c, a, b, cy, n)
#define SUB(a, b, cy, n)  sub_(c, a, b, cy, n)
#define LOG(r, n)         log_(c, r, n)
#define INC(a, n)         inc_(c, a, n)
#define DEC(a, n)         dec_(c, a, n)
#define alu(k, a, b, n)   alu_(c, k, a, b, n)

// ROL ROR RCL RCR SHL SHR (SHL) SAR of an n-bit value by 1 to 31
static uint32_t WS_HOT __attribute__((noinline)) shift(ws_t *c, uint32_t k, uint32_t v, uint32_t by, uint32_t n) {
    const uint32_t top = n - 1, mask = n == 8 ? 0xFF : 0xFFFF;
    uint32_t r;
    switch (k) {
    case 0: {
        const uint32_t s = by & top;
        r = (v << s | v >> (n - s)) & mask;
        c->cf = r & 1;
        c->of = (r >> top ^ (r & 1)) << 15;
        return r;
    }
    case 1: {
        const uint32_t s = by & top;
        r = (v >> s | v << (n - s)) & mask;
        c->cf = r >> top;
        c->of = ((r >> top ^ r >> (top - 1)) & 1) << 15;
        return r;
    }
    case 2:
        r = v;
        while (by--) {
            const uint32_t o = r >> top;
            r = (r << 1 | c->cf) & mask;
            c->cf = o;
        }
        c->of = (r >> top ^ c->cf) << 15;
        return r;
    case 3:
        r = v;
        while (by--) {
            const uint32_t o = r & 1;
            r = r >> 1 | c->cf << top;
            c->cf = o;
        }
        c->of = ((r >> top ^ r >> (top - 1)) & 1) << 15;
        return r;
    case 5:
        r = v >> (by - 1);
        c->cf = r & 1;
        r >>= 1;
        c->of = ((r >> top ^ r >> (top - 1)) & 1) << 15;
        break;
    case 7: {
        const int32_t s = n == 8 ? (int8_t)v : (int16_t)v;
        r = (uint32_t)(s >> (by - 1));
        c->cf = r & 1;
        r = (uint32_t)((int32_t)r >> 1);
        c->of = 0;
        break;
    }
    default:
        r = v << (by - 1);
        c->cf = r >> top & 1;
        r <<= 1;
        c->of = ((r >> top & 1) ^ c->cf) << 15;
        break;
    }
    c->af = 0;
    c->res = n == 8 ? (int32_t)(int8_t)r : (int32_t)(int16_t)r;
    return r & mask;
}

static void __attribute__((noinline)) adjust(ws_t *c, uint32_t op) {
    uint32_t al = B(0);
    const uint32_t old = al, oldcf = c->cf, half = c->af >> 4 & 1;
    switch (op) {
    case 0x27:                                          // DAA
    case 0x2F: {                                        // DAS
        const uint32_t sg = op == 0x27 ? 1u : ~0u;
        uint32_t cy = oldcf, h = 0;
        if ((al & 15) > 9 || half) al += 6 * sg, h = 0x10;
        if (old > 0x99 || oldcf) al += 0x60 * sg, cy = 1;
        al &= 0xFF;
        B(0) = (uint8_t)al;
        c->cf = cy;
        c->res = (int8_t)al;
        c->af = h;
        c->of = 0;
        break;
    }
    default: {                                          // AAA, AAS
        const uint32_t sg = op == 0x37 ? 1u : ~0u;
        if ((al & 15) > 9 || half) {
            B(0) = (uint8_t)(al + 6 * sg);
            B(1) = (uint8_t)(B(1) + sg);
            c->af = 0x10;
            c->cf = 1;
        } else {
            c->af = 0;
            c->cf = 0;
        }
        B(0) &= 15;
        break;
    }
    }
}

// A short loop back to pc with no writes, stack or changing ports in it,
// only loads, compares and jumps: 1. Its reads are the same until the
// slice ends, so once a turn leaves the registers as they were, every turn
// after it will.
static uint32_t __attribute__((noinline)) loop_reads(const uint8_t *p, const uint8_t *end) {
    while (p < end) {
        const uint32_t op = *p++;
        uint32_t imm = 0, mod = 0;
        switch (op) {
        case 0x26: case 0x2E: case 0x36: case 0x3E: case 0x90: continue;
        case 0x02: case 0x03: case 0x0A: case 0x0B: case 0x22: case 0x23: case 0x2A: case 0x2B: case 0x32: case 0x33:
        case 0x38: case 0x39: case 0x3A: case 0x3B: case 0x84: case 0x85: case 0x8A: case 0x8B: mod = 1; break;
        case 0x04: case 0x0C: case 0x24: case 0x2C: case 0x34: case 0x3C: case 0xA8: imm = 1; break;
        case 0x05: case 0x0D: case 0x25: case 0x2D: case 0x35: case 0x3D: case 0xA9: imm = 2; break;
        case 0x80: case 0x83:
            if ((*p >> 3 & 7) != 7 && *p < 0xC0) return 0;
            mod = 1, imm = 1;
            break;
        case 0x81:
            if ((*p >> 3 & 7) != 7 && *p < 0xC0) return 0;
            mod = 1, imm = 2;
            break;
        case 0xF6: case 0xF7:
            if ((*p >> 3 & 7) > 1) return 0;
            mod = 1, imm = op - 0xF5;
            break;
        case 0xA0: case 0xA1: imm = 2; break;
        case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7: imm = 1; break;
        case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: imm = 2; break;
        case 0xE4:                                      // IN AL from a port that stands still in a line
            if (!(*p < 0x40 || (*p >= 0xA0 && *p <= 0xB6 && *p != 0xB5))) return 0;
            imm = 1;
            break;
        case 0x70: case 0x71: case 0x72: case 0x73: case 0x74: case 0x75: case 0x76: case 0x77:
        case 0x78: case 0x79: case 0x7A: case 0x7B: case 0x7C: case 0x7D: case 0x7E: case 0x7F:
        case 0xEB: imm = 1; break;
        default: return 0;
        }
        if (mod) {
            const uint32_t m = *p++;
            if (m < 0xC0) p += ws.mr[m].ad >> 25;
        }
        p += imm;
    }
    return p == end;
}

// The jump at the end of a short loop was taken to pc again. icount: the
// cycles left after it. Returns them less the turns taken at once.
static int32_t WS_HOT __attribute__((noinline)) loop_turn(ws_t *c, const uint8_t *pc, const uint8_t *end, int32_t icount) {
    if (pc != c->loop_pc) {
        c->loop_pc = pc;
        c->loop_n = 0;
        return icount;
    }
    if (++c->loop_n < 3) return icount;
    if (c->loop_n == 3) {
        c->loop_ok = (uint8_t)loop_reads(pc, end);
        c->loop_icount = -1;
    }
    if (!c->loop_ok) {
        c->loop_n = 4;
        return icount;
    }
    const uint32_t *r = (const uint32_t *)(const void *)c->r.w;
    uint32_t *k = c->loop_regs;
    const uint32_t f = ws_flags();
    if (k[0] == r[0] && k[1] == r[1] && k[2] == r[2] && k[3] == r[3] && k[4] == f && c->loop_icount > icount) {
        const int32_t turn = c->loop_icount - icount, n = (icount - 1) / turn;
        if (n > 0) {
            icount -= n * turn;
            c->idle += (uint32_t)(n * turn);
        }
        c->loop_icount = -1;
        return icount;
    }
    k[0] = r[0], k[1] = r[1], k[2] = r[2], k[3] = r[3], k[4] = f;
    c->loop_icount = icount;
    return icount;
}

// ---- the instructions ---------------------------------------------------------------------
#define MREG8   (mn & 0xFF)
#define MREG16  (mn >> 8 & 0xFF)
#define MRM8    (mn >> 16 & 0xFF)
#define MRM16   (mn >> 24)
#define EA() do { \
        const ws_mr_t md_ = c->mr[*pc++]; \
        md = md_.ad; \
        mn = md_.rg; \
        ea = (uint32_t)W(md & 0xFF) + W(md >> 8 & 0xFF); \
        if (md >> 25) { \
            if (md & 1u << 25) ea += (uint32_t)(int32_t)(int8_t)*pc++; \
            else ea += FETCH16(); \
        } \
        icount -= md >> 24 & 1; \
    } while (0)
// (an address past the megabyte finds page[32], the first page again)
#define LIN()   ea = *(const uint32_t *)(const void *)((const uint8_t *)bp + (md >> 16 & 0xFF)) + (ea & 0xFFFF)
#define ODD()   (icount -= (int32_t)(ea & 1))
#define SEGA(sg, off)  (bp[sg] + (uint16_t)(off))
#define STKA(off)      (c->base[SS] + (uint16_t)(off))
#define PUSH(v) do { const uint32_t v_ = (v); c->r.w[SP] = (uint16_t)(c->r.w[SP] - 2); wr16(STKA(c->r.w[SP]), v_); icount -= c->r.w[SP] & 1; } while (0)
#define POP(v)  do { v = rd16(STKA(c->r.w[SP])); icount -= c->r.w[SP] & 1; c->r.w[SP] = (uint16_t)(c->r.w[SP] + 2); } while (0)
#define SETSEG(n, v) do { const uint32_t v_ = (v); c->s[n] = (uint16_t)v_; c->base[n] = v_ << 4; } while (0)
#define IP()    ((uint16_t)(pc - c->csb))
#define SETPC(v) do { \
        const uint32_t ip_ = (uint16_t)(v), l_ = c->base[CS] + ip_; \
        pc = c->page[l_ >> 15] + l_; \
        c->csb = pc - ip_; \
        icount -= (int32_t)(ip_ & 1); \
    } while (0)
#define SAVE()  (c->icount = icount + (bp != c->base ? PFX : 0))
#define LOAD()  (icount = c->icount - (bp != c->base ? PFX : 0))

#ifdef WS_TRACE                         // the tests': each instruction before it runs
#define TRACE() ws_trace(c->s[CS], (uint16_t)(pc - c->csb), pc, icount + (bp != c->base ? PFX : 0))
#else
#define TRACE() ((void)0)
#endif
// Each instruction is a function of its own that ends by jumping into the
// next one's (a tail call), so the four things they all need stay in the
// four argument registers and GCC gives each instruction the rest of the
// registers to itself. Nothing may be left on the stack: a write that can
// go the slow way is the last thing an instruction does, or it is rare.
#define ARGS    ws_t *c, const uint8_t *pc, int32_t icount, const uint32_t *bp
#define GO()    do { TRACE(); const uint32_t op_ = *pc++; TAIL c->op[op_](c, pc, icount, bp); } while (0)
#define NEXT    do { if (icount <= 0) JUMP(out); GO(); } while (0)
// After a segment register is loaded no interrupt comes in before the next
// instruction (a program sets SS, then SP). They come in between slices,
// so the next one runs in this slice, whatever is left of it.
#define NEXT_ANYWAY do { if (bp != c->base) NEXT; GO(); } while (0)
#define JUMP(f) TAIL f(c, pc, icount, bp)
#define TRAP(n) do { c->arg = (n); JUMP(trap); } while (0)
#if defined(__clang__)
#define TAIL    __attribute__((musttail)) return
#else
#define TAIL    return
#endif
#define FN(f)   static void WS_HOT f(ARGS)
#define COLD(f) static void WS_HOT __attribute__((noinline)) f(ARGS)
// a write, and the next instruction
#define WR8N(a, v)  do { const uint32_t a_ = (a), w_ = (v); if (a_ < c->iram_top) { ((uint8_t *)(uintptr_t)c->page[0])[a_] = (uint8_t)w_; NEXT; } \
        c->ea = a_; c->arg = w_; JUMP(slow8); } while (0)
#define WR16N(a, v) do { const uint32_t a_ = (a), w_ = (v); if (a_ < c->iram_top) { *(u16u *)(void *)((uint8_t *)(uintptr_t)c->page[0] + a_) = (uint16_t)w_; NEXT; } \
        c->ea = a_; c->arg = w_; JUMP(slow16); } while (0)
#define PUSHN(v) do { const uint32_t p_ = (uint16_t)(c->r.w[SP] - 2), x_ = (v); c->r.w[SP] = (uint16_t)p_; icount -= (int32_t)(p_ & 1); WR16N(STKA(p_), x_); } while (0)

FN(out);
COLD(irq_after);
COLD(trap);
COLD(divide_error);
// (the cartridge's RAM is the common one)
COLD(slow8) {
    if (c->ea - 0x10000 < c->sram_win) c->sram_w[c->ea] = (uint8_t)c->arg, c->sram_dirty = 1;
    else if (c->ea - 0x10000 >= c->sram_none) ws_write_slow(c->ea, c->arg & 0xFF);
    NEXT;
}
COLD(slow16) {
    if (c->ea >= 0x10000 && c->ea - 0xFFFF < c->sram_win) {
        *(u16u *)(void *)(c->sram_w + c->ea) = (uint16_t)c->arg;
        c->sram_dirty = 1;
        NEXT;
    }
    if (c->ea - 0x10000 < c->sram_none) NEXT;
    ws_write_slow(c->ea, c->arg & 0xFF);
    ws_write_slow(c->ea + 1, c->arg >> 8 & 0xFF);
    NEXT;
}
COLD(turn) { icount = loop_turn(c, pc, c->loop_end, icount); NEXT; }

#define OP(n)   static void WS_HOT L##n(ARGS) { uint32_t md __attribute__((unused)), mn __attribute__((unused)), ea __attribute__((unused)), t __attribute__((unused));

#define ALU_ROW(k, o0, o1, o2, o3, o4, o5) \
    OP(o0) mn = c->mr[*pc].rg; \
        if (*pc >= 0xC0) { pc++; icount -= 1; t = alu(k, B(MRM8), B(MREG8), 8); if (k != 7) B(MRM8) = (uint8_t)t; } \
        else { EA(); LIN(); icount -= k == 7 ? 2 : 3; t = alu(k, rd8(ea), B(MREG8), 8); if (k != 7) WR8N(ea, t); } \
        NEXT; } \
    OP(o1) mn = c->mr[*pc].rg; \
        if (*pc >= 0xC0) { pc++; icount -= 1; t = alu(k, W(MRM16), W(MREG16), 16); if (k != 7) W(MRM16) = (uint16_t)t; } \
        else { EA(); LIN(); ODD(); icount -= k == 7 ? 2 : 3; if (k != 7) ODD(); t = alu(k, rd16(ea), W(MREG16), 16); if (k != 7) WR16N(ea, t); } \
        NEXT; } \
    OP(o2) mn = c->mr[*pc].rg; \
        if (*pc >= 0xC0) { pc++; icount -= 1; t = B(MRM8); } \
        else { EA(); LIN(); icount -= 2; t = rd8(ea); } \
        t = alu(k, B(MREG8), t, 8); if (k != 7) B(MREG8) = (uint8_t)t; \
        NEXT; } \
    OP(o3) mn = c->mr[*pc].rg; \
        if (*pc >= 0xC0) { pc++; icount -= 1; t = W(MRM16); } \
        else { EA(); LIN(); ODD(); icount -= 2; t = rd16(ea); } \
        t = alu(k, W(MREG16), t, 16); if (k != 7) W(MREG16) = (uint16_t)t; \
        NEXT; } \
    OP(o4) t = FETCH8(); icount -= 1; t = alu(k, B(0), t, 8); if (k != 7) B(0) = (uint8_t)t; NEXT; } \
    OP(o5) t = FETCH16(); icount -= 1; t = alu(k, W(0), t, 16); if (k != 7) W(0) = (uint16_t)t; NEXT; }

#define JCC(o, cond) OP(o) \
        t = (uint32_t)(int32_t)(int8_t)*pc++; \
        if (cond) { \
            const uint8_t *const from = pc; \
            pc += (int32_t)t; \
            icount -= WS_JCC_TAKEN + (int32_t)((uintptr_t)pc & 1); \
            if (WS_SKIP && (int32_t)t < 0 && (int32_t)t > -32) { c->loop_end = from; JUMP(turn); } \
        } else icount -= 1; \
        NEXT; }

#define REG8(n)  ((n) < 4 ? (n) * 2 : ((n) - 4) * 2 + 1)
#define INCR(o, n) OP(o) W(2 * n) = (uint16_t)INC(W(2 * n), 16); icount -= 1; NEXT; }
#define DECR(o, n) OP(o) W(2 * n) = (uint16_t)DEC(W(2 * n), 16); icount -= 1; NEXT; }
#define PUSHR(o, n) OP(o) icount -= 1; PUSHN(W(2 * n)); }
#define POPR(o, n)  OP(o) icount -= 1; POP(t); W(2 * n) = (uint16_t)t; NEXT; }
#define MOVB(o, n)  OP(o) B(REG8(n)) = FETCH8(); icount -= 1; NEXT; }
#define MOVW(o, n)  OP(o) W(2 * n) = (uint16_t)FETCH16(); icount -= 1; NEXT; }
#define XCHG(o, n)  OP(o) t = W(0); W(0) = W(2 * n); W(2 * n) = (uint16_t)t; icount -= 3; NEXT; }
#define IRQ_CHECK() do { if (c->irq && c->iflag) JUMP(irq_after); } while (0)


static inline uint32_t cost_rep(uint32_t op) {          // a repeated instruction's cycles a turn, by its opcode
    switch (op & 0xFE) {
    case 0xA4: return 5;
    case 0xA6: return 6;
    case 0xAA: return 3;
    case 0xAC: return 3;
    case 0xAE: return 4;
    case 0x6E: return 7;
    default: return 6;
    }
}

// the slice is used up, or a prefix's instruction has run (PFX)
FN(out) {
    if (bp != c->base) {
        bp = c->base;
        icount += PFX;
        if (icount > 0) GO();
    }
    c->ip = IP();
    c->icount = icount;
}

COLD(trap) {                                            // interrupt c->arg
    const uint32_t n = c->arg;
    PUSH(ws_flags());
    c->iflag = c->tflag = 0;
    PUSH(c->s[CS]);
    PUSH(IP());
    SETSEG(CS, rd16(n * 4 + 2));
    SETPC(rd16(n * 4));
    NEXT;
}

COLD(irq_after) {                                       // an instruction that may have let one in has ended
    if (bp != c->base) {
        bp = c->base;
        icount += PFX;
    }
    uint32_t s = c->port[0xB4], n = 7;
    while (!(s & 0x80)) s <<= 1, n--;
    icount -= WS_IRQ_T;
    c->rep = 0;
    TRAP((uint32_t)(c->port[0xB0] & 0xF8) + n);
}

COLD(divide_error) {
    icount -= 13;
    TRAP(0);
}

FN(prefix) {                                            // a segment's: c->arg is its base
    const uint32_t t = c->arg;
    icount -= bp == c->base ? PFX + 1 : 1;
    c->pbase[0] = c->pbase[1] = c->pbase[2] = c->pbase[3] = t;
    bp = c->pbase;
    GO();
}

FN(after_out) {                                         // a bank may have changed under the program
    const uint32_t t = IP();
    icount += (int32_t)(t & 1);
    SETPC(t);
    IRQ_CHECK();
    NEXT;
}
#define IN8(p)   do { const uint32_t t_ = (p); icount -= 6; SAVE(); B(0) = ws_in(t_); LOAD(); NEXT; } while (0)
#define IN16(p)  do { const uint32_t t_ = (p); icount -= 6 + (int32_t)(t_ & 1); SAVE(); uint32_t v_ = ws_in(t_); v_ |= (uint32_t)ws_in(t_ + 1) << 8; \
        W(0) = (uint16_t)v_; LOAD(); NEXT; } while (0)
#define OUT8(p)  do { const uint32_t t_ = (p); icount -= 6; SAVE(); ws_out(t_, B(0)); LOAD(); JUMP(after_out); } while (0)
#define OUT16(p) do { const uint32_t t_ = (p); icount -= 6 + (int32_t)(t_ & 1); SAVE(); ws_out(t_, B(0)); ws_out(t_ + 1, B(1)); LOAD(); JUMP(after_out); } while (0)

ALU_ROW(0, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05)
ALU_ROW(1, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D)
ALU_ROW(2, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15)
ALU_ROW(3, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D)
ALU_ROW(4, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25)
ALU_ROW(5, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D)
ALU_ROW(6, 0x30, 0x31, 0x32, 0x33, 0x34, 0x35)
ALU_ROW(7, 0x38, 0x39, 0x3A, 0x3B, 0x3C, 0x3D)
OP(0x06) icount -= 2; PUSHN(c->s[ES]); }
OP(0x0E) icount -= 2; PUSHN(c->s[CS]); }
OP(0x16) icount -= 2; PUSHN(c->s[SS]); }
OP(0x1E) icount -= 2; PUSHN(c->s[DS]); }
OP(0x07) icount -= 3; POP(t); SETSEG(ES, t); NEXT_ANYWAY; }
OP(0x17) icount -= 3; POP(t); SETSEG(SS, t); NEXT_ANYWAY; }
OP(0x1F) icount -= 3; POP(t); SETSEG(DS, t); NEXT_ANYWAY; }
OP(0x26) c->arg = c->base[ES]; JUMP(prefix); }
OP(0x2E) c->arg = c->base[CS]; JUMP(prefix); }
OP(0x36) c->arg = c->base[SS]; JUMP(prefix); }
OP(0x3E) c->arg = c->base[DS]; JUMP(prefix); }
OP(0x27) adjust(c, 0x27); icount -= 10; NEXT; }
OP(0x2F) adjust(c, 0x2F); icount -= 10; NEXT; }
OP(0x37) adjust(c, 0x37); icount -= 9; NEXT; }
OP(0x3F) adjust(c, 0x3F); icount -= 9; NEXT; }
INCR(0x40, 0) INCR(0x41, 1) INCR(0x42, 2) INCR(0x43, 3) INCR(0x44, 4) INCR(0x45, 5) INCR(0x46, 6) INCR(0x47, 7)
DECR(0x48, 0) DECR(0x49, 1) DECR(0x4A, 2) DECR(0x4B, 3) DECR(0x4C, 4) DECR(0x4D, 5) DECR(0x4E, 6) DECR(0x4F, 7)
PUSHR(0x50, 0) PUSHR(0x51, 1) PUSHR(0x52, 2) PUSHR(0x53, 3) PUSHR(0x55, 5) PUSHR(0x56, 6) PUSHR(0x57, 7)
OP(0x54) icount -= 1; t = (uint16_t)(c->r.w[SP] - 2); PUSHN(t); }       // (the new SP, as an 8086)
POPR(0x58, 0) POPR(0x59, 1) POPR(0x5A, 2) POPR(0x5B, 3) POPR(0x5C, 4) POPR(0x5D, 5) POPR(0x5E, 6) POPR(0x5F, 7)
OP(0x60) t = c->r.w[SP];
        icount -= 9;
        PUSH(W(0)); PUSH(W(2)); PUSH(W(4)); PUSH(W(6)); PUSH(t); PUSH(W(10)); PUSH(W(12)); PUSH(W(14));
        NEXT;
}
OP(0x61) icount -= 8;
        POP(t); W(14) = (uint16_t)t; POP(t); W(12) = (uint16_t)t; POP(t); W(10) = (uint16_t)t; POP(t);
        POP(t); W(6) = (uint16_t)t; POP(t); W(4) = (uint16_t)t; POP(t); W(2) = (uint16_t)t; POP(t); W(0) = (uint16_t)t;
        NEXT;
}
OP(0x62) mn = c->mr[*pc].rg;                              // BOUND
        if (*pc >= 0xC0) { pc++; icount -= 13; NEXT; }
        EA(); LIN(); icount -= 13;
        { const int32_t v = (int16_t)W(MREG16), lo = (int16_t)rd16(ea), hi = (int16_t)rd16(ea + 2); if (v < lo || v > hi) { TRAP(5); } }
        NEXT;
}
#define L0x64 L0x63
#define L0x65 L0x63
#define L0x66 L0x63
#define L0x67 L0x63
#define L0x0F L0x63
#define L0xF1 L0x63
OP(0x63) icount -= 1; NEXT; }    // (nothing)
OP(0x68) t = FETCH16(); icount -= 1; PUSHN(t); }
OP(0x6A) t = (uint32_t)(int32_t)(int8_t)FETCH8(); icount -= 1; PUSHN(t & 0xFFFF); }
#define L0x6B L0x69
OP(0x69) {
        const uint32_t op = pc[-1];
        mn = c->mr[*pc].rg;
        if (*pc >= 0xC0) { pc++; icount -= 3; t = W(MRM16); }
        else { EA(); LIN(); ODD(); icount -= 4; t = rd16(ea); }
        const int32_t k = op == 0x69 ? (int16_t)FETCH16() : (int8_t)FETCH8();
        const int32_t p = (int32_t)(int16_t)t * k;
        W(MREG16) = (uint16_t)p;
        c->cf = (int16_t)p != p;
        c->of = c->cf << 15;
        NEXT;
    }
}
#define L0x6D L0x6C
#define L0x6E L0x6C
#define L0x6F L0x6C
#define L0xA4 L0x6C
#define L0xA5 L0x6C
#define L0xA6 L0x6C
#define L0xA7 L0x6C
#define L0xAA L0x6C
#define L0xAB L0x6C
#define L0xAC L0x6C
#define L0xAD L0x6C
#define L0xAE L0x6C
#define L0xAF L0x6C
OP(0x6C) {
        const uint32_t op = pc[-1], w = op & 1;
        const uint16_t step = (uint16_t)(c->dflag ? -1 - (int)w : 1 + (int)w);
        icount -= (int32_t)cost_rep(op);
        switch (op & 0xFE) {
        case 0x6C:
            SAVE();
            t = ws_in(c->r.w[DX]);
            wr8((c->base[ES] + c->r.w[DI]) & 0xFFFFF, t);
            if (w) wr8((c->base[ES] + (uint16_t)(c->r.w[DI] + 1)) & 0xFFFFF, ws_in(c->r.w[DX] + 1u));
            LOAD();
            break;
        case 0x6E:
            SAVE();
            ea = SEGA(DS, c->r.w[SI]);
            t = rd8(ea);
            if (w) t |= rd8(SEGA(DS, c->r.w[SI] + 1)) << 8, c->icount -= (int32_t)((ea & 1) + (c->r.w[DX] & 1u));
            ws_out(c->r.w[DX], (uint8_t)t);
            if (w) ws_out(c->r.w[DX] + 1u, (uint8_t)(t >> 8));
            LOAD();
            break;
        case 0xA4:
            ea = SEGA(DS, c->r.w[SI]);
            if (w) { ODD(); t = rd16(ea); ea = (c->base[ES] + c->r.w[DI]) & 0xFFFFF; ODD(); wr16(ea, t); }
            else wr8((c->base[ES] + c->r.w[DI]) & 0xFFFFF, rd8(ea));
            break;
        case 0xA6: {
            const uint32_t a = SEGA(DS, c->r.w[SI]), b = (c->base[ES] + c->r.w[DI]) & 0xFFFFF;
            if (w) { SUB(rd16(a), rd16(b), 0, 16); icount -= (int32_t)((a & 1) + (b & 1)); } else SUB(rd8(a), rd8(b), 0, 8);
            break;
        }
        case 0xAA:
            ea = (c->base[ES] + c->r.w[DI]) & 0xFFFFF;
            if (w) { ODD(); wr16(ea, W(0)); } else wr8(ea, B(0));
            break;
        case 0xAC:
            ea = SEGA(DS, c->r.w[SI]);
            if (w) { ODD(); W(0) = (uint16_t)rd16(ea); } else B(0) = (uint8_t)rd8(ea);
            break;
        default:
            ea = (c->base[ES] + c->r.w[DI]) & 0xFFFFF;
            if (w) { ODD(); SUB(W(0), rd16(ea), 0, 16); } else SUB(B(0), rd8(ea), 0, 8);
            break;
        }
        const uint32_t k = op & 0xFE;
        if (k != 0x6C && k != 0xAA && k != 0xAE) c->r.w[SI] = (uint16_t)(c->r.w[SI] + step);
        if (k != 0x6E && k != 0xAC) c->r.w[DI] = (uint16_t)(c->r.w[DI] + step);
        if (k == 0x6E) IRQ_CHECK();
        NEXT;
    }
}
JCC(0x70, OF()) JCC(0x71, !OF()) JCC(0x72, c->cf) JCC(0x73, !c->cf) JCC(0x74, ZF()) JCC(0x75, !ZF())
JCC(0x76, c->cf || ZF()) JCC(0x77, !(c->cf || ZF())) JCC(0x78, SF()) JCC(0x79, !SF()) JCC(0x7A, PF()) JCC(0x7B, !PF())
JCC(0x7C, (uint32_t)SF() != OF()) JCC(0x7D, (uint32_t)SF() == OF())
JCC(0x7E, ZF() || (uint32_t)SF() != OF()) JCC(0x7F, !(ZF() || (uint32_t)SF() != OF()))
// 80, 81 and 83: an operation with a constant. The ModRM byte's middle says
// which, so each has eight functions behind it.
#define GROUP(T) do { TAIL T[*pc >> 3 & 7](c, pc, icount, bp); } while (0)
#define ALU_CONST(k) \
FN(g80_##k) { uint32_t md, mn, ea, t; \
    if (*pc >= 0xC0) { mn = c->mr[*pc].rg; icount -= 1; t = alu(k, B(MRM8), pc[1], 8); pc += 2; if (k != 7) B(MRM8) = (uint8_t)t; } \
    else { EA(); LIN(); icount -= k == 7 ? 2 : 3; t = alu(k, rd8(ea), *pc, 8); pc++; if (k != 7) WR8N(ea, t); } \
    NEXT; } \
FN(g81_##k) { uint32_t md, mn, ea, t; \
    if (*pc >= 0xC0) { mn = c->mr[*pc].rg; pc++; icount -= 1; t = FETCH16(); t = alu(k, W(MRM16), t, 16); if (k != 7) W(MRM16) = (uint16_t)t; } \
    else { EA(); LIN(); ODD(); icount -= k == 7 ? 2 : 3; if (k != 7) ODD(); t = FETCH16(); t = alu(k, rd16(ea), t, 16); if (k != 7) WR16N(ea, t); } \
    NEXT; } \
FN(g83_##k) { uint32_t md, mn, ea, t; \
    if (*pc >= 0xC0) { mn = c->mr[*pc].rg; icount -= 1; t = (uint16_t)(int8_t)pc[1]; pc += 2; t = alu(k, W(MRM16), t, 16); if (k != 7) W(MRM16) = (uint16_t)t; } \
    else { EA(); LIN(); ODD(); icount -= k == 7 ? 2 : 3; if (k != 7) ODD(); t = (uint16_t)(int8_t)FETCH8(); t = alu(k, rd16(ea), t, 16); if (k != 7) WR16N(ea, t); } \
    NEXT; }
ALU_CONST(0) ALU_CONST(1) ALU_CONST(2) ALU_CONST(3) ALU_CONST(4) ALU_CONST(5) ALU_CONST(6) ALU_CONST(7)
static const ws_op_t G80[8] = {g80_0, g80_1, g80_2, g80_3, g80_4, g80_5, g80_6, g80_7};
static const ws_op_t G81[8] = {g81_0, g81_1, g81_2, g81_3, g81_4, g81_5, g81_6, g81_7};
static const ws_op_t G83[8] = {g83_0, g83_1, g83_2, g83_3, g83_4, g83_5, g83_6, g83_7};
#define L0x82 L0x80
OP(0x80) GROUP(G80); }
OP(0x81) GROUP(G81); }
OP(0x83) GROUP(G83); }
OP(0x84) mn = c->mr[*pc].rg;
        if (*pc >= 0xC0) { pc++; icount -= 1; t = B(MRM8); } else { EA(); LIN(); icount -= 2; t = rd8(ea); }
        LOG(t & B(MREG8), 8); NEXT;
}
OP(0x85) mn = c->mr[*pc].rg;
        if (*pc >= 0xC0) { pc++; icount -= 1; t = W(MRM16); } else { EA(); LIN(); ODD(); icount -= 2; t = rd16(ea); }
        LOG(t & W(MREG16), 16); NEXT;
}
OP(0x86) mn = c->mr[*pc].rg;
        if (*pc >= 0xC0) { pc++; icount -= 3; t = B(MRM8); B(MRM8) = B(MREG8); }
        else { EA(); LIN(); icount -= 5; t = rd8(ea); wr8(ea, B(MREG8)); }
        B(MREG8) = (uint8_t)t; NEXT;
}
OP(0x87) mn = c->mr[*pc].rg;
        if (*pc >= 0xC0) { pc++; icount -= 3; t = W(MRM16); W(MRM16) = W(MREG16); }
        else { EA(); LIN(); ODD(); ODD(); icount -= 5; t = rd16(ea); wr16(ea, W(MREG16)); }
        W(MREG16) = (uint16_t)t; NEXT;
}
OP(0x88) mn = c->mr[*pc].rg; icount -= 1;
        if (*pc >= 0xC0) { pc++; B(MRM8) = B(MREG8); } else { EA(); LIN(); wr8(ea, B(MREG8)); }
        NEXT;
}
OP(0x89) mn = c->mr[*pc].rg; icount -= 1;
        if (*pc >= 0xC0) { pc++; W(MRM16) = W(MREG16); } else { EA(); LIN(); ODD(); wr16(ea, W(MREG16)); }
        NEXT;
}
OP(0x8A) mn = c->mr[*pc].rg; icount -= 1;
        if (*pc >= 0xC0) { pc++; B(MREG8) = B(MRM8); } else { EA(); LIN(); B(MREG8) = (uint8_t)rd8(ea); }
        NEXT;
}
OP(0x8B) mn = c->mr[*pc].rg; icount -= 1;
        if (*pc >= 0xC0) { pc++; W(MREG16) = W(MRM16); } else { EA(); LIN(); ODD(); W(MREG16) = (uint16_t)rd16(ea); }
        NEXT;
}
OP(0x8C) mn = c->mr[*pc].rg; t = c->s[*pc >> 3 & 3];
        if (*pc >= 0xC0) { pc++; icount -= 1; W(MRM16) = (uint16_t)t; } else { EA(); LIN(); ODD(); icount -= 3; wr16(ea, t); }
        NEXT;
}
OP(0x8D) mn = c->mr[*pc].rg; icount -= 1;
        if (*pc >= 0xC0) { pc++; NEXT; }
        EA(); W(MREG16) = (uint16_t)ea; NEXT;
}
OP(0x8E) mn = c->mr[*pc].rg;
        if (*pc >= 0xC0) { pc++; icount -= 2; t = W(MRM16); } else { EA(); LIN(); ODD(); icount -= 3; t = rd16(ea); }
        SETSEG(MREG16 >> 1 & 3, t);
        if ((MREG16 >> 1 & 3) == CS) { icount += IP() & 1; SETPC(IP()); }
        NEXT_ANYWAY;
}
OP(0x8F) mn = c->mr[*pc].rg;
        POP(t);
        if (*pc >= 0xC0) { pc++; icount -= 1; W(MRM16) = (uint16_t)t; } else { EA(); LIN(); ODD(); icount -= 3; wr16(ea, t); }
        NEXT;
}
OP(0x90) icount -= 1; NEXT; }
XCHG(0x91, 1) XCHG(0x92, 2) XCHG(0x93, 3) XCHG(0x94, 4) XCHG(0x95, 5) XCHG(0x96, 6) XCHG(0x97, 7)
OP(0x98) W(0) = (uint16_t)(int8_t)B(0); icount -= 1; NEXT; }
OP(0x99) W(4) = (uint16_t)((int16_t)W(0) >> 15); icount -= 1; NEXT; }
OP(0x9A) t = FETCH16(); ea = FETCH16(); icount -= 10; PUSH(c->s[CS]); PUSH(IP()); SETSEG(CS, ea); SETPC(t); NEXT; }
OP(0x9B) icount -= 10; NEXT; }
OP(0x9C) icount -= 2; PUSHN(ws_flags()); }
OP(0x9D) icount -= 3; POP(t); ws_flags_set(t); IRQ_CHECK(); NEXT; }
OP(0x9E) t = ws_flags(); ws_flags_set((t & 0xFF00) | B(1)); icount -= 4; NEXT; }
OP(0x9F) B(1) = (uint8_t)ws_flags(); icount -= 2; NEXT; }
OP(0xA0) t = FETCH16(); B(0) = (uint8_t)rd8(SEGA(DS, t)); icount -= 1; NEXT; }
OP(0xA1) t = FETCH16(); ea = SEGA(DS, t); ODD(); W(0) = (uint16_t)rd16(ea); icount -= 1; NEXT; }
OP(0xA2) t = FETCH16(); wr8(SEGA(DS, t), B(0)); icount -= 1; NEXT; }
OP(0xA3) t = FETCH16(); ea = SEGA(DS, t); ODD(); wr16(ea, W(0)); icount -= 1; NEXT; }
OP(0xA8) t = FETCH8(); LOG(t & B(0), 8); icount -= 1; NEXT; }
OP(0xA9) t = FETCH16(); LOG(t & W(0), 16); icount -= 1; NEXT; }
MOVB(0xB0, 0) MOVB(0xB1, 1) MOVB(0xB2, 2) MOVB(0xB3, 3) MOVB(0xB4, 4) MOVB(0xB5, 5) MOVB(0xB6, 6) MOVB(0xB7, 7)
MOVW(0xB8, 0) MOVW(0xB9, 1) MOVW(0xBA, 2) MOVW(0xBB, 3) MOVW(0xBC, 4) MOVW(0xBD, 5) MOVW(0xBE, 6) MOVW(0xBF, 7)
#define L0xD0 L0xC0
#define L0xD2 L0xC0
OP(0xC0) {
        const uint32_t k = *pc >> 3 & 7, op = pc[-1];
        const bool reg = *pc >= 0xC0;
        mn = c->mr[*pc].rg;
        if (reg) { pc++; t = B(MRM8); } else { EA(); LIN(); t = rd8(ea); }
        const uint32_t n = op == 0xD0 ? 1 : op == 0xD2 ? B(2) & 31u : FETCH8() & 31u;
        icount -= op == 0xD0 ? (k < 4 ? 1 : 2) + (reg ? 0 : 2) : (k < 4 ? 3 : 3 + (int32_t)n) + (reg ? 0 : 2);
        if (n) t = shift(c, k, t, n, 8);
        if (reg) B(MRM8) = (uint8_t)t; else wr8(ea, t);
        NEXT;
    }
}
#define L0xD1 L0xC1
#define L0xD3 L0xC1
OP(0xC1) {
        const uint32_t k = *pc >> 3 & 7, op = pc[-1];
        const bool reg = *pc >= 0xC0;
        mn = c->mr[*pc].rg;
        if (reg) { pc++; t = W(MRM16); } else { EA(); LIN(); ODD(); ODD(); t = rd16(ea); }
        const uint32_t n = op == 0xD1 ? 1 : op == 0xD3 ? B(2) & 31u : FETCH8() & 31u;
        icount -= op == 0xD1 ? (k < 4 ? 1 : 2) + (reg ? 0 : 2) : (k < 4 ? 3 : 3 + (int32_t)n) + (reg ? 0 : 2);
        if (n) t = shift(c, k, t, n, 16);
        if (reg) W(MRM16) = (uint16_t)t; else wr16(ea, t);
        NEXT;
    }
}
OP(0xC2) t = FETCH16(); icount -= 6; POP(ea); c->r.w[SP] = (uint16_t)(c->r.w[SP] + t); SETPC(ea); NEXT; }
OP(0xC3) icount -= 6; POP(t); SETPC(t); NEXT; }
OP(0xC4) mn = c->mr[*pc].rg; if (*pc >= 0xC0) { pc++; NEXT; }
        EA(); LIN(); ODD(); ODD(); icount -= 6; W(MREG16) = (uint16_t)rd16(ea); SETSEG(ES, rd16((ea + 2) & 0xFFFFF)); NEXT;
}
OP(0xC5) mn = c->mr[*pc].rg; if (*pc >= 0xC0) { pc++; NEXT; }
        EA(); LIN(); ODD(); ODD(); icount -= 6; W(MREG16) = (uint16_t)rd16(ea); SETSEG(DS, rd16((ea + 2) & 0xFFFFF)); NEXT;
}
OP(0xC6) mn = c->mr[*pc].rg; icount -= 1;
        if (*pc >= 0xC0) { pc++; B(MRM8) = FETCH8(); } else { EA(); LIN(); t = FETCH8(); wr8(ea, t); }
        NEXT;
}
OP(0xC7) mn = c->mr[*pc].rg; icount -= 1;
        if (*pc >= 0xC0) { pc++; W(MRM16) = (uint16_t)FETCH16(); } else { EA(); LIN(); ODD(); t = FETCH16(); wr16(ea, t); }
        NEXT;
}
OP(0xC8) {                                          // ENTER
        const uint32_t room = FETCH16(), depth = FETCH8() & 31u;
        icount -= depth == 0 ? 8 : depth == 1 ? 14 : 15 + 4 * (int32_t)depth;
        PUSH(W(10));
        const uint16_t f = c->r.w[SP];
        for (uint32_t i = 1; i < depth; i++) {
            c->r.w[BP] = (uint16_t)(c->r.w[BP] - 2);
            PUSH(rd16(STKA(c->r.w[BP])));
        }
        if (depth) PUSH(f);
        c->r.w[BP] = f;
        c->r.w[SP] = (uint16_t)(c->r.w[SP] - room);
        NEXT;
    }
}
OP(0xC9) icount -= 2; c->r.w[SP] = c->r.w[BP]; POP(t); W(10) = (uint16_t)t; NEXT; }
OP(0xCA) t = FETCH16(); icount -= 9; { uint32_t ip; POP(ip); POP(ea); c->r.w[SP] = (uint16_t)(c->r.w[SP] + t); SETSEG(CS, ea); SETPC(ip); } NEXT; }
OP(0xCB) icount -= 8; POP(t); POP(ea); SETSEG(CS, ea); SETPC(t); NEXT; }
OP(0xCC) icount -= 11; TRAP(3); }
OP(0xCD) icount -= 12; t = FETCH8(); TRAP(t); }
OP(0xCE) if (OF()) { icount -= 13; TRAP(4); } icount -= 6; NEXT; }
OP(0xCF) icount -= 13; { uint32_t ip, f; POP(ip); POP(ea); POP(f); SETSEG(CS, ea); SETPC(ip); ws_flags_set(f); } IRQ_CHECK(); NEXT; }
OP(0xD4) t = FETCH8(); icount -= 17;                // AAM: by 10, whatever the byte says
        (void)t; B(1) = (uint8_t)(B(0) / 10); B(0) = (uint8_t)(B(0) % 10); c->res = (int8_t)B(0); c->cf = 0; c->of = c->af = 0; NEXT;
}
OP(0xD5) t = FETCH8(); icount -= 6;
        (void)t; t = B(1) * 10u + B(0); W(0) = (uint16_t)(t & 0xFF); c->res = (int8_t)t; c->cf = 0; c->of = c->af = 0; NEXT;
}
OP(0xD6) B(0) = c->cf ? 0xFF : 0; icount -= 8; NEXT; }
OP(0xD7) B(0) = (uint8_t)rd8(SEGA(DS, W(6) + B(0))); icount -= 5; NEXT; }
#define L0xD9 L0xD8
#define L0xDA L0xD8
#define L0xDB L0xD8
#define L0xDC L0xD8
#define L0xDD L0xD8
#define L0xDE L0xD8
#define L0xDF L0xD8
OP(0xD8)
        if (*pc >= 0xC0) pc++; else EA();
        icount -= 1; NEXT;
}
OP(0xE0) t = FETCH8(); if (--c->r.w[CX] && !ZF()) { pc += (int8_t)t; icount -= 6 + (int32_t)((uintptr_t)pc & 1); } else icount -= 3; NEXT; }
OP(0xE1) t = FETCH8(); if (--c->r.w[CX] && ZF()) { pc += (int8_t)t; icount -= 6 + (int32_t)((uintptr_t)pc & 1); } else icount -= 3; NEXT; }
OP(0xE2) t = FETCH8();
        if (--c->r.w[CX]) {
            pc += (int8_t)t;
            const int32_t turn = 5 + (int32_t)((uintptr_t)pc & 1);
            icount -= turn;
            if (WS_SKIP && t == 0xFE && icount > turn && c->r.w[CX] > 1) {    // LOOP to itself: a delay
                int32_t n = (icount - 1) / turn;
                if (n > c->r.w[CX] - 1) n = c->r.w[CX] - 1;
                c->r.w[CX] = (uint16_t)(c->r.w[CX] - n);
                icount -= n * turn;
                c->idle += (uint32_t)(n * turn);
            }
        } else icount -= 2;
        NEXT;
}
OP(0xE3) t = FETCH8(); if (!c->r.w[CX]) { pc += (int8_t)t; icount -= 4 + (int32_t)((uintptr_t)pc & 1); } else icount -= 1; NEXT; }
OP(0xE4) t = FETCH8(); IN8(t); }
OP(0xEC) IN8(c->r.w[DX]); }
OP(0xE5) t = FETCH8(); IN16(t); }
OP(0xED) IN16(c->r.w[DX]); }
OP(0xE6) t = FETCH8(); OUT8(t); }
OP(0xEE) OUT8(c->r.w[DX]); }
OP(0xE7) t = FETCH8(); OUT16(t); }
OP(0xEF) OUT16(c->r.w[DX]); }
OP(0xE8) t = FETCH16(); icount -= 5; ea = IP(); t += ea; SETPC(t); PUSHN(ea); }
OP(0xE9) t = FETCH16(); icount -= 4; t += IP(); SETPC(t); NEXT; }
OP(0xEA) t = FETCH16(); ea = FETCH16(); icount -= 7; SETSEG(CS, ea); SETPC(t); NEXT; }
OP(0xEB) t = (uint32_t)(int32_t)(int8_t)*pc++; {
        const uint8_t *const from = pc;
        pc += (int32_t)t;
        icount -= 4 + (int32_t)((uintptr_t)pc & 1);
        if (WS_SKIP && (int32_t)t < 0 && (int32_t)t > -32) { c->loop_end = from; JUMP(turn); }
        NEXT;
    }
}
OP(0xF0) icount -= 1; GO(); }               // BUSLOCK
#define L0xF3 L0xF2
OP(0xF2) {                                 // REP: the turns that fit the slice, the rest in the next
        const uint32_t rep = pc[-1];
        const uint8_t *const start = pc - 1;
        const int32_t began = icount;
        icount -= 1;
        while (*pc == 0x26 || *pc == 0x2E || *pc == 0x36 || *pc == 0x3E || *pc == 0xF0 || *pc == 0xF2 || *pc == 0xF3) {
            if (*pc != 0xF0 && *pc < 0x80) {
                t = c->base[*pc >> 3 & 3];
                if (bp == c->base) icount -= PFX;
                c->pbase[0] = c->pbase[1] = c->pbase[2] = c->pbase[3] = t;
                bp = c->pbase;
            }
            icount -= 1;
            pc++;
        }
        const uint32_t op = *pc;
        if (!((op >= 0x6C && op <= 0x6F) || (op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF))) GO();
        pc++;
        uint32_t n = c->r.w[CX];
        icount -= 2;
        if (!n) NEXT;
        const int32_t extra = began - icount - (bp != c->base ? PFX : 0);
        icount += c->rep;                               // (going on from the last slice: its start is paid)
        c->rep = 0;
        const uint32_t w = op & 1, k = op & 0xFE;
        const int32_t each = (int32_t)cost_rep(op);
        int32_t left = icount + (bp != c->base ? PFX : 0);
        const uint32_t step = c->dflag ? 0xFFFFu - w : 1 + w;
        uint32_t si = c->r.w[SI], di = c->r.w[DI];
        // straight runs of memory: copies and fills forward in the internal RAM
        if ((k == 0xA4 || k == 0xAA) && !c->dflag && left > 0) {
            uint32_t src = SEGA(DS, si), dst = (c->base[ES] + di) & 0xFFFFF;
            const int32_t e = each + (w ? (int32_t)((dst & 1) + (k == 0xA4 ? src & 1 : 0)) : 0);
            uint32_t go = (uint32_t)((left + e - 1) / e);
            if (go > n || WS_MAME) go = n;              // (MAME's runs to its end whatever waits)
            const uint32_t bytes = go << w;
            if (dst + bytes <= c->iram_top && di + bytes <= 0x10000 &&
                (k == 0xAA || (si + bytes <= 0x10000 && (src & 0xFFFF) + bytes <= 0x10000 && c->page[src >> 15] == c->page[(src + bytes - 1) >> 15]))) {
                uint8_t *d = (uint8_t *)(uintptr_t)c->page[0] + dst;
                if (k == 0xA4) {
                    const uint8_t *q = c->page[src >> 15] + src;
                    if (w) for (uint32_t i = go; i; i--, d += 2, q += 2) *(u16u *)(void *)d = *(const u16u *)(const void *)q;
                    else for (uint32_t i = go; i; i--) *d++ = *q++;
                    c->r.w[SI] = (uint16_t)(si + bytes);
                } else {
                    const uint32_t v = W(0);
                    if (w) for (uint32_t i = go; i; i--, d += 2) *(u16u *)(void *)d = (uint16_t)v;
                    else for (uint32_t i = go; i; i--) *d++ = (uint8_t)v;
                }
                c->r.w[DI] = (uint16_t)(di + bytes);
                c->r.w[CX] = (uint16_t)(n - go);
                left -= (int32_t)go * e;
                goto rep_done;
            }
        }
        while (n && (left > 0 || WS_MAME)) {
            left -= each;
            const uint32_t sa = SEGA(DS, si), da = (c->base[ES] + di) & 0xFFFFF;
            switch (k) {
            case 0x6C:
                c->icount = left;
                wr8(da, ws_in(c->r.w[DX]));
                if (w) wr8((da + 1) & 0xFFFFF, ws_in(c->r.w[DX] + 1u));
                left = c->icount;
                di += step;
                break;
            case 0x6E:
                c->icount = left;
                if (w) c->icount -= (int32_t)((sa & 1) + (c->r.w[DX] & 1u));
                ws_out(c->r.w[DX], (uint8_t)rd8(sa));
                if (w) ws_out(c->r.w[DX] + 1u, (uint8_t)rd8((sa + 1) & 0xFFFFF));
                left = c->icount;
                si += step;
                break;
            case 0xA4:
                if (w) left -= (int32_t)((sa & 1) + (da & 1)), wr16(da, rd16(sa)); else wr8(da, rd8(sa));
                si += step;
                di += step;
                break;
            case 0xA6:
                if (w) left -= (int32_t)((sa & 1) + (da & 1)), SUB(rd16(sa), rd16(da), 0, 16); else SUB(rd8(sa), rd8(da), 0, 8);
                si += step;
                di += step;
                break;
            case 0xAA:
                if (w) left -= (int32_t)(da & 1), wr16(da, W(0)); else wr8(da, B(0));
                di += step;
                break;
            case 0xAC:
                if (w) left -= (int32_t)(sa & 1), W(0) = (uint16_t)rd16(sa); else B(0) = (uint8_t)rd8(sa);
                si += step;
                break;
            default:
                if (w) left -= (int32_t)(da & 1), SUB(W(0), rd16(da), 0, 16); else SUB(B(0), rd8(da), 0, 8);
                di += step;
                break;
            }
            si &= 0xFFFF;
            di &= 0xFFFF;
            n--;
            if ((k == 0xA6 || k == 0xAE) && ZF() != (rep == 0xF3)) {
                c->r.w[SI] = (uint16_t)si;
                c->r.w[DI] = (uint16_t)di;
                c->r.w[CX] = (uint16_t)n;
                icount = left - (bp != c->base ? PFX : 0);
                NEXT;
            }
        }
        c->r.w[SI] = (uint16_t)si;
        c->r.w[DI] = (uint16_t)di;
        c->r.w[CX] = (uint16_t)n;
rep_done:
        icount = left - (bp != c->base ? PFX : 0);
        if (c->r.w[CX]) pc = start, c->rep = (uint8_t)extra;    // the rest of it later
        NEXT;
    }
}
OP(0xF4) icount -= 4;                               // HALT
        if (!c->irq) {
            c->halted = 1;
            if (bp != c->base) bp = c->base, icount += PFX;
            if (icount > 0) c->idle += (uint32_t)icount, icount = 0;
            JUMP(out);
        }
        IRQ_CHECK(); NEXT;
}
OP(0xF5) c->cf ^= 1; icount -= 4; NEXT; }
OP(0xF6) {
        const uint32_t k = *pc >> 3 & 7;
        const bool reg = *pc >= 0xC0;
        mn = c->mr[*pc].rg;
        if (reg) { pc++; t = B(MRM8); } else { EA(); LIN(); t = rd8(ea); icount -= 1; }
        switch (k) {
        case 0: case 1: LOG(t & FETCH8(), 8); icount -= 1; NEXT;
        case 2: t = ~t; break;
        case 3: t = SUB(0, t, 0, 8); break;
        case 4:
            t *= B(0);
            W(0) = (uint16_t)t;
            c->cf = t > 0xFF;
            c->of = c->cf << 15;
            icount -= 3;
            NEXT;
        case 5:
            t = (uint32_t)((int32_t)(int8_t)t * (int8_t)B(0));
            W(0) = (uint16_t)t;
            c->cf = (int32_t)(int8_t)t != (int32_t)t;
            c->of = c->cf << 15;
            icount -= 3;
            NEXT;
        case 6:
            icount -= 15;
            if (!t || W(0) / t > 0xFF) JUMP(divide_error);
            ea = W(0);
            B(0) = (uint8_t)(ea / t);
            B(1) = (uint8_t)(ea % t);
            NEXT;
        default: {
            icount -= 17;
            const int32_t d = (int8_t)t, a = (int16_t)W(0);
            if (!d) JUMP(divide_error);
            const int32_t q = a / d;
            if (q > 127 || q < -128) JUMP(divide_error);
            B(0) = (uint8_t)q;
            B(1) = (uint8_t)(a % d);
            NEXT;
        }
        }
        icount -= 1;
        if (reg) B(MRM8) = (uint8_t)t; else { wr8(ea, t); icount -= 1; }
        NEXT;
    }
}
OP(0xF7) {
        const uint32_t k = *pc >> 3 & 7;
        const bool reg = *pc >= 0xC0;
        mn = c->mr[*pc].rg;
        if (reg) { pc++; t = W(MRM16); } else { EA(); LIN(); ODD(); t = rd16(ea); icount -= 1; }
        switch (k) {
        case 0: case 1: { const uint32_t v = FETCH16(); LOG(t & v, 16); icount -= 1; NEXT; }
        case 2: t = ~t; break;
        case 3: t = SUB(0, t, 0, 16); break;
        case 4:
            t *= W(0);
            W(0) = (uint16_t)t;
            W(4) = (uint16_t)(t >> 16);
            c->cf = t > 0xFFFF;
            c->of = c->cf << 15;
            icount -= 3;
            NEXT;
        case 5:
            t = (uint32_t)((int32_t)(int16_t)t * (int16_t)W(0));
            W(0) = (uint16_t)t;
            W(4) = (uint16_t)(t >> 16);
            c->cf = (int32_t)(int16_t)t != (int32_t)t;
            c->of = c->cf << 15;
            icount -= 3;
            NEXT;
        case 6: {
            icount -= 23;
            const uint32_t a = (uint32_t)W(4) << 16 | W(0);
            if (W(4) >= t) JUMP(divide_error);           // (0 too)
            W(0) = (uint16_t)(a / t);
            W(4) = (uint16_t)(a % t);
            NEXT;
        }
        default: {
            icount -= 24;
            const int32_t d = (int16_t)t, a = (int32_t)((uint32_t)W(4) << 16 | W(0));
            if (!d || (a == INT32_MIN && d == -1)) JUMP(divide_error);
            const int32_t q = a / d;
            if (q > 32767 || q < -32768) JUMP(divide_error);
            W(0) = (uint16_t)q;
            W(4) = (uint16_t)(a % d);
            NEXT;
        }
        }
        icount -= 1;
        if (reg) W(MRM16) = (uint16_t)t; else { ODD(); wr16(ea, t); icount -= 1; }
        NEXT;
    }
}
OP(0xF8) c->cf = 0; icount -= 4; NEXT; }
OP(0xF9) c->cf = 1; icount -= 4; NEXT; }
OP(0xFA) c->iflag = 0; icount -= 4; NEXT; }
OP(0xFB) c->iflag = 1; icount -= 4; IRQ_CHECK(); NEXT; }
OP(0xFC) c->dflag = 0; icount -= 4; NEXT; }
OP(0xFD) c->dflag = 1; icount -= 4; NEXT; }
OP(0xFE) {
        const uint32_t k = *pc & 0x38;
        mn = c->mr[*pc].rg;
        if (*pc >= 0xC0) { pc++; icount -= 1; t = B(MRM8); B(MRM8) = (uint8_t)(k ? DEC(t, 8) : INC(t, 8)); }
        else { EA(); LIN(); icount -= 3; t = rd8(ea); t = k ? DEC(t, 8) : INC(t, 8); wr8(ea, t); }
        NEXT;
    }
}
// FF: eight more
#define FFG(n) FN(gff_##n) { uint32_t md, mn, ea = 0, t; const bool reg = *pc >= 0xC0; \
    if (reg) { mn = c->mr[*pc].rg; pc++; t = W(MRM16); } else { EA(); LIN(); ODD(); t = rd16(ea); }
FFG(0) t = INC(t, 16); if (reg) { icount -= 1; W(MRM16) = (uint16_t)t; NEXT; } icount -= 3; ODD(); WR16N(ea, t); }
FFG(1) t = DEC(t, 16); if (reg) { icount -= 1; W(MRM16) = (uint16_t)t; NEXT; } icount -= 3; ODD(); WR16N(ea, t); }
FFG(2) icount -= reg ? 5 : 6; ea = IP(); SETPC(t); PUSHN(ea); }
FFG(3) icount -= 12; ODD(); PUSH(c->s[CS]); PUSH(IP()); SETSEG(CS, rd16(ea + 2)); SETPC(t); NEXT; }
FFG(4) icount -= reg ? 4 : 5; SETPC(t); NEXT; }
FFG(5) icount -= 10; ODD(); SETSEG(CS, rd16(ea + 2)); SETPC(t); NEXT; }
FFG(6) icount -= 1; PUSHN(t); }
static const ws_op_t GFF[8] = {gff_0, gff_1, gff_2, gff_3, gff_4, gff_5, gff_6, gff_6};
OP(0xFF) GROUP(GFF); }

// every opcode's function, in order
#define R16(X, h) X(h##0) X(h##1) X(h##2) X(h##3) X(h##4) X(h##5) X(h##6) X(h##7) \
                  X(h##8) X(h##9) X(h##A) X(h##B) X(h##C) X(h##D) X(h##E) X(h##F)
#define NAME(n) L##n,
const ws_op_t ws_ops[256] = {
    R16(NAME, 0x0) R16(NAME, 0x1) R16(NAME, 0x2) R16(NAME, 0x3) R16(NAME, 0x4) R16(NAME, 0x5) R16(NAME, 0x6) R16(NAME, 0x7)
    R16(NAME, 0x8) R16(NAME, 0x9) R16(NAME, 0xA) R16(NAME, 0xB) R16(NAME, 0xC) R16(NAME, 0xD) R16(NAME, 0xE) R16(NAME, 0xF)};

void WS_HOT ws_op_irq(ARGS) { JUMP(irq_after); }

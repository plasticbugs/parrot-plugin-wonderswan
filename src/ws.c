// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// ws.c: the machine around the CPU: the memory map, the cartridge's banks,
// the I/O ports, the DMAs, the timers, the interrupts, the two EEPROMs and
// the clock chip, a line at a time.
#include "ws.h"

#include <string.h>

ws_t ws __attribute__((aligned(8)));

#define P ws.port

// ---- memory -------------------------------------------------------------------------------
void WS_HOT ws_remap(void) {
    const uint8_t *none = ws.rom;                       // (a cartridge without RAM: nothing reads it)
    ws.page[0] = ws.page[1] = ws.iram;
    const uint8_t *lo = ws.sram ? ws.sram + ((uint32_t)P[0xC1] << 16 & ws.sram_mask) - 0x10000 : none - 0x10000, *hi = lo;
    if (ws.wwitch && P[0xCE] & 1) lo = hi = ws.rom + ((uint32_t)P[0xC1] << 16 & ws.rom_mask) - 0x10000;
    else if (ws.sram && ws.sram_mask < 0xFFFF) hi = lo - 0x8000;    // 32K: its upper half is the same again
    ws.page[2] = lo;
    ws.page[3] = hi;
    // (8K: the 32K there hold it four times, which ws_write_slow() sees to)
    ws.sram_win = !ws.sram || (ws.wwitch && P[0xCE] & 1) || ws.sram_mask < 0x7FFF ? 0 : ws.sram_mask < 0xFFFF ? ws.sram_mask + 1 : 0x10000;
    ws.sram_none = ws.sram || ws.wwitch ? 0 : 0xEFFFF;
    ws.sram_w = (uint8_t *)(uintptr_t)lo;
    for (uint32_t p = 2; p < 16; p++) {
        const uint32_t bank = p == 2 ? (uint32_t)P[0xC2] << 16 : p == 3 ? (uint32_t)P[0xC3] << 16 : (uint32_t)P[0xC0] << 20 | p << 16;
        ws.page[2 * p] = ws.page[2 * p + 1] = ws.rom + (bank & ws.rom_mask) - (p << 16);
    }
    ws.page[32] = (const uint8_t *)((uintptr_t)ws.iram - 0x100000);
    ws.pal_new = 1;
    if (ws.boot && !(P[0xA0] & 1)) ws.page[30] = ws.page[31] = ws.boot - 0xF0000;
}

// the WonderWitch's flash, an MBM29DL400: the program's own writes to its disk
static void __attribute__((noinline)) flash_write(uint32_t a, uint32_t v) {
    uint8_t *const rom = (uint8_t *)(uintptr_t)ws.rom;
    const uint32_t at = (((uint32_t)P[0xC1] << 16) | (a & 0xFFFF)) & ws.rom_mask, w = a & 0xFFF;
    switch (ws.flash_state) {
    case 0:
        if (ws.flash_bypass && (v & 0xFF) == 0xA0) ws.flash_state = 4;
        else if (ws.flash_bypass && (v & 0xFF) == 0x90) ws.flash_state = 8;
        else if (w == 0xAAA && v == 0xAA) ws.flash_state = 1;
        break;
    case 1: ws.flash_state = w == 0x555 && v == 0x55 ? 2 : 0; break;
    case 2:
        ws.flash_state = 0;
        if (v == 0xA0) ws.flash_state = 4;
        else if (v == 0x80) ws.flash_state = 5;
        else if (v == 0x20) ws.flash_bypass = 1;
        break;
    case 4:
        rom[at] &= (uint8_t)v;
        ws.flash_state = 0;
        break;
    case 5: ws.flash_state = w == 0xAAA && v == 0xAA ? 6 : 0; break;
    case 6: ws.flash_state = w == 0x555 && v == 0x55 ? 7 : 0; break;
    case 7:
        if (v == 0x30) memset(rom + (at & ~0xFFFFu), 0xFF, 0x10000);
        ws.flash_state = 0;
        break;
    default:
        ws.flash_bypass = 0;
        ws.flash_state = 0;
        break;
    }
}

void WS_HOT ws_write_slow(uint32_t a, uint32_t v) {
    if (a >= 0x100000) {                                // past the end: the internal RAM again
        a -= 0x100000;
        if (a < ws.iram_top) {
            ws.iram[a] = (uint8_t)v;
            return;
        }
    }
    if (a >= 0x20000) return;                           // ROM
    if (a < 0x10000) {                                  // the Color's palettes, or no RAM there
        if (a < WS_PALS || !ws.color || !(P[0x60] & 0x80)) return;    // (the palettes: only in a Color mode)
        ws.iram[a] = (uint8_t)v;
        ws.pal_new = 1;
        return;
    }
    if (ws.wwitch && P[0xCE] & 1) {
        flash_write(a, v);
        return;
    }
    if (!ws.sram) return;
    const uint32_t at = ((uint32_t)P[0xC1] << 16 | (a & 0xFFFF)) & ws.sram_mask;
    if (ws.sram[at] == (uint8_t)v) return;
    for (uint32_t i = at; i == at || i < 0x8000; i += ws.sram_mask + 1) ws.sram[i] = (uint8_t)v;
    ws.sram_dirty = 1;
}
void ws_sram_set(void) {
    if (ws.sram && ws.sram_mask < 0x7FFF)
        for (uint32_t i = ws.sram_mask + 1; i < 0x8000; i += ws.sram_mask + 1) memcpy(ws.sram + i, ws.sram, ws.sram_mask + 1);
}

// ---- interrupts ---------------------------------------------------------------------------
static inline void irq_now(void) { ws.irq = P[0xB4] != 0; }
static inline void irq_raise(uint32_t bit) {
    if (P[0xB2] & bit) {
        P[0xB4] |= (uint8_t)bit;
        ws.irq = 1;
    }
}

// the keys of the groups that port B5 asks for
static uint32_t key_lines(void) {
    const uint32_t s = P[0xB5];
    uint32_t k = 0;
    if (s & 0x10) k |= ws.keys & 15;
    if (s & 0x20) k |= ws.keys >> 4 & 15;
    if (s & 0x40) k |= ws.keys >> 8 & 15;
    return k;
}
// a line that goes up asks for the key interrupt: a key pressed, or a held
// one's group asked for (MAME 0.288 never does)
static void key_irq(uint32_t was) {
    if (key_lines() & ~was && !WS_MAME) irq_raise(WS_INT_KEY);
}

void ws_keys(uint16_t keys) {
    const uint32_t was = key_lines();
    ws.keys = keys;
    key_irq(was);
}

// ---- the EEPROMs --------------------------------------------------------------------------
// One command: `cmd` is the start bit, two bits of opcode and the address,
// `bits` wide. ctrl: what the program asked for.
static void eeprom(uint16_t *m, uint32_t bits, uint32_t cmd, uint32_t ctrl, uint16_t *data, uint8_t *we, uint8_t *dirty) {
    const uint32_t a = cmd & ((1u << bits) - 1), op = cmd >> bits & 3;
    if (ctrl & 0x10) {
        if (op == 2) *data = m[a];
    } else if (ctrl & 0x20) {
        if (op == 1 && *we) {
            if (m[a] != *data) m[a] = *data, *dirty = 1;
        } else if (op == 0 && a >> (bits - 2) == 1 && *we) {    // write all
            for (uint32_t i = 0; i < 1u << bits; i++) m[i] = *data;
            *dirty = 1;
        }
    } else if (ctrl & 0x40) {
        if (op == 3 && *we) {
            m[a] = 0xFFFF;
            *dirty = 1;
        } else if (op == 0) {
            const uint32_t k = a >> (bits - 2);
            if (k == 3) *we = 1;
            else if (k == 0) *we = 0;
            else if (k == 2 && *we) {
                for (uint32_t i = 0; i < 1u << bits; i++) m[i] = 0xFFFF;
                *dirty = 1;
            }
        }
    }
}
static uint32_t log2_of(uint32_t v) {
    uint32_t n = 0;
    while (v > 1) v >>= 1, n++;
    return n;
}

// ---- the clock chip, an S-3511A -------------------------------------------------------------
static uint8_t bcd(uint32_t v) { return (uint8_t)(v / 10 << 4 | v % 10); }
static uint32_t bin(uint32_t v) { return (v >> 4 & 15) * 10 + (v & 15); }
static const uint8_t MDAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
static void rtc_read(uint8_t t[7]) {
    uint32_t s = ws.rtc_secs, d = s / 86400, y = 0, m = 0;
    s %= 86400;
    const uint32_t wd = (d + 6) % 7;                    // 2000-01-01 was a Saturday
    while (d >= 365u + (y % 4 == 0)) d -= 365u + (y % 4 == 0), y++;
    while (d >= MDAYS[m] + (uint32_t)(m == 1 && y % 4 == 0)) d -= MDAYS[m] + (uint32_t)(m == 1 && y % 4 == 0), m++;
    t[0] = bcd(y), t[1] = bcd(m + 1), t[2] = bcd(d + 1), t[3] = (uint8_t)wd;
    t[4] = bcd(s / 3600), t[5] = bcd(s / 60 % 60), t[6] = bcd(s % 60);
}
static void rtc_set(const uint8_t t[7]) {
    const uint32_t y = bin(t[0]) % 100, m = bin(t[1]);
    uint32_t d = bin(t[2]);
    d = d ? d - 1 : 0;
    for (uint32_t i = 0; i < y; i++) d += 365u + (i % 4 == 0);
    for (uint32_t i = 0; i + 1 < m && i < 11; i++) d += MDAYS[i] + (uint32_t)(i == 1 && y % 4 == 0);
    ws.rtc_secs = d * 86400 + bin(t[4] & 0x3F) * 3600 + bin(t[5]) * 60 + bin(t[6]);
}
static void rtc_command(uint32_t v) {
    ws.rtc_cmd = (uint8_t)v;
    ws.rtc_i = ws.rtc_n = 0;
    switch (v & 0x1F) {
    case 0x10:
        ws.rtc_secs = 0;
        break;
    case 0x12: ws.rtc_n = 1; break;
    case 0x13: ws.rtc_n = 1; ws.rtc[0] = 0x40; break;   // 24 hours
    case 0x15: ws.rtc_n = 7; rtc_read(ws.rtc); break;
    case 0x14: ws.rtc_n = 7; break;
    case 0x17: { uint8_t t[7]; rtc_read(t); memcpy(ws.rtc, t + 4, 3); ws.rtc_n = 3; break; }
    case 0x16: ws.rtc_n = 3; break;
    case 0x18: case 0x19: ws.rtc_n = 2; break;
    default: break;
    }
}

// ---- the ports ----------------------------------------------------------------------------
static void gdma(void) {
    if (!(P[0x48] & 0x80)) return;
    P[0x48] &= 0x7F;
    if (!(P[0x60] & 0x80)) return;                      // (Color only)
    uint32_t src = (P[0x40] | (uint32_t)P[0x41] << 8 | (uint32_t)(P[0x42] & 0x0F) << 16) & 0xFFFFE;
    uint32_t dst = (P[0x44] | (uint32_t)P[0x45] << 8) & 0xFFFE, n = (P[0x46] | (uint32_t)P[0x47] << 8) & 0xFFFE;
    const uint32_t step = P[0x48] & 0x40 ? 0xFFFFFFFEu : 2;
    if (!n) return;
    ws.icount -= 5 + (int32_t)n;
    ws.pal_new = 1;
    for (uint32_t i = n; i; i -= 2) {
        const uint8_t *q = ws.page[src >> 15] + src;
        ws.iram[dst] = q[0];
        ws.iram[dst + 1] = q[1];
        src = (src + step) & 0xFFFFE;
        dst = (dst + step) & 0xFFFE;
    }
    P[0x40] = (uint8_t)src, P[0x41] = (uint8_t)(src >> 8), P[0x42] = (uint8_t)(src >> 16);
    P[0x44] = (uint8_t)dst, P[0x45] = (uint8_t)(dst >> 8);
    P[0x46] = P[0x47] = 0;
}

uint8_t WS_HOT ws_in(uint32_t p) {
    p &= 0xFF;                                          // (only 8 bits reach the ports)
    switch (p) {
    case 0x02: return ws.line;
    case 0x4A: return (uint8_t)ws.sdma_src;
    case 0x4B: return (uint8_t)(ws.sdma_src >> 8);
    case 0x4C: return (uint8_t)(ws.sdma_src >> 16);
    case 0x4E: return (uint8_t)ws.sdma_len;
    case 0x4F: return (uint8_t)(ws.sdma_len >> 8);
    case 0x50: return (uint8_t)(ws.sdma_len >> 16);
    case 0xA0: return (uint8_t)((P[0xA0] & ~0x82) | 0x80 | (ws.color ? 2 : 0));
    case 0xA8: return (uint8_t)ws.htimer;
    case 0xA9: return (uint8_t)(ws.htimer >> 8);
    case 0xAA: return (uint8_t)ws.vtimer;
    case 0xAB: return (uint8_t)(ws.vtimer >> 8);
    case 0xB0: {
        uint32_t s = P[0xB4] & P[0xB2], n = 7;
        if (!s) return P[0xB0];
        while (!(s & 0x80)) s <<= 1, n--;
        return (uint8_t)((P[0xB0] & 0xF8) | n);
    }
    case 0xB1: return 0xFF;
    case 0xB3: return P[0xB3] & 0x80 ? (uint8_t)((P[0xB3] & 0xC0) | 4) : (uint8_t)(P[0xB3] & 0xC0);
    case 0xB5: return (uint8_t)((P[0xB5] & 0x70) | key_lines());
    case 0xB6: case 0xB7: return 0;                     // (write only)
    case 0xBA: return (uint8_t)ws.ieep_data;
    case 0xBB: return (uint8_t)(ws.ieep_data >> 8);
    case 0xBE: return (uint8_t)((P[0xBE] & 0x80) | 3);
    case 0xC4: return (uint8_t)ws.ceep_data;
    case 0xC5: return (uint8_t)(ws.ceep_data >> 8);
    case 0xC8: return ws.ceep ? 3 : 0x90;
    case 0xCA: return ws.rtc_on ? (uint8_t)(ws.rtc_cmd | 0x80) : 0x90;
    case 0xCB:
        if (!ws.rtc_on) return 0x90;
        return ws.rtc_i < ws.rtc_n ? ws.rtc[ws.rtc_i++] : 0x80;
    default:
        if ((p >= 0x80 && p < 0xA0) || (p >= 0x64 && p < 0x6C)) return ws_snd_in(p);
        return P[p];
    }
}

void WS_HOT ws_out(uint32_t p, uint8_t v) {
    p &= 0xFF;
    if ((p >= 0x80 && p < 0xA0) || (p >= 0x64 && p < 0x6C)) {
        ws_snd_out(p, v);
        return;
    }
    const uint8_t was = P[p];
    P[p] = v;
    switch (p) {
    case 0x48: gdma(); break;
    case 0x4A: ws.sdma_src = (ws.sdma_src & 0xFFF00) | v; break;
    case 0x4B: ws.sdma_src = (ws.sdma_src & 0xF00FF) | (uint32_t)v << 8; break;
    case 0x4C: ws.sdma_src = (ws.sdma_src & 0x0FFFF) | (uint32_t)(v & 15) << 16; break;
    case 0x4E: ws.sdma_len = (ws.sdma_len & 0xFFF00) | v; break;
    case 0x4F: ws.sdma_len = (ws.sdma_len & 0xF00FF) | (uint32_t)v << 8; break;
    case 0x50: ws.sdma_len = (ws.sdma_len & 0x0FFFF) | (uint32_t)(v & 15) << 16; break;
    case 0x52:
        if (v & 0x80 && !(was & 0x80)) ws.sdma_t = 0;
        break;
    case 0x60: ws.iram_top = ws.color ? WS_PALS : 0x4000; break;
    case 0xA0: P[0xA0] = (uint8_t)(v | (was & 1)); ws_remap(); break;
    case 0xA2:
        if (v & 1 && !(was & 1)) ws.htimer = (uint16_t)(P[0xA4] | P[0xA5] << 8);
        if (v & 4 && !(was & 4)) ws.vtimer = (uint16_t)(P[0xA6] | P[0xA7] << 8);
        break;
    case 0xA4: case 0xA5: ws.htimer = (uint16_t)(P[0xA4] | P[0xA5] << 8); break;
    case 0xA6: case 0xA7: ws.vtimer = (uint16_t)(P[0xA6] | P[0xA7] << 8); break;
    case 0xB0: P[0xB0] = v; break;
    case 0xB2:
        P[0xB4] &= v;
        // (an empty transmitter asks as long as the serial port is on)
        if (P[0xB3] & 0x80) irq_raise(WS_INT_TX);
        irq_now();
        break;
    case 0xB3:
        if (v & 0x80) irq_raise(WS_INT_TX);
        break;
    case 0xB4: P[0xB4] = was; break;
    case 0xB5: {
        P[0xB5] = was;
        const uint32_t lines = key_lines();
        P[0xB5] = v;
        key_irq(lines);
        break;
    }
    case 0xB6:
        P[0xB4] &= (uint8_t)~v;
        if (P[0xB3] & 0x80) irq_raise(WS_INT_TX);
        irq_now();
        break;
    case 0xBA: ws.ieep_data = (uint16_t)((ws.ieep_data & 0xFF00) | v); break;
    case 0xBB: ws.ieep_data = (uint16_t)((ws.ieep_data & 0x00FF) | v << 8); break;
    case 0xBE:
        eeprom(ws.ieep, ws.color && P[0x60] & 0x80 ? 10 : 6, P[0xBC] | (uint32_t)P[0xBD] << 8, v, &ws.ieep_data, &ws.ieep_we, &ws.ieep_dirty);
        break;
    case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xCE: ws_remap(); break;
    case 0xC4: ws.ceep_data = (uint16_t)((ws.ceep_data & 0xFF00) | v); break;
    case 0xC5: ws.ceep_data = (uint16_t)((ws.ceep_data & 0x00FF) | v << 8); break;
    case 0xC8:
        if (ws.ceep) eeprom(ws.ceep, log2_of(ws.ceep_words), P[0xC6] | (uint32_t)P[0xC7] << 8, v, &ws.ceep_data, &ws.ceep_we, &ws.ceep_dirty);
        break;
    case 0xCA:
        if (ws.rtc_on) rtc_command(v);
        break;
    case 0xCB:
        if (ws.rtc_on && ws.rtc_i < ws.rtc_n) {
            ws.rtc[ws.rtc_i++] = v;
            if (ws.rtc_i == ws.rtc_n) {
                if ((ws.rtc_cmd & 0x1F) == 0x14) rtc_set(ws.rtc);
                if ((ws.rtc_cmd & 0x1F) == 0x16) {
                    uint8_t t[7];
                    rtc_read(t);
                    memcpy(t + 4, ws.rtc, 3);
                    rtc_set(t);
                }
            }
        }
        break;
    default: break;
    }
}

// ---- the sound DMA --------------------------------------------------------------------------
static const uint16_t SDMA_T[4] = {768, 512, 256, 128};
static void WS_HOT sdma(void) {
    const uint32_t ctl = P[0x52];
    if (ctl & 4) {                                      // held: silence, and the place stays
        if (ctl & 0x10) ws_snd_hyper(0);
        else ws_snd_out(0x89, 0);
        return;
    }
    const uint8_t v = (uint8_t)ws_rd8(ws.sdma_src);
    if (ctl & 0x10) ws_snd_hyper(v);
    else ws_snd_out(0x89, v);
    ws.sdma_src = (ws.sdma_src + (ctl & 0x40 ? 0xFFFFFu : 1u)) & 0xFFFFF;
    if (--ws.sdma_len == 0) {
        if (ctl & 8) {
            ws.sdma_src = P[0x4A] | (uint32_t)P[0x4B] << 8 | (uint32_t)(P[0x4C] & 15) << 16;
            ws.sdma_len = P[0x4E] | (uint32_t)P[0x4F] << 8 | (uint32_t)(P[0x50] & 15) << 16;
        } else {
            P[0x52] &= 0x7F;
        }
    }
}

// ---- a line ---------------------------------------------------------------------------------
bool WS_HOT ws_line(void) {
    // the line's start
    const uint32_t line = ws.line, y = WS_MAME ? (line ? line : WS_LINES) - 1 : line;    // (MAME's events come a line late)
    if (y == P[0x03]) irq_raise(WS_INT_LINE);
    if (y == WS_H) {
#if WS_MAME                                             // (MAME shows the sprites of the frame before)
        static uint8_t later[512], later_n;
        uint8_t held[512];
        const uint8_t held_n = later_n;
        memcpy(held, later, sizeof held);
#endif
        ws.spr_n = P[0x06] > 128 ? 128 : P[0x06];
        const uint32_t base = (P[0x04] & (P[0x60] & 0x80 ? 0x3Fu : 0x1Fu)) << 9;
        for (uint32_t i = 0; i < ws.spr_n; i++) {
            const uint32_t *const from = (const uint32_t *)(const void *)(ws.iram + base + ((P[0x05] + i) & 127) * 4);
            ((uint32_t *)(void *)ws.spr)[i] = *from;
        }
#if WS_MAME
        for (int i = 0; i < 512; i++) { const uint8_t v = ws.spr[i]; ws.spr[i] = held[i]; later[i] = v; }
        later_n = ws.spr_n;
        ws.spr_n = held_n;
#endif
        irq_raise(WS_INT_VBLANK);
        if (P[0xA2] & 4 && ws.vtimer) {
            if (--ws.vtimer == 0) {
                irq_raise(WS_INT_VTIMER);
                if (P[0xA2] & 8) ws.vtimer = (uint16_t)(P[0xA6] | P[0xA7] << 8);
            }
        }
        ws.frames++;
    }
    if (P[0xA2] & 1 && ws.htimer) {
        if (--ws.htimer == 0) {
            irq_raise(WS_INT_HTIMER);
            if (P[0xA2] & 2) ws.htimer = (uint16_t)(P[0xA4] | P[0xA5] << 8);
        }
    }
    if (ws.rtc_on && ++ws.rtc_lines == WS_CLOCK / WS_LINE_T) ws.rtc_lines = 0, ws.rtc_secs++;
    // its 256 cycles
    if (P[0x52] & 0x80) {
        int32_t left = WS_LINE_T;
        while (left) {
            const int32_t period = SDMA_T[P[0x52] & 3], next = period - ws.sdma_t;
            const int32_t n = next < 1 ? 1 : next < left ? next : left;
            left -= n;
            ws.slice_end = WS_LINE_T - left;
            ws_cpu_run(n);
            ws.sdma_t += n;
            if (ws.sdma_t >= period && P[0x52] & 0x80) {
                ws.sdma_t = 0;
                sdma();
            }
        }
    } else {
        ws.slice_end = WS_LINE_T;
        ws_cpu_run(WS_LINE_T);
    }
    ws_snd_line();
    ws.line = (uint8_t)(line + 1 == WS_LINES ? 0 : line + 1);
    return line == WS_H - 1;
}

// ---- a game goes in -------------------------------------------------------------------------
// The save a cartridge has, by byte 5 of its last ten
uint32_t ws_save_size(const uint8_t *f, uint32_t *sram, uint32_t *eep) {
    *sram = *eep = 0;
    switch (f[5]) {
    case 0x01: *sram = 0x2000; break;                   // (8K; some lists say 64 Kbit)
    case 0x02: *sram = 0x8000; break;
    case 0x03: *sram = 0x20000; break;
    case 0x04: *sram = 0x40000; break;
    case 0x05: *sram = 0x80000; break;
    case 0x10: *eep = 128; break;
    case 0x20: *eep = 2048; break;
    case 0x50: *eep = 1024; break;
    default: break;
    }
    return *sram + *eep;
}

bool ws_open(const uint8_t *rom, uint32_t rom_size, uint8_t *sram, uint32_t sram_size, uint16_t *ceep, bool color) {
    if (rom_size < 0x10000 || rom_size & (rom_size - 1)) return false;
    memset(&ws, 0, offsetof(ws_t, iram));
    ws.rom = rom;
    ws.rom_mask = rom_size - 1;
    const uint8_t *const f = rom + rom_size - 10;
    uint32_t s, e;
    ws_save_size(f, &s, &e);
    if (s && sram && sram_size >= (s < 0x8000 ? 0x8000 : s)) ws.sram = sram, ws.sram_mask = s - 1;
    if (e && ceep) ws.ceep = ceep, ws.ceep_words = e / 2;
    ws.color = color;
    ws.vertical = f[6] & 1;
    ws.rtc_on = f[7] & 1;
    ws.wwitch = f[5] == 0x04 && f[4] == 0x02;           // (the WonderWitch's own: 256K of RAM and a flash)
    return true;
}

// What the boot ROM leaves behind, read from the real ones as they jump to
// the cartridge (test/README.md, "The boot ROM's work").
void ws_reset(void) {
    memset(ws.iram, 0, sizeof ws.iram);
    memset(ws.port, 0, sizeof ws.port);
    ws.iram_top = ws.color ? WS_PALS : 0x4000;
    P[0xC0] = P[0xC1] = P[0xC2] = P[0xC3] = 0xFF;
    ws_flags_set(0xF002);
    memset(ws.r.w, 0, sizeof ws.r.w);
    memset(ws.s, 0, sizeof ws.s);
    memset(ws.base, 0, sizeof ws.base);
    ws_snd_reset();
    ws_cpu_init();
    ws.s[CS] = 0xFFFF;
    ws.base[CS] = 0xFFFF0;
    if (!ws.boot) {                                     // as the boot ROM jumps to the cartridge
        static const uint8_t COLOR[][2] = {{0x14, 0x01}, {0x60, 0x0A}, {0xA0, 0x87}, {0xB5, 0x40}, {0xBC, 0x42}, {0xBD, 0x14}, {0xBE, 0x80}};
        static const uint8_t MONO[][2] = {
            {0x14, 0x01}, {0x16, 0x9E}, {0x17, 0x9B}, {0x1C, 0x20}, {0x1D, 0x64}, {0x1E, 0xA8}, {0x1F, 0xFC}, {0x21, 0x70},
            {0x23, 0x50}, {0x25, 0x40}, {0x27, 0x30}, {0x29, 0x20}, {0x2B, 0x10}, {0x30, 0x30}, {0x31, 0x75}, {0x80, 0xE6},
            {0x81, 0x07}, {0x82, 0xE6}, {0x83, 0x07}, {0xA0, 0x85}, {0xB5, 0x40}, {0xBA, 0x01}, {0xBC, 0x7F}, {0xBD, 0x01}, {0xBE, 0x80}};
        if (ws.color) for (uint32_t i = 0; i < sizeof COLOR / 2; i++) P[COLOR[i][0]] = COLOR[i][1];
        else for (uint32_t i = 0; i < sizeof MONO / 2; i++) P[MONO[i][0]] = MONO[i][1];
        if (ws.color) memset(ws.iram + 0xFE00, 0xFF, 0x200);
        static const uint16_t RC[8] = {0xFF87, 0, 1, 0x43, 0x2000, 0, 0x435, 0x40B}, RM[8] = {0xFF85, 0, 1, 0x40, 0x2000, 0, 0x23D, 0x40D};
        memcpy(ws.r.w, ws.color ? RC : RM, sizeof RC);
        ws.s[DS] = ws.color ? 0xFE00 : 0xFF00;
        ws.base[DS] = (uint32_t)ws.s[DS] << 4;
        ws_flags_set(ws.color ? 0xF086 : 0xF082);
        ws.line = ws.color ? 66 : 88;
    }
    ws_sram_set();
    ws_remap();
}

// The unit's EEPROM as its owner may have left it: the name games show
// (0 a space, 1-10 the digits, 11-36 the letters), and the birthday.
void ws_unit_defaults(void) {
    static const uint8_t OWNER[24] = {33, 25, 24, 14, 15, 28, 29, 33, 11, 24, 0, 0, 0, 0, 0, 0, 0x20, 0x00, 0x01, 0x01, 1, 1, 0, 0};
    memset(ws.ieep, 0, sizeof ws.ieep);
    memcpy((uint8_t *)ws.ieep + 0x60, OWNER, sizeof OWNER);
}

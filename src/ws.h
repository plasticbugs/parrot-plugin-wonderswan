// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// ws.h: a WonderSwan and WonderSwan Color, for the cart's M33.
//
// ws_line() runs one of the LCD's 159 lines (256 CPU cycles, 75.47 frames a
// second): the CPU, then the DMA, sound, timers and interrupts, and the
// line's pixels when a picture is wanted. One machine, in `ws`.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#define WS_HOT __attribute__((section(".time_critical.ws")))
#else
#define WS_HOT
#endif

#ifndef WS_MAME                         // 1: as MAME 0.288 has it, where it differs (the tests: test/README.md)
#define WS_MAME 0
#endif

#define WS_CLOCK      3072000
#define WS_LINE_T     256           // CPU cycles a line
#define WS_LINES      159           // lines a frame, as a game leaves VTOTAL
#define WS_PALS       0xFE00        // the Color's 16 palettes, in the internal RAM
#define WS_W          224
#define WS_H          144

// registers in the order the instructions number them
enum { AX, CX, DX, BX, SP, BP, SI, DI, RZERO };
enum { ES, CS, SS, DS };

// interrupts (bits of ports B2, B4 and B6)
enum {
    WS_INT_TX = 0x01, WS_INT_KEY = 0x02, WS_INT_CART = 0x04, WS_INT_RX = 0x08,
    WS_INT_LINE = 0x10, WS_INT_VTIMER = 0x20, WS_INT_VBLANK = 0x40, WS_INT_HTIMER = 0x80,
};

// ws_keys(): the twelve buttons
enum {
    WS_Y1 = 0x001, WS_Y2 = 0x002, WS_Y3 = 0x004, WS_Y4 = 0x008,    // up right down left
    WS_X1 = 0x010, WS_X2 = 0x020, WS_X3 = 0x040, WS_X4 = 0x080,
    WS_START = 0x200, WS_A = 0x400, WS_B = 0x800,
};

// a ModRM byte, as two words. ad: the address's two registers (byte offsets
// in r), bits 16-19 its segment (a byte offset in base), bit 24 two registers
// (a cycle more), bits 25-26 the displacement's bytes. rg: the byte offsets
// in r of its reg8, reg16, rm8 and rm16.
typedef struct {
    uint32_t ad, rg;
} ws_mr_t;
typedef struct ws ws_t;
typedef void (*ws_op_t)(ws_t *c, const uint8_t *pc, int32_t icount, const uint32_t *bp);

struct ws {
    // ---- the CPU (first, so an instruction's code reaches it in one load) ----
    union {
        uint16_t w[10];             // w[RZERO] is always 0: an address with one register or none
        uint8_t b[20];
    } r;
    uint16_t s[4];                  // ES CS SS DS
    uint32_t base[4];               // each one << 4
    uint32_t iram_top;              // writes below this go to the internal RAM: 0x4000 or WS_PALS
    uint32_t cf;                    // carry: 0 or 1
    int32_t res;                    // zero: (uint16_t)res == 0; sign: res < 0; parity: bits 0-7 ^ bits 16-23
    uint32_t of;                    // overflow: bit 15 ^ bit 16
    uint32_t af;                    // half carry: bit 4
    uint8_t iflag, dflag, tflag, mflag;
    uint8_t halted;
    uint8_t rep;                    // a repeated instruction goes on: the cycles of its start, paid
    uint8_t irq;                    // an interrupt waits (irq_status is not 0)
    uint16_t ip;                    // between runs
    int32_t icount;                 // cycles left of the slice, when a port is read or written
    int32_t slice_end;              // where in the line the slice ends
    uint32_t loop_n;
    uint32_t loop_regs[7];
    int32_t loop_icount;
    uint8_t loop_ok;
    uint8_t color;                  // a WonderSwan Color (or a SwanCrystal)

    // ---- where things are (not in a saved state) ----
    const uint8_t *csb;             // the bus's page of the running code: pc - csb is IP
    uint32_t pbase[4];              // the segments under a prefix: all the one it names
    uint32_t ea, arg;               // to the CPU's rarer parts
    const uint8_t *loop_pc, *loop_end;   // the last short jump back went here, from there
    const uint8_t *page[33];        // each 32K of the bus, less its own address: page[a >> 15][a]; past the end the first again
    ws_op_t op[256];
    ws_mr_t mr[256];
    uint8_t *sram_w;                // the bank of the cartridge's RAM at 10000, less that
    uint32_t sram_win;              // the bytes of it that writes go straight to, or 0
    uint32_t sram_none;             // the bytes from 10000 on where a write does nothing
    uint8_t *sram;                  // the cartridge's RAM, or NULL
    const uint8_t *rom;
    uint16_t *ceep;                 // the cartridge's EEPROM, or NULL
    const uint8_t *boot;            // 64K: the ROM's top page with a boot ROM over its end, until port A0 bit 0, or NULL

    // ---- the rest ----
    uint32_t sram_mask;             // its size - 1
    uint8_t sram_dirty;             // written since the plugin last looked
    uint32_t rom_mask;              // its size - 1 (a power of two)
    uint8_t wwitch;                 // a WonderWitch cartridge: its ROM is a flash the program writes
    uint8_t flash_state, flash_bypass;
    uint8_t port[256];              // the I/O ports as written
    uint8_t line;                   // the line being drawn
    uint32_t frames;                // since power on
    uint16_t htimer, vtimer;        // the two timers' counts
    uint32_t sdma_src, sdma_len;    // the sound DMA's, reloaded when it repeats
    int32_t sdma_t;
    uint16_t keys;
    uint16_t ieep[1024];            // the unit's EEPROM: 2 KB (Color), 128 bytes (mono)
    uint8_t ieep_dirty, ieep_we;
    uint32_t ceep_words;
    uint8_t ceep_dirty, ceep_we;
    uint16_t ieep_data, ceep_data;
    uint8_t rtc_cmd, rtc_i, rtc_n, rtc[8], rtc_on;
    uint32_t rtc_secs;              // seconds since 2000-01-01
    uint32_t rtc_lines;
    uint8_t vertical;               // the cartridge says: played with the unit on its side
    uint8_t int_level;              // the interrupts that stay up as long as their cause does
    uint8_t spr_n;                  // the sprites latched for the next frame
    uint8_t spr[512] __attribute__((aligned(4)));
    uint8_t pal_new;                // the Color's palettes were written since the last line drawn
    uint32_t idle;                  // cycles taken at once in wait loops and HALT
    uint8_t iram[0x10000 + 4];
};
extern ws_t ws;

#ifdef WS_TRACE                         // the tests': each instruction before it runs
void ws_trace(uint32_t cs, uint32_t ip, const uint8_t *pc, int32_t left);
#endif

// 4 when the last result's low byte (bits 0-7 ^ bits 16-23) is even, or 0
static inline uint32_t ws_parity(int32_t res) {
    uint32_t x = (uint32_t)(res ^ res >> 16);
    x ^= x >> 4;
    return (0x9669u >> (x & 15) & 1) << 2;
}


// ---- ws.c ----
// rom: a power of two bytes; sram: room for the cartridge's RAM, or NULL
bool ws_open(const uint8_t *rom, uint32_t rom_size, uint8_t *sram, uint32_t sram_size, uint16_t *ceep, bool color);
uint32_t ws_save_size(const uint8_t *footer, uint32_t *sram, uint32_t *eeprom);
void ws_reset(void);
void ws_unit_defaults(void);        // the unit's own EEPROM, new
void ws_keys(uint16_t keys);        // WS_*, held now
bool ws_line(void);                 // one line; true when it was the frame's last picture line (143)
uint8_t ws_in(uint32_t port);
void ws_out(uint32_t port, uint8_t v);
void ws_sram_set(void);             // after the cartridge's RAM is filled from outside, before ws_remap()
void ws_remap(void);                // page[] again (after a state is read)
void ws_write_slow(uint32_t a, uint32_t v);
// A saved state is ws up to WS_STATE_1 and from WS_STATE_2 on, then the
// sound's (ws_snd_state). ws_remap() after loading.
#define WS_STATE_1    (offsetof(ws_t, color) + 1)
#define WS_STATE_2    offsetof(ws_t, sram_mask)
#define WS_STATE_N2   (offsetof(ws_t, iram) + sizeof ws.iram - WS_STATE_2)
void ws_flags_set(uint32_t psw);
uint32_t ws_flags(void);

// ---- wscpu.c ----
void ws_cpu_run(int32_t cycles);    // adds cycles and runs until they're used
void ws_cpu_init(void);

// ---- wsops.c ----
extern const ws_op_t ws_ops[256];
void ws_op_irq(ws_t *c, const uint8_t *pc, int32_t icount, const uint32_t *bp);   // the waiting interrupt, then as ws_ops

// ---- wsvid.c ----
// one line of 224 of the console's colours (1-15)
void ws_draw_line(int y, uint8_t *out);
void ws_vid_init(void);
void ws_vid_frame(void);            // before a drawn frame's line 0

// ---- wssnd.c ----
#define WS_SND_MAX 512
void ws_snd_reset(void);
void ws_snd_rate(uint32_t cycles_q16);   // the CPU's cycles a sample
void ws_snd_quiet(bool on);         // no samples are wanted: only what the program can see is kept
void ws_snd_sync(void);             // up to the CPU's cycle, before a sound register changes
void ws_snd_line(void);             // a line has ended
int ws_snd_ready(void);             // samples made and not taken
void ws_snd_take(int16_t *out, int n);
void ws_snd_out(uint32_t port, uint8_t v);
uint8_t ws_snd_in(uint32_t port);
void ws_snd_hyper(uint8_t v);
void *ws_snd_state(uint32_t *size);   // for a saved state

static inline uint32_t ws_rd8(uint32_t a) { return ws.page[a >> 15][a]; }
static inline uint32_t ws_rd16(uint32_t a) { const uint8_t *p = ws.page[a >> 15] + a; return p[0] | (uint32_t)p[1] << 8; }

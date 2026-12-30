// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// WonderSwan: plays WonderSwan and WonderSwan Color games from the card.
//
// Core 1 is the cartridge and the SDK's. Core 0 is this file's loop: the
// game loaded into the PSRAM, then a list at a time (game.h), the controls
// (ctl.h), the card (card.h) and the options page.
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "arcade/arclist.h"
#include "arcade/arcrun.h"
#include "card.h"
#include "ctl.h"
#include "cvdiag.h"
#include "cvframes.h"
#include "cvinput.h"
#include "cvpsram.h"
#include "cvsd.h"
#include "cvusb.h"
#include "game.h"
#include "gbkernel.h"           // made by the build
#include "handoff.h"            // made by the build
#include "load.h"
#include "page.h"
#include "view.h"
#include "ws.h"
#include "wscolor.h"

#define NAME "WonderSwan"
#define RAM_HERE 0x8000                         // a cartridge RAM up to this is in the chip's own RAM
// (and a cartridge's EEPROM: none has both. While a game loads, the loader's tables)
static uint8_t near_ram[RAM_HERE] __attribute__((aligned(4)));

static uint8_t list[NESCV_LIST_MAX] __attribute__((aligned(4)));
static size_t len;
static bool pending;
static cvin_t in;
static arc_late_t late;

uint32_t game_us(void) { return time_us_32(); }

static ctl_t controls(void) {
    uint8_t joy, fire, key;
    cvf_input(&joy, &fire, &key);
    cvin_frame(&in, joy, fire, key);
    gamepad_t p;
    const bool pad = cvusb_pad(0, &p);
    return ctl_read(&in, pad ? &p : NULL, view_mode() != VIEW_UPRIGHT);
}

// ---- a page's loop -------------------------------------------------------------------------
// Called often while a page is up: the SDK's work, and the page's lists. True: a list has gone.
static bool page_turn(void) {
    cvf_task(time_us_32());
    cvusb_task();
    if (pending && !cvf_publish(list, len)) return false;
    pending = false;
    page_step();
    len = game_page_list(list);
    pending = true;
    return true;
}

// (called between sectors: it does something when there's a list to make, or a millisecond has gone)
static void reading(uint32_t permille) {
    static uint32_t last;
    (void)permille;
    if (time_us_32() - last < 1000 && pending && cvf_waiting()) return;
    last = time_us_32();
    page_turn();
}
static void loading(uint32_t permille) {
    page_bar(12, permille);
    reading(permille);
}

static void __attribute__((noreturn)) stop(const char *what, const char *more) {
    static char note[33];
    snprintf(note, sizeof note, "%.32s", what);
    cvf_note(note);
    page_clear();
    page_row(3, PAGE_TITLE, "%s", NAME);
    page_row(10, PAGE_BAD, "%s", what);
    page_row(12, PAGE_TEXT, "%s", more);
    page_row(20, PAGE_DIM, "RESET: BACK TO THE MENU");
    for (;;) page_turn();
}

// ---- the options -----------------------------------------------------------------------------
static uint8_t opts;
static bool has_save;
static const char *save_why;
static const char *const VIEWS[3] = {"UPRIGHT", "SIDEWAYS, ALL OF IT", "SIDEWAYS, MOVING"};

static void options_now(void) { opts = card_options(); }
static uint8_t first_options(void) { return (uint8_t)(OPT_SET | (ws.vertical ? VIEW_FIT << OPT_VIEW_AT : 0)); }
static int opt_view(void) { const int v = opts >> OPT_VIEW_AT & 3; return v > VIEW_MOVE ? VIEW_UPRIGHT : v; }

static void help(bool side) {
    page_row(15, PAGE_DIM, side ? "STICK: Y PAD  FIRES: X4 X3" : "STICK: X PAD  FIRES: B A");
    page_row(16, PAGE_DIM, side ? "2 6 8 4: X PAD  1: A  3: B" : "2 6 8 4: Y PAD");
    page_row(17, PAGE_DIM, side ? "7 9: MOVE THE VIEW" : "");
    page_row(18, PAGE_DIM, "*: START  #: THIS PAGE");
}

static void working(uint32_t permille) {
    page_bar(13, permille);
    page_turn();
}

enum { M_BACK, M_SOUND, M_VIEW, M_SAVE, M_LOAD, M_RESET, M_ITEMS };
static void options_page(void) {
    int at = 0;
    const char *said = has_save && save_why ? save_why : "";
    uint8_t color = has_save && save_why ? PAGE_BAD : PAGE_TEXT;
    ws_keys(0);
    game_pause();
    page_clear();
    page_row(1, PAGE_TITLE, "%s", NAME);
    uint32_t held = ~0u;                                // (what opened the page isn't a press on it)
    for (bool open = true; open;) {
        page_row(4, at == M_BACK ? PAGE_PICK : PAGE_TEXT, "%s BACK TO THE GAME", at == M_BACK ? "-" : " ");
        page_row(5, at == M_SOUND ? PAGE_PICK : PAGE_TEXT, "%s SOUND: %s", at == M_SOUND ? "-" : " ", opts & OPT_TONES ? "TONES" : "SAMPLES");
        page_row(6, at == M_VIEW ? PAGE_PICK : PAGE_TEXT, "%s %s", at == M_VIEW ? "-" : " ", VIEWS[opt_view()]);
        page_row(7, at == M_SAVE ? PAGE_PICK : PAGE_TEXT, "%s SAVE THE STATE", at == M_SAVE ? "-" : " ");
        page_row(8, at == M_LOAD ? PAGE_PICK : PAGE_TEXT, "%s LOAD THE STATE", at == M_LOAD ? "-" : " ");
        page_row(9, at == M_RESET ? PAGE_PICK : PAGE_TEXT, "%s RESET THE GAME", at == M_RESET ? "-" : " ");
        page_row(12, color, "%s", said);
        help(opt_view() != VIEW_UPRIGHT);
        page_row(21, PAGE_DIM, "FIRE: PICK  # OR RESUME");
        while (!page_turn()) {}
        // the stick and the fires, the console's or the pad's
        (void)controls();
        cvin_update(&in);
        const uint32_t now = in.held | (in.console_key == CVIN_HASH || in.key == CVIN_HASH ? 0x100u : 0);
        gamepad_t p;
        const uint32_t minus = cvusb_pad(0, &p) && p.buttons & GP_MINUS ? 0x100 : 0;
        const uint32_t went = (now | minus) & ~held;
        held = now | minus;
        if (went & CVIN_UP) at = (at + M_ITEMS - 1) % M_ITEMS;
        if (went & CVIN_DOWN) at = (at + 1) % M_ITEMS;
        if (went & 0x100) open = false;
        const bool fire = went & (CVIN_FIRE_L | CVIN_FIRE_R);
        const int turn = went & CVIN_LEFT ? -1 : went & CVIN_RIGHT || fire ? 1 : 0;
        if (went) said = "", color = PAGE_TEXT;
        if (at == M_SOUND && turn) {
            opts ^= OPT_TONES;
            game_sound(!(opts & OPT_TONES));
            game_pause();
        } else if (at == M_VIEW && turn) {
            opts = (uint8_t)((opts & ~OPT_VIEW) | (opt_view() + 3 + turn) % 3 << OPT_VIEW_AT);
        } else if (fire) {
            if (at == M_BACK) open = false;
            if (at == M_SAVE || at == M_LOAD) {
                page_row(12, PAGE_TEXT, at == M_SAVE ? "SAVING" : "LOADING");
                working(0);
                const char *bad = at == M_SAVE ? card_state_save(working) : card_state_load(working);
                page_row(13, PAGE_TEXT, "%s", "");
                said = bad ? bad : at == M_SAVE ? "THE STATE IS SAVED" : "";
                color = bad ? PAGE_BAD : PAGE_TEXT;
                if (at == M_LOAD && !bad) open = false;
            }
            if (at == M_RESET) {
                ws_reset();
                open = false;
            }
        }
    }
    card_set_options(opts);
    page_clear();
    game_view(opt_view());
    game_resume();
}

// ---- the start ---------------------------------------------------------------------------------
static void start(void) {
    page_clear();
    page_row(3, PAGE_TITLE, "%s", NAME);
    const cvl_t *b = cvf_launch();
    if (!cvpsram_init()) stop("THE CART'S MEMORY ISN'T THERE", "THIS PLUGIN NEEDS ITS 8 MB");
    if (!b || !b->path[0]) stop("NO GAME YET", "PICK A .WS OR .WSC FILE");
    const char *slash = strrchr(b->path, '/'), *name = slash ? slash + 1 : b->path;
    page_row(9, PAGE_TEXT, "%s", name);
    page_row(20, PAGE_DIM, "RESET: BACK TO THE MENU");
    page_bar(12, 0);
    for (int i = 0; i < 6; i++) while (!page_turn()) {}
    uint32_t size;
    const int r = card_open_game(b, &size);
    if (r != FS_OK) stop(r == FS_EIO ? "THE CARD DIDN'T START" : "THE GAME WON'T OPEN", "TRY IT AGAIN");
    uint8_t *const rom = CVPSRAM_CACHED;
    load_game_t g;
    switch (load_game(name, size, rom, CVPSRAM_SIZE, card_read_game, loading, near_ram, &g)) {
    case LOAD_OK: break;
    case LOAD_READ: stop("THE CARD DIDN'T READ", "TRY IT AGAIN");
    case LOAD_BIG: stop("THE GAME IS TOO BIG", "8 MB IS THE MOST");
    case LOAD_NO_GAME: stop("NO GAME IN THIS FILE", "IT WANTS A .WS OR .WSC");
    default: stop("THE FILE IS DAMAGED", "ITS CHECKSUM IS WRONG");
    }
    uint32_t ram, eep;
    ws_save_size(rom + g.room - 10, &ram, &eep);
    const uint32_t far_ = ram > RAM_HERE ? ram : 0, left = CVPSRAM_SIZE - g.room;
    if (far_ > left) stop("THE GAME IS TOO BIG", "WITH ITS OWN RAM");
    // (a mono game's cartridge says so: bit 0 of its color byte is 0)
    const bool color = !g.mono || rom[g.room - 9] & 1;
    if (!ws_open(rom, g.room, far_ ? rom + g.room : near_ram, far_ ? far_ : sizeof near_ram, (uint16_t *)near_ram, color))
        stop("NO GAME IN THIS FILE", "IT WANTS A .WS OR .WSC");
    has_save = ram || eep;
    // a copy of the RAM while it's written to the card, when there's room for one
    uint8_t *const spare = !far_ && left >= sizeof near_ram ? rom + g.room : NULL;
    if (!card_save_open(g.crc, spare, reading, &save_why)) has_save = true;
    ws_reset();
    card_unit_open(reading);
    options_now();
    if (!(opts & OPT_SET)) opts = first_options();
    cvf_on_exit(card_flush);
}

int main(void) {
    static const cvf_config_t cfg = {gbkernel_bin, GBKERNEL_BIN_LEN, handoff_bin, HANDOFF_BIN_LEN};
    cvf_start(&cfg);
    cvd_start();
    cvin_init(&in);
    cvf_note(NAME);
    game_first();
    ws_color_start();
    ws_vid_init();
    cvusb_start();
    start();
    while (!page_shown()) page_turn();
    page_clear();
    game_start(opt_view(), !(opts & OPT_TONES));

    uint32_t deadline = time_us_32() + 2 * GAME_LIST_US, second = time_us_32(), refused = 0, drew = 0, pps = 0;
    bool blocked = false, was_page = true;
    int top = 16;
    arc_late_start(&late, cvf_frames(), cvf_waiting());
    for (;;) {
        cvf_task(time_us_32());
        cvusb_task();
        if (pending) {
            if (!cvf_publish(list, len)) {
                // the console has a list running and one waiting: time for the card
                refused = time_us_32();
                if (!blocked) {
                    blocked = true;
                    card_step((uint32_t)GAME_LIST_US - 4000);
                }
                continue;
            }
            // A list that had to wait went in as one started (since the last
            // time it was refused: the card may have had the time between), so
            // the next is due when the two before it have run. One that
            // didn't: a list after the last.
            const uint32_t now = time_us_32();
            pending = false;
            arc_late_published(&late);
            deadline = blocked ? refused + 2 * GAME_LIST_US : deadline + GAME_LIST_US;
            if ((int32_t)(deadline - now) > (int32_t)(2 * GAME_LIST_US)) deadline = now + 2 * GAME_LIST_US;
            if ((int32_t)(deadline - now) < (int32_t)GAME_LIST_US) deadline = now + GAME_LIST_US;
            blocked = false;
        }
        const ctl_t c = controls();
        if (c.page && !was_page) {
            options_page();
            deadline = time_us_32() + 2 * GAME_LIST_US;
            was_page = true;
            arc_late_start(&late, cvf_frames(), cvf_waiting());
            continue;
        }
        was_page = c.page;
        ws_keys(c.keys);
        if (c.move && view_mode() == VIEW_MOVE) {
            top += 2 * c.move;
            top = top < 0 ? 0 : top > 32 ? 32 : top;
            view_top(top);
        }
        len = game_list(list, deadline);
        pending = true;
        if (time_us_32() - second >= 4000000) {         // for the menu's bottom line: how it went
            second = time_us_32();
            pps = (game_stats.drawn - drew + 2) / 4;
            drew = game_stats.drawn;
            static char note[48];
            snprintf(note, sizeof note, "WonderSwan %lu/s, %lu late", (unsigned long)pps, (unsigned long)arc_late(&late, cvf_frames(), cvf_waiting()));
            note[32] = 0;
            cvf_note(note);
        }
    }
}

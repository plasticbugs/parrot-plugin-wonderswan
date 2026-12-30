// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
#include "card.h"

#include <stdio.h>
#include <string.h>

#include "cvsd.h"
#include "hardware/watchdog.h"
#include "load.h"
#include "ws.h"

#define HOME      "/WonderSwan"
#define QUIET     90                // lists without a change before a save is written (1.5 s)
#define OVERDUE   1800              // a game that never stops changing it: every 30 s
#define WRITE_US  6000              // a sector's write fits in this, nearly always

static fs_t fs;                     // (big: one, for whichever file is open)
static const void *opened;          // which that is
static uint8_t sector[512] __attribute__((aligned(4)));
static const cvl_t *launch;

// ---- names ----------------------------------------------------------------------------------
static char folder[sizeof ((cvl_t *)0)->path];
static uint16_t stem[FS_LNAME];
static int stem_n;

static int name_with(const char *ext, uint16_t *out) {
    const int e = (int)strlen(ext);
    if (!stem_n || stem_n + e > FS_LNAME - 1) return 0;
    memcpy(out, stem, (size_t)stem_n * 2);
    for (int i = 0; i < e; i++) out[stem_n + i] = (uint8_t)ext[i];
    return stem_n + e;
}

int card_open_game(const cvl_t *b, uint32_t *size) {
    fs_file_t f;
    launch = b;
    const int r = cvsd_open_launched(&fs, b, true, &f);
    if (r != FS_OK) return r;
    *size = f.size > 0xFFFFFFFFu ? 0xFFFFFFFFu : (uint32_t)f.size;
    return FS_OK;
}
bool card_read_game(uint32_t k, uint8_t *buf) {
    const uint32_t lba = fs_lba(&fs, k);
    return lba && cvsd_read(lba, buf);
}
// the game's folder, and its name without the extension (the full name, from
// the card: the launch block's has ? for a letter outside ASCII)
static void names(void) {
    const char *slash = strrchr(launch->path, '/'), *last = slash ? slash + 1 : launch->path;
    snprintf(folder, sizeof folder, "%.*s", slash ? (int)(slash - launch->path) : 0, launch->path);
    if (!folder[0]) strcpy(folder, "/");
    int n = fs_name16(&fs, folder, launch->file_clus, stem, FS_LNAME - 1);
    if (n <= 0) for (n = 0; last[n] && n < FS_LNAME - 1; n++) stem[n] = (uint8_t)last[n];
    stem_n = n;
    for (int i = n - 1; i > 0; i--)
        if (stem[i] == '.') {
            stem_n = i;
            break;
        }
}

// ---- a file of two copies ---------------------------------------------------------------------
typedef struct {
    char magic[8];
    uint32_t count, size, crc;      // copies made so far; the data's bytes, and their CRC-32
    uint32_t extra;
    uint32_t head;                  // the header's own CRC-32, of what's before it
} head_t;
typedef struct {
    const char *magic;
    fs_file_t f;
    uint8_t *data;
    uint32_t size, secs;            // its bytes, and sectors
    uint32_t count, crc, extra;     // the newest copy's
    uint8_t at;                     // which copy that is, 0 or 1
    bool ok, need;                  // the file will do; there's something to write
    // a copy being written
    bool writing;
    const uint8_t *from;
    uint32_t next, sum;
    uint16_t quiet, since;
} twin_t;
static twin_t game = {.magic = "WSWANSV1"}, unit = {.magic = "WSWANUN1"};
static uint8_t *spare;

static bool twin_map(twin_t *t) {
    if (opened == t) return true;
    opened = NULL;
    if (fs_open(&fs, &t->f) != FS_OK) return false;
    opened = t;
    return true;
}
static bool head_read(twin_t *t, int k, head_t *h) {
    const uint32_t lba = fs_lba(&fs, (uint32_t)k * (t->secs + 1));
    if (!lba || !cvsd_read(lba, sector)) return false;
    memcpy(h, sector, sizeof *h);
    return !memcmp(h->magic, t->magic, 8) && h->size == t->size && h->head == load_crc(0, (const uint8_t *)h, offsetof(head_t, head));
}
// true: there was a good copy, and it's in t->data
static bool twin_open(twin_t *t, const char *dir, const uint16_t *name, int n, card_tick_fn tick) {
    bool made = false, good = false;
    t->secs = (t->size + 511) / 512;
    const uint32_t bytes = 2 * (t->secs + 1) * 512;
    t->ok = false;
    opened = NULL;
    if (!n || fs_create(&fs, dir, name, n, bytes, &t->f, &made) != FS_OK || t->f.size != bytes || !twin_map(t)) return false;
    t->ok = true;
    t->at = 1;                                          // (the first copy goes in 0)
    if (made) {                                         // (its sectors hold whatever was on the card)
        memset(sector, 0, sizeof sector);
        t->ok = fs_write_sec(&fs, 0, sector) == FS_OK && fs_write_sec(&fs, t->secs + 1, sector) == FS_OK;
        return false;
    }
    head_t h[2];
    const bool have[2] = {head_read(t, 0, &h[0]), head_read(t, 1, &h[1])};
    int k = have[1] && (!have[0] || (int32_t)(h[1].count - h[0].count) > 0);
    for (int tries = 0; tries < 2 && !good; tries++, k ^= 1) {
        if (!have[k]) continue;
        uint32_t c = 0;
        bool read = true;
        for (uint32_t i = 0; i < t->secs && read; i++) {
            const uint32_t left = t->size - i * 512, m = left < 512 ? left : 512;
            read = cvsd_read(fs_lba(&fs, (uint32_t)k * (t->secs + 1) + 1 + i), sector);
            memcpy(t->data + i * 512, sector, m);
            c = load_crc(c, sector, m);
            tick(i * 1000 / t->secs);
        }
        if (!read || c != h[k].crc) continue;
        good = true;
        t->at = (uint8_t)k;
        t->count = h[k].count;
        t->crc = c;
        t->extra = h[k].extra;
    }
    return good;
}
static void twin_begin(twin_t *t) {
    t->need = false;
    t->since = 0;
    if (!t->ok) return;
    t->from = t->data;
    if (t == &game && spare) {                          // a copy, so the game can go on writing
        memcpy(spare, t->data, t->size);
        t->from = spare;
    }
    t->writing = true;
    t->next = 0;
    t->sum = 0;
}
// one sector of it; the header last
static void twin_step(twin_t *t) {
    if (!twin_map(t)) {
        t->writing = t->ok = false;
        return;
    }
    const uint32_t to = (t->at ^ 1u) * (t->secs + 1);
    memset(sector, 0, sizeof sector);
    if (t->next < t->secs) {
        const uint32_t left = t->size - t->next * 512, m = left < 512 ? left : 512;
        memcpy(sector, t->from + t->next * 512, m);
        t->sum = load_crc(t->sum, sector, m);
        if (fs_write_sec(&fs, to + 1 + t->next, sector) != FS_OK) t->writing = false, t->need = true;
        else t->next++;
        return;
    }
    t->writing = false;
    head_t h = {.count = t->count + 1, .size = t->size, .crc = t->sum, .extra = t == &game ? ws.rtc_secs : 0};
    memcpy(h.magic, t->magic, 8);
    h.head = load_crc(0, (const uint8_t *)&h, offsetof(head_t, head));
    memcpy(sector, &h, sizeof h);
    if (fs_write_sec(&fs, to, sector) != FS_OK) {
        t->need = true;
        return;
    }
    t->count++;
    t->at ^= 1;
    t->crc = t->sum;
    t->extra = h.extra;
}

// ---- the game's save, and the unit's --------------------------------------------------------------
#define KEPT 200
static struct {
    uint16_t ieep[1024];
    struct { uint32_t crc; } who[KEPT];
    uint8_t opt[KEPT];              // OPT_*, the newest game first
} home;
static uint32_t game_crc;

bool card_save_open(uint32_t crc, uint8_t *room, card_tick_fn tick, const char **why) {
    game_crc = crc;
    names();
    game.data = ws.sram ? ws.sram : (uint8_t *)ws.ceep;
    game.size = ws.sram ? ws.sram_mask + 1 : ws.ceep ? ws.ceep_words * 2 : 0;
    if (!game.data || !game.size) {                     // (nothing to keep but the clock, and it has no file)
        game.size = 0;
        return true;
    }
    spare = ws.sram ? room : NULL;
    uint16_t name[FS_LNAME];
    const uint32_t blank = ws.sram ? 0 : 0xFF;
    memset(game.data, (int)blank, game.size);
    if (twin_open(&game, folder, name, name_with(".sav", name), tick)) ws.rtc_secs = game.extra;
    else memset(game.data, (int)blank, game.size);
    if (!game.ok) *why = "THE SAVE FILE WON'T OPEN";
    return game.ok;
}

bool card_unit_open(card_tick_fn tick) {
    static const char DIR[] = "WonderSwan", FILE[] = "WSWAN.SYS";
    uint16_t name[16];
    fs_file_t f;
    bool made;
    for (uint32_t i = 0; i < sizeof DIR - 1; i++) name[i] = (uint8_t)DIR[i];
    opened = NULL;
    unit.data = (uint8_t *)&home;
    unit.size = sizeof home;
    bool good = false;
    if (fs_mkdir(&fs, "/", name, sizeof DIR - 1, &f, &made) == FS_OK) {
        for (uint32_t i = 0; i < sizeof FILE - 1; i++) name[i] = (uint8_t)FILE[i];
        good = twin_open(&unit, HOME, name, sizeof FILE - 1, tick);
    }
    if (good) {
        memcpy(ws.ieep, home.ieep, sizeof ws.ieep);
    } else {
        memset(&home, 0, sizeof home);
        ws_unit_defaults();
        memcpy(home.ieep, ws.ieep, sizeof ws.ieep);
    }
    ws.ieep_dirty = 0;
    return unit.ok;
}

static int kept(void) {
    for (int i = 0; i < KEPT; i++)
        if (home.opt[i] & OPT_SET && home.who[i].crc == game_crc) return i;
    return -1;
}
uint8_t card_options(void) {
    const int i = kept();
    return i < 0 ? 0 : home.opt[i];
}
void card_set_options(uint8_t v) {
    int i = kept();
    if (i >= 0 && home.opt[i] == (v | OPT_SET)) return;
    if (i < 0) i = KEPT - 1;                            // (the one longest unused goes)
    memmove(&home.who[1], &home.who[0], (size_t)i * sizeof home.who[0]);
    memmove(&home.opt[1], &home.opt[0], (size_t)i);
    home.who[0].crc = game_crc;
    home.opt[0] = v | OPT_SET;
    unit.need = true;
    unit.quiet = 0;
}

static void look(void) {                                // what the game has changed
    if (ws.sram_dirty || ws.ceep_dirty) {
        ws.sram_dirty = ws.ceep_dirty = 0;
        if (!game.need) game.need = true;
        game.quiet = 0;
        if (game.writing && !spare) game.writing = false;   // (it changed under the copy)
    } else if (game.quiet < 0xFFFF) {
        game.quiet++;
    }
    if (ws.ieep_dirty) {
        ws.ieep_dirty = 0;
        memcpy(home.ieep, ws.ieep, sizeof ws.ieep);
        unit.need = true;
        unit.quiet = 0;
        unit.writing = false;
    } else if (unit.quiet < 0xFFFF) {
        unit.quiet++;
    }
}

void card_step(uint32_t us) {
    look();
    if (game.since < 0xFFFF) game.since++;
    if (us < WRITE_US) return;
    if (game.writing) {
        twin_step(&game);
    } else if (unit.writing) {
        twin_step(&unit);
    } else if (game.size && game.need && game.ok && (game.quiet >= QUIET || (spare && game.since >= OVERDUE))) {
        // (a game that only looks at its RAM and puts it back has nothing new)
        if (game.size <= 0x8000 && load_crc(0, game.data, game.size) == game.crc && game.count) game.need = false, game.since = 0;
        else twin_begin(&game);
    } else if (unit.need && unit.ok && unit.quiet >= QUIET) {
        twin_begin(&unit);
    }
}

void card_flush(void) {
    look();
    twin_t *const T[2] = {&game, &unit};
    for (int i = 0; i < 2; i++) {
        twin_t *const t = T[i];
        if (!t->ok || !t->size) continue;
        if (t == &game && ws.rtc_on && ws.rtc_secs != t->extra) t->need = true;     // (its clock)
        for (int tries = 0; tries < 2 && (t->need || t->writing); tries++) {
            if (t->need) twin_begin(t);
            while (t->writing) {
                twin_step(t);
                if (!(t->next & 15)) watchdog_update();     // (it's getting somewhere: features.md)
            }
        }
    }
}

// ---- saved states ------------------------------------------------------------------------------
typedef struct {
    char magic[8];
    uint32_t game, bytes, crc, sound, part1, part2, ram, eep;
    uint32_t head;
} state_t;
static fs_file_t state_f;

typedef struct { uint8_t *p; uint32_t n; } part_t;
static uint32_t parts(part_t *q, state_t *h) {
    uint32_t snd;
    q[0].p = ws_snd_state(&snd);
    q[0].n = snd;
    q[1] = (part_t){(uint8_t *)&ws, WS_STATE_1};
    q[2] = (part_t){(uint8_t *)&ws + WS_STATE_2, WS_STATE_N2};
    q[3] = (part_t){ws.sram, ws.sram ? ws.sram_mask + 1 : 0};
    q[4] = (part_t){(uint8_t *)ws.ceep, ws.ceep ? ws.ceep_words * 2 : 0};
    *h = (state_t){.game = game_crc, .sound = snd, .part1 = q[1].n, .part2 = q[2].n, .ram = q[3].n, .eep = q[4].n};
    memcpy(h->magic, "WSWANST1", 8);
    for (int i = 0; i < 5; i++) h->bytes += q[i].n;
    return h->bytes;
}
static const char *state_open(uint32_t bytes) {         // bytes 0: only if it's there
    uint16_t name[FS_LNAME];
    const int n = name_with(".state", name);
    bool made;
    opened = NULL;
    const uint32_t size = bytes ? 512 + (bytes + 511) / 512 * 512 : 0;
    const int r = n ? fs_create(&fs, folder, name, n, size, &state_f, &made) : FS_ENAME;
    if (r == FS_ENOFILE) return "NO SAVED STATE YET";
    if (r != FS_OK) return r == FS_EFULL ? "THE CARD IS FULL" : "THE CARD DIDN'T TAKE IT";
    if (bytes && state_f.size != size) return "THE STATE FILE ISN'T OURS";
    if (fs_open(&fs, &state_f) != FS_OK) return "THE STATE WON'T OPEN";
    return NULL;
}

const char *card_state_save(card_tick_fn tick) {
    part_t q[5];
    state_t h;
    const uint32_t bytes = parts(q, &h), secs = (bytes + 511) / 512;
    const char *const bad = state_open(bytes);
    if (bad) return bad;
    memset(sector, 0, sizeof sector);                   // (no good state until its header is back)
    bool ok = fs_write_sec(&fs, 0, sector) == FS_OK;
    int k = 0;
    uint32_t at = 0;
    for (uint32_t s = 0; s < secs && ok; s++) {
        memset(sector, 0, sizeof sector);
        uint32_t n = 0;
        while (n < 512 && k < 5) {
            const uint32_t left = q[k].n - at, m = left < 512 - n ? left : 512 - n;
            memcpy(sector + n, q[k].p + at, m);
            n += m;
            at += m;
            if (at == q[k].n) k++, at = 0;
        }
        h.crc = load_crc(h.crc, sector, n);
        ok = fs_write_sec(&fs, 1 + s, sector) == FS_OK;
        tick(s * 1000 / secs);
    }
    memset(sector, 0, sizeof sector);
    h.head = load_crc(0, (const uint8_t *)&h, offsetof(state_t, head));
    memcpy(sector, &h, sizeof h);
    if (ok) ok = fs_write_sec(&fs, 0, sector) == FS_OK;
    return ok ? NULL : "THE CARD DIDN'T TAKE IT";
}

const char *card_state_load(card_tick_fn tick) {
    part_t q[5];
    state_t want, h;
    const uint32_t bytes = parts(q, &want), secs = (bytes + 511) / 512;
    const char *const bad = state_open(0);
    if (bad) return bad;
    if (state_f.size != 512 + secs * 512 || !cvsd_read(fs_lba(&fs, 0), sector)) return "NOT THIS GAME'S STATE";
    memcpy(&h, sector, sizeof h);
    if (h.head != load_crc(0, (const uint8_t *)&h, offsetof(state_t, head)) || memcmp(h.magic, want.magic, 8)) return "THE STATE ISN'T WHOLE";
    if (h.game != want.game || h.bytes != bytes || h.sound != want.sound || h.part1 != want.part1 || h.part2 != want.part2 || h.ram != want.ram)
        return "NOT THIS GAME'S STATE";
    // all of it read once and found good, before any of it goes in
    uint32_t c = 0;
    for (uint32_t s = 0; s < secs; s++) {
        if (!cvsd_read(fs_lba(&fs, 1 + s), sector)) return "THE CARD DIDN'T READ";
        c = load_crc(c, sector, bytes - s * 512 < 512 ? bytes - s * 512 : 512);
        tick(s * 500 / secs);
    }
    if (c != h.crc) return "THE STATE ISN'T WHOLE";
    int k = 0;
    uint32_t at = 0;
    for (uint32_t s = 0; s < secs; s++) {
        if (!cvsd_read(fs_lba(&fs, 1 + s), sector)) {   // (it read a moment ago)
            ws_reset();
            return "THE CARD DIDN'T READ";
        }
        for (uint32_t n = 0; n < 512 && k < 5;) {
            const uint32_t left = q[k].n - at, m = left < 512 - n ? left : 512 - n;
            memcpy(q[k].p + at, sector + n, m);
            n += m;
            at += m;
            if (at == q[k].n) k++, at = 0;
        }
        tick(500 + s * 500 / secs);
    }
    ws_sram_set();
    ws_remap();
    ws.sram_dirty = 1;
    return NULL;
}

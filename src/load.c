// SPDX-License-Identifier: MIT
// Copyright (c) 2026 the Parrot Cart contributors
//
// load.c: load.h, with an inflate (RFC 1951) of its own, whose window is
// the game where it's going.
#include "load.h"

#include <string.h>

// ---- CRC-32 -------------------------------------------------------------------------------
static uint32_t crc_tab[256];
uint32_t load_crc(uint32_t crc, const uint8_t *p, uint32_t n) {
    if (!crc_tab[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
            crc_tab[i] = v;
        }
    crc = ~crc;
    while (n--) crc = crc >> 8 ^ crc_tab[(crc ^ *p++) & 255];
    return ~crc;
}

// ---- the file, byte by byte -----------------------------------------------------------------
typedef struct {
    load_read_fn read;
    load_tick_fn tick;
    uint32_t size, at, have;        // the file's bytes; the next one; the sector in buf + 1
    uint32_t from, span;            // what the progress is of
    bool bad;                       // a read failed, or it went past the end
    uint8_t buf[512];
} file_t;
#define FAST 9
typedef struct {
    uint16_t count[16], sym[288];
    uint16_t fast[1 << FAST];       // symbol << 4 | length, for the codes up to FAST bits
} huff_t;
typedef struct {
    file_t file;
    huff_t lit, dist;
} work_t;
_Static_assert(sizeof(work_t) <= LOAD_WORK, "load.h's LOAD_WORK");
static work_t *W;
#define F W->file
#define LIT (&W->lit)
#define DIST (&W->dist)

static bool sector_of(uint32_t at) {
    const uint32_t k = at >> 9;
    if (F.have == k + 1) return true;
    F.have = 0;
    if (at >= F.size || !F.read(k, F.buf)) {
        F.bad = true;
        return false;
    }
    F.have = k + 1;
    if (F.tick && F.span) {
        const uint32_t d = at - F.from;
        F.tick(d >= F.span ? 1000 : (uint32_t)((uint64_t)d * 1000 / F.span));
    }
    return true;
}
static uint32_t byte(void) {
    if (F.bad || !sector_of(F.at)) return 0;
    return F.buf[F.at++ & 511];
}
static uint32_t le(int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v |= byte() << (8 * i);
    return v;
}

// ---- inflate ------------------------------------------------------------------------------
static uint32_t bitbuf, bits;

static inline void need(uint32_t n) {
    while (bits < n) bitbuf |= byte() << bits, bits += 8;
}
static uint32_t take(uint32_t n) {
    if (!n) return 0;
    need(n);
    const uint32_t v = bitbuf & ((1u << n) - 1);
    bitbuf >>= n;
    bits -= n;
    return v;
}
static bool huff_make(huff_t *h, const uint8_t *len, uint32_t n) {
    uint16_t at[16], code = 0, next[16];
    memset(h->count, 0, sizeof h->count);
    memset(h->fast, 0, sizeof h->fast);
    for (uint32_t i = 0; i < n; i++) h->count[len[i]]++;
    h->count[0] = 0;
    int32_t left = 1;
    at[1] = 0;
    for (uint32_t l = 1; l < 16; l++) {
        left = left * 2 - h->count[l];
        if (left < 0) return false;                     // more codes than there are
        if (l < 15) at[l + 1] = (uint16_t)(at[l] + h->count[l]);
        code = (uint16_t)((code + (l > 1 ? h->count[l - 1] : 0)) << 1);
        next[l] = code;
    }
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t l = len[i];
        if (!l) continue;
        h->sym[at[l]++] = (uint16_t)i;
        uint32_t c = next[l]++, r = 0;
        if (l > FAST) continue;
        for (uint32_t k = 0; k < l; k++) r |= (c >> k & 1) << (l - 1 - k);
        for (; r < 1u << FAST; r += 1u << l) h->fast[r] = (uint16_t)(i << 4 | l);
    }
    return true;
}
static int32_t huff_get(const huff_t *h) {
    // (a byte past the last code may not be there: only what's needed is asked for)
    while (bits < FAST && F.at < F.size && !F.bad) bitbuf |= byte() << bits, bits += 8;
    const uint32_t e = h->fast[bitbuf & ((1u << FAST) - 1)];
    if (e && (e & 15) <= bits) {
        bitbuf >>= e & 15;
        bits -= e & 15;
        return (int32_t)(e >> 4);
    }
    int32_t code = 0, first = 0, index = 0;
    for (uint32_t l = 1; l < 16; l++) {
        code |= (int32_t)take(1);
        const int32_t n = h->count[l];
        if (code - n < first) return h->sym[index + (code - first)];
        index += n;
        first = (first + n) << 1;
        code <<= 1;
        if (F.bad) return -1;
    }
    return -1;
}

static bool inflate(uint8_t *out, uint32_t n) {
    static const uint16_t LBASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t LMORE[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t DBASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t DMORE[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    uint32_t at = 0, last;
    bitbuf = bits = 0;
    do {
        last = take(1);
        const uint32_t kind = take(2);
        if (kind == 0) {                                // stored
            bitbuf >>= bits & 7;
            bits &= ~7u;
            const uint32_t len = take(16), not = take(16);
            if (F.bad || len != (~not & 0xFFFF) || len > n - at) return false;
            for (uint32_t i = 0; i < len; i++) out[at++] = (uint8_t)take(8);
            if (F.bad) return false;
            continue;
        }
        if (kind == 3) return false;
        static uint8_t len[320];
        if (kind == 1) {
            memset(len, 8, 144);
            memset(len + 144, 9, 112);
            memset(len + 256, 7, 24);
            memset(len + 280, 8, 8);
            huff_make(LIT, len, 288);
            memset(len, 5, 30);
            huff_make(DIST, len, 30);
        } else {
            static const uint8_t ORDER[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            const uint32_t nl = take(5) + 257, nd = take(5) + 1, nc = take(4) + 4;
            if (nl > 286 || nd > 30) return false;
            memset(len, 0, 19);
            for (uint32_t i = 0; i < nc; i++) len[ORDER[i]] = (uint8_t)take(3);
            if (!huff_make(LIT, len, 19)) return false;
            for (uint32_t i = 0; i < nl + nd;) {
                const int32_t s = huff_get(LIT);
                if (s < 0) return false;
                if (s < 16) {
                    len[i++] = (uint8_t)s;
                    continue;
                }
                if (s == 16 && !i) return false;
                const uint8_t v = s == 16 ? len[i - 1] : 0;
                uint32_t k = s == 16 ? 3 + take(2) : s == 17 ? 3 + take(3) : 11 + take(7);
                if (i + k > nl + nd) return false;
                while (k--) len[i++] = v;
            }
            uint8_t d[32];
            memcpy(d, len + nl, nd);
            if (!len[256] || !huff_make(LIT, len, nl) || !huff_make(DIST, d, nd)) return false;
        }
        for (;;) {
            const int32_t s = huff_get(LIT);
            if (s < 0 || F.bad) return false;
            if (s < 256) {
                if (at >= n) return false;
                out[at++] = (uint8_t)s;
                continue;
            }
            if (s == 256) break;
            if (s > 285) return false;
            uint32_t k = LBASE[s - 257] + take(LMORE[s - 257]);
            const int32_t ds = huff_get(DIST);
            if (ds < 0 || ds > 29) return false;
            const uint32_t back = DBASE[ds] + take(DMORE[ds]);
            if (back > at || k > n - at) return false;
            for (; k; k--, at++) out[at] = out[at - back];
        }
    } while (!last);
    return at == n && !F.bad;
}

// ---- the game -------------------------------------------------------------------------------
// 1 a .wsc name, 2 a .ws one, 0 neither. (Lua and other notes in a zip are passed by.)
static int kind_of(const char *name, uint32_t n) {
    char e[4] = {0};
    uint32_t k = n;
    while (k > 0 && n - k < 4 && name[k - 1] != '.') k--;
    if (!k || name[k - 1] != '.' || n - k > 3) return 0;
    for (uint32_t i = 0; i < n - k; i++) e[i] = (char)(name[k + i] | 0x20);
    return !strcmp(e, "wsc") ? 1 : !strcmp(e, "ws") ? 2 : 0;
}

static uint32_t room_for(uint32_t size, uint32_t max) {
    uint32_t r = 0x10000;
    while (r < size && r < max) r <<= 1;
    return r;
}

load_result_t load_game(const char *name, uint32_t file_size, uint8_t *to, uint32_t max, load_read_fn read, load_tick_fn tick, void *work, load_game_t *g) {
    W = work;
    memset(&F, 0, sizeof F);
    memset(g, 0, sizeof *g);
    F.read = read;
    F.tick = tick;
    F.size = file_size;
    const uint32_t sig = file_size >= 512 ? le(4) : 0;
    if (F.bad) return LOAD_READ;
    if (sig != 0x04034B50) {                            // as it is
        if (file_size < 16384) return LOAD_NO_GAME;
        if (file_size > max) return LOAD_BIG;
        g->size = file_size;
        g->room = room_for(file_size, max);
        g->mono = kind_of(name, (uint32_t)strlen(name)) == 2;
        uint8_t *const p = to + (g->room - g->size);
        memset(to, 0xFF, g->room - g->size);
        F.span = file_size;
        for (uint32_t at = 0; at < file_size; at += 512) {
            if (!sector_of(at)) return LOAD_READ;
            const uint32_t n = file_size - at < 512 ? file_size - at : 512;
            memcpy(p + at, F.buf, n);
            g->crc = load_crc(g->crc, F.buf, n);
        }
        return LOAD_OK;
    }
    // the zip's end, and its folder from there
    uint32_t end = 0;
    for (uint32_t back = 22; back <= file_size && back <= 22 + 0xFFFF && !end; back++) {
        F.at = file_size - back;
        if (byte() == 'P' && le(3) == 0x06054B) end = file_size - back;
        if (F.bad) return LOAD_READ;
    }
    if (!end) return LOAD_BAD_ZIP;
    F.at = end + 10;
    const uint32_t files = le(2);
    (void)le(4);
    uint32_t dir = le(4);
    for (uint32_t i = 0; i < files && !F.bad; i++) {
        F.at = dir;
        if (le(4) != 0x02014B50) return F.bad ? LOAD_READ : LOAD_BAD_ZIP;
        F.at = dir + 8;
        const uint32_t flags = le(2), method = le(2);
        (void)le(4);
        const uint32_t crc = le(4), packed = le(4), size = le(4), nn = le(2), more = le(2), note = le(2);
        F.at = dir + 42;
        const uint32_t local = le(4);
        char tail[8];                                   // the name's end is all that's looked at
        const uint32_t nt = nn < sizeof tail ? nn : (uint32_t)sizeof tail;
        F.at = dir + 46 + nn - nt;
        for (uint32_t k = 0; k < nt; k++) tail[k] = (char)byte();
        dir += 46 + nn + more + note;
        const int kind = kind_of(tail, nt);
        if (!kind || size < 16384) continue;
        if (flags & 1 || (method != 0 && method != 8)) return LOAD_BAD_ZIP;
        if (size > max) return LOAD_BIG;
        F.at = local;
        if (le(4) != 0x04034B50) return F.bad ? LOAD_READ : LOAD_BAD_ZIP;
        F.at = local + 26;
        const uint32_t ln = le(2), lm = le(2);
        F.at = local + 30 + ln + lm;
        g->size = size;
        g->room = room_for(size, max);
        g->mono = kind == 2;
        g->crc = crc;
        uint8_t *const p = to + (g->room - size);
        memset(to, 0xFF, g->room - size);
        F.from = F.at;
        F.span = packed;
        if (method == 0) for (uint32_t k = 0; k < size && !F.bad; k++) p[k] = (uint8_t)byte();
        else if (!inflate(p, size)) return F.bad && F.at < F.size ? LOAD_READ : LOAD_DAMAGED;
        if (F.bad) return LOAD_READ;
        uint32_t c = 0;                                 // (in parts, so the lists keep going)
        for (uint32_t k = 0; k < size; k += 4096) {
            c = load_crc(c, p + k, size - k < 4096 ? size - k : 4096);
            if (tick) tick(1000);
        }
        return c == crc ? LOAD_OK : LOAD_DAMAGED;
    }
    return F.bad ? LOAD_READ : LOAD_NO_GAME;
}

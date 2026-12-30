#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 the Parrot Cart contributors
"""mkrom.py: writes the tests' two games, with nothing but Python.

    python3 test/ws/mkrom.py            testrom.ws and testrom.wsc, beside this file
    python3 test/ws/mkrom.py --check    are those what this makes?

They are built copies kept in the repository, so a test needs neither this
nor an assembler. testrom.ws is a WonderSwan game held upright, testrom.wsc
a WonderSwan Color one held on its side. Each shows both screens, one of
them scrolled again half way down the frame, a sprite that the X pad (on its
side, the Y pad) moves and A changes, plays a scale on a wave and a tick of noise, and counts its
starts and its frames in the cartridge's RAM.
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


class Asm:
    def __init__(self):
        self.b, self.at, self.fix = bytearray(), {}, []

    def __call__(self, *v):
        self.b += bytes(v)

    def label(self, n):
        self.at[n] = len(self.b)

    def jump(self, op, n):              # a short one
        self.b += bytes((op, 0))
        self.fix.append((len(self.b) - 1, n))

    def out(self, port, v):             # mov al, v / out port, al
        self(0xB0, v, 0xE6, port)

    def w(self, op, v):                 # an opcode and a word
        self(op, v & 255, v >> 8)

    def done(self):
        for p, n in self.fix:
            d = self.at[n] - p - 1
            assert -128 <= d < 128, n
            self.b[p] = d & 255
        return self.b


JE, JNE, JMP = 0x74, 0x75, 0xEB
COUNT, PADX, SPRX, SPRY, NOTE, BEAT = 0x40, 0x42, 0x44, 0x46, 0x48, 0x4A
FONT, WAVE, SCALE, TEXT = 0x4000, 0x4800, 0x4840, 0x4900    # in the ROM's top 64K


def program(color):
    a = Asm()
    a(0xFA, 0xFC)                                           # di; cld
    a.w(0xB8, 0); a(0x8E, 0xD0); a.w(0xBC, 0x1000)          # the stack
    a(0x8E, 0xC0)                                           # es: the RAM
    a.w(0xBF, 0x0000); a.w(0xB9, 0x0700); a(0x33, 0xC0, 0xF3, 0xAB)     # RAM to E00 cleared
    if color:
        a.out(0x60, 0x8A)                                   # Color, 4 colors a tile
    a.w(0xB8, 0xF000); a(0x8E, 0xD8)                        # ds: the ROM
    a.w(0xBE, FONT); a.w(0xBF, 0x2000); a.w(0xB9, 0x400); a(0xF3, 0xA5)     # 128 tiles
    a.w(0xBE, WAVE); a.w(0xBF, 0x0F00); a.w(0xB9, 0x20); a(0xF3, 0xA5)
    a.w(0xBE, TEXT); a.w(0xBF, 0x1000); a.w(0xB9, 0x400); a(0xF3, 0xA5)     # screen 1's map
    a.w(0xBF, 0x1800); a.w(0xB9, 0x400); a.w(0xB8, 0x0801); a(0xF3, 0xAB)   # screen 2: a tile, palette 4
    if color:
        a.w(0xBE, TEXT + 0x800); a.w(0xBF, 0xFE00); a.w(0xB9, 0x100); a(0xF3, 0xA5)
    else:
        for p, v in ((0x1C, 0x20), (0x1D, 0x64), (0x1E, 0xA8), (0x1F, 0xFC), (0x20, 0x70), (0x21, 0x75), (0x28, 0x30), (0x29, 0x54),
                     (0x30, 0x70), (0x31, 0x53)):
            a.out(p, v)
    a.out(0x07, 0x32)                                       # the maps at 1000 and 1800
    a.out(0x04, 0x07); a.out(0x05, 0); a.out(0x06, 1)       # the sprites at E00, one
    a.out(0x01, 0)
    for p in (0x10, 0x11, 0x12, 0x13):
        a.out(p, 0)
    a.out(0x8F, 0x3C)                                       # the waves at F00
    a.out(0x91, 0x0F)
    a.out(0x8E, 0x18 | 2)
    a.out(0x90, 0x89)                                       # channels 1 and 4, 4 as noise
    a(0x33, 0xC0, 0x8E, 0xD8)                               # ds: the RAM
    a(0xC6, 0x06, SPRX, 0, 100, 0xC6, 0x06, SPRY, 0, 60)
    a.w(0xB8, 0x1000); a(0x8E, 0xC0)                        # es: the cartridge's RAM
    a(0x26, 0xFF, 0x06, 0x00, 0x90)                         # inc word es:[9000], which is 1000 again
    a.out(0x14, 1)
    a.out(0x00, 0x07)                                       # both screens and the sprites

    a.label('frame')
    a.label('w1'); a(0xE4, 0x02, 0x3C, 72); a.jump(JNE, 'w1')
    a(0xA0, COUNT, 0, 0xE6, 0x12)                           # half way: screen 2 goes sideways
    a.label('w2'); a(0xE4, 0x02, 0x3C, 144); a.jump(JNE, 'w2')
    a.out(0x12, 0)
    a(0xA0, COUNT, 0, 0xE6, 0x13)                           # and down
    a(0xFF, 0x06, COUNT, 0)
    a(0x26, 0xFF, 0x06, 0x02, 0x10)                         # the frames, in the cartridge's RAM
    a.out(0xB5, 0x10 if color else 0x20); a(0x90, 0x90, 0xE4, 0xB5, 0xA2, PADX, 0)
    # up, right, down, left. On its side, that's how the Y pad lies, and the picture is turned with it
    ways = (0x0E, SPRY), (0x06, SPRX), (0x06, SPRY), (0x0E, SPRX)
    for i, (op, m) in enumerate(ways):
        bit = 1 << i
        a(0xF6, 0x06, PADX, 0, bit); a.jump(JE, 'no%d' % bit); a(0xFE, op, m, 0); a.label('no%d' % bit)
    a.out(0xB5, 0x40); a(0x90, 0x90, 0xE4, 0xB5, 0x24, 0x04, 0x04, 0x02)    # A: another tile
    a(0xA2, 0x00, 0x0E)
    a(0xC6, 0x06, 0x01, 0x0E, 0x00)                         # palette 8
    a(0xA0, SPRY, 0, 0xA2, 0x02, 0x0E, 0xA0, SPRX, 0, 0xA2, 0x03, 0x0E)
    a(0xF6, 0x06, COUNT, 0, 15); a.jump(JNE, 'tune')        # a note every 16 frames
    a(0xFE, 0x06, NOTE, 0)
    a(0x8A, 0x1E, NOTE, 0, 0x80, 0xE3, 0x07, 0x32, 0xFF, 0xD1, 0xE3)        # mov bl, [NOTE] / and bl, 7 / xor bh, bh / shl bx, 1
    a(0x2E, 0x8B, 0x87, SCALE & 255, SCALE >> 8)            # mov ax, cs:[bx + SCALE]
    a(0xE7, 0x80)
    a.out(0x88, 0xAA); a.out(0x8B, 0x55)
    a.w(0xB8, 0x7C0); a(0xE7, 0x86)
    a.jump(JMP, 'done')
    a.label('tune')
    a(0xF6, 0x06, COUNT, 0, 3); a.jump(JNE, 'done')
    a.out(0x8B, 0)
    a.label('done')
    a(0xE9)
    d = a.at['frame'] - (len(a.b) + 2)
    a(d & 255, d >> 8 & 255)
    return a.done()


def font(turn):
    """The kit's 8x8 letters (font8.h) as tiles 32 to 95, and three shapes of our own."""
    src = open(os.path.join(HERE, '../../sdk/firmware/revc/midihello/font8.h')).read()
    rows = [[int(x, 16) for x in re.findall(r'0x([0-9A-F]{2})', l)] for l in src.splitlines() if l.startswith('    {0x')]
    t = [[(0, 0)] * 8 for _ in range(128)]
    for i, r in enumerate(rows[:64]):
        if turn:                                            # upright once the picture is turned
            r = [sum((r[7 - x] >> (7 - y) & 1) << (7 - x) for x in range(8)) for y in range(8)]
        t[32 + i] = [(v, 0) for v in r]
    t[1] = [(0x80 >> y, 0x01 << y if y < 4 else 0) for y in range(8)]
    t[2] = [(v, v) for v in (0x18, 0x3C, 0x7E, 0xDB, 0xFF, 0x24, 0x5A, 0xA5)]
    t[6] = [(v, 0x3C) for v in (0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81)]
    return b''.join(bytes(p) for tile in t for p in tile)


def rom(color):
    top = bytearray(b'\xFF' * 0x10000)
    p = program(color)
    assert len(p) < FONT
    top[0:len(p)] = p
    f = font(color)
    top[FONT:FONT + len(f)] = f
    top[WAVE:WAVE + 64] = bytes([0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE, 0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0x01] * 4)
    for i, hz in enumerate((262, 294, 330, 349, 392, 440, 494, 523)):
        v = 2048 - round(3072000 / 32 / hz)
        top[SCALE + 2 * i:SCALE + 2 * i + 2] = v.to_bytes(2, 'little')
    m = [[0] * 32 for _ in range(32)]
    lines = [(2, 'WONDERSWAN'), (4, 'COLOR TEST' if color else 'TEST'), (14, 'PAD: MOVE'), (15, 'A: ANOTHER')]
    for y, s in lines:
        for i, c in enumerate(s):
            if color:
                m[3 + i][27 - y] = ord(c)
            else:
                m[y][3 + i] = ord(c)
    top[TEXT:TEXT + 0x800] = b''.join(v.to_bytes(2, 'little') for r in m for v in r)
    pal = [0] * 256
    pal[0:4] = 0x013, 0xFFF, 0x8F8, 0x44F
    pal[64:68] = 0x000, 0x28C, 0xC40, 0xCC0                 # palette 4: screen 2's
    pal[128:132] = 0x000, 0xF44, 0x4F4, 0xFF4               # palette 8: the sprite's
    top[TEXT + 0x800:TEXT + 0xA00] = b''.join(v.to_bytes(2, 'little') for v in pal)
    top[0xFFF0:0xFFFA] = bytes((0xEA, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x00, 1 if color else 0, 0x99, 0x00))
    top[0xFFFA:0xFFFE] = bytes((0x00, 0x02, 0x05 if color else 0x04, 0x00))    # 128K, 32K of RAM, on its side
    r = bytearray(b'\xFF' * 0x10000) + top
    s = sum(r[:-2]) & 0xFFFF
    r[-2:] = s.to_bytes(2, 'little')
    return bytes(r)


bad = 0
for name, color in (('testrom.ws', False), ('testrom.wsc', True)):
    path, want = os.path.join(HERE, name), rom(color)
    if '--check' in sys.argv:
        if open(path, 'rb').read() != want:
            print(name, 'is not what mkrom.py makes')
            bad = 1
    else:
        open(path, 'wb').write(want)
        print(name, len(want))
sys.exit(bad)

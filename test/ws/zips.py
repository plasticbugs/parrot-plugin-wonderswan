# SPDX-License-Identifier: MIT
# Copyright (c) 2026 the Parrot Cart contributors
"""zips.py GAME OUT_FOLDER: zips and broken files for loadtest.c."""
import os
import sys
import zipfile

game, out = open(sys.argv[1], 'rb').read(), sys.argv[2]


def make(name, how, files):
    p = os.path.join(out, name)
    with zipfile.ZipFile(p, 'w', how) as z:
        for n, d in files:
            z.writestr(n, d)
    return p


make('stored.zip', zipfile.ZIP_STORED, [('read me.txt', b'hello'), ('Game.WSC', game)])
packed = open(make('packed.zip', zipfile.ZIP_DEFLATED, [('a/Game.wsc', game)]), 'rb').read()
make('none.zip', zipfile.ZIP_DEFLATED, [('read me.txt', b'hello')])
open(os.path.join(out, 'cut.zip'), 'wb').write(packed[:len(packed) // 2])
bad = bytearray(packed)
bad[len(bad) // 2] ^= 0x55
open(os.path.join(out, 'bad.zip'), 'wb').write(bad)
open(os.path.join(out, 'small.wsc'), 'wb').write(game[:4096])

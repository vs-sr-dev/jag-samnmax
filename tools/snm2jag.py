#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Sam & Max -> the Jaguar's CD title (tools/game2jag.py's third game).

    python tools/snm2jag.py [GAME_DIR]      default: SNM_DIR (local.ini)

1. tools/snm_cd.py: the data track (build/snm/cd/track3.bin) and its extent table (cdtab.bin).
2. cart/cart.json for tools/memory_map.py: game 'samnmax', 'cd' (the table's path and size):
   a CD title, no cartridge blobs, no banks.  The table goes into the boot image (CDTAB).
3. cart/rooms_max.txt: the room buffer the largest room needs (as v5jag.py: the Blitter's
   pitch for its width, times its height or 200).
The game's bytes: build/ only, never committed (cart/ and build/ are ignored).
"""
import json
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import localcfg  # noqa: E402
import v6jag  # noqa: E402
from memory_map import blit_width  # noqa: E402


def main():
    gdir = sys.argv[1] if len(sys.argv) > 1 else localcfg.get('SNM_DIR')
    cd = os.path.join(ROOT, 'build', 'snm', 'cd')
    r = subprocess.call([sys.executable, os.path.join(HERE, 'snm_cd.py'), gdir, '--out', cd])
    if r:
        sys.exit(r)
    tab = os.path.join(cd, 'cdtab.bin')

    g = v6jag.Game(gdir)
    need, widest = 0, None
    for room, o in g.loff.items():
        size = struct.unpack('>I', g.dat[o + 4:o + 8])[0]
        rmhd = next((p for t, p, n in v6jag.blocks(g.dat, o + 8, o + size) if t == 'RMHD'), None)
        if rmhd is None:
            continue
        w, h = struct.unpack_from('<HH', g.dat, rmhd + 8)
        n = blit_width(w) * max(h, 200)
        if n > need:
            need, widest = n, (room, w, h)

    out = os.path.join(ROOT, 'cart')
    os.makedirs(out, exist_ok=True)
    desc = {'game': 'samnmax', 'fixed_limit': 0, 'blobs': [],
            'cd': {'dir': os.path.relpath(cd, ROOT).replace(os.sep, '/'),
                   'table_size': os.path.getsize(tab),
                   'index_size': len(g.idx), 'loff_size': 8 + struct.unpack('>I', g.dat[12:16])[0]}}
    with open(os.path.join(out, 'cart.json'), 'w') as f:
        json.dump(desc, f, indent=1)
    open(os.path.join(out, 'rooms_max.txt'), 'w').write(f'{need}\n')
    print(f'snm2jag: a CD title; the largest room {widest[0]} ({widest[1]}x{widest[2]}): '
          f'{need:,} bytes of room buffer; cart/cart.json, cart/rooms_max.txt')


if __name__ == '__main__':
    main()

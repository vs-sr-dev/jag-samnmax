#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The objects of a Sam & Max room, to choose clicks: id, box, name, verbs.

    python tools/room_objs.py ROOM [--cam X]

The box is in room pixels (CDHD v6: LE obj_id, x, y, w, h, flags, parent, ...); with --cam
(the camera's x, from scumm_pc --state) it adds the screen centre of each object visible.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from localcfg import get as local  # noqa: E402
from v6jag import Game, blocks  # noqa: E402


def objects(g, room):
    o = g.loff[room]
    d = g.dat
    n = struct.unpack('>I', d[o + 4:o + 8])[0]
    for t, p, m in blocks(d, o + 8, o + n):
        if t != 'OBCD':
            continue
        hd, name, verbs = None, '', []
        for t2, p2, m2 in blocks(d, p + 8, p + m):
            b = d[p2 + 8:p2 + m2]
            if t2 == 'CDHD':
                hd = struct.unpack('<HhhHHBB', b[:12])
            elif t2 == 'OBNA':
                name = b.split(b'\0')[0].decode('latin1')
            elif t2 == 'VERB':
                q = 0
                while q < len(b) and b[q]:
                    verbs.append(b[q])
                    q += 3
        yield hd, name, verbs


def main():
    room = int(sys.argv[1])
    cam = None
    if '--cam' in sys.argv:
        cam = int(sys.argv[sys.argv.index('--cam') + 1])
    g = Game(local('SNM_DIR'))
    for hd, name, verbs in objects(g, room):
        obj, x, y, w, h, flags, parent = hd
        s = ''
        if cam is not None:
            sx = x + w // 2 - (cam - 160)
            if 0 <= sx < 320:
                s = f'  screen ({sx},{y + h // 2})'
        print(f'{obj:5d}  x {x:4d} y {y:3d} w {w:3d} h {h:3d}  fl {flags:02x} par {parent:2d}'
              f'  {name!r:28s} verbs {verbs}{s}')


if __name__ == '__main__':
    main()

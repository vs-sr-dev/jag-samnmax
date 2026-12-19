#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Sam & Max Hit the Road's data (SCUMM v6), read as ScummVM reads it.  Read-only on the game.

    python tools/v6jag.py index [GAME_DIR]            the index: MAXS, AARY, the directories
    python tools/v6jag.py list  [GAME_DIR] > F        every resource: type idx room offset size
    python tools/v6jag.py check [GAME_DIR] ORACLE.out the sizes against an oracle run's "res+"
                                                      lines (tools/oracle_scummvm.ps1 -Heap)

GAME_DIR defaults to SNM_DIR in local.ini.  The files (ScummVM resource.cpp):
  SAMNMAX.000  the index, XOR 0x69: RNAM, MAXS (38 bytes: ScummEngine_v6::readMAXS), DROO,
               DSCR, DSOU, DCOS, DCHR, DOBJ, AARY (readArrayFromIndexFile: the global arrays)
  SAMNMAX.001  the data, XOR 0x69: LECF > LOFF (room -> its ROOM block) and one LFLF per room
A global resource is at LOFF[room] + its directory offset (readResTypeList / getResourceRoomOffset),
where ScummVM finds a block whose BE32 size (header included) is what loadResource allocates.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(__file__))
import localcfg  # noqa: E402

MAXS_NAMES = ['vars', None, 'bitvars', 'localObjects', 'arrays', None, 'verbs', 'flObjects',
              'inventory', 'rooms', 'scripts', 'sounds', 'charsets', 'costumes', 'globalObjects']
DIRS = {'DROO': 'Room', 'DSCR': 'Script', 'DSOU': 'Sound', 'DCOS': 'Costume', 'DCHR': 'Charset'}


def xor69(b):
    return bytes(c ^ 0x69 for c in b)


def blocks(b, p, end):
    """Big-header blocks: 4-character tag + BE32 size (header included)."""
    while p + 8 <= end:
        t = b[p:p + 4].decode('latin1')
        n = struct.unpack('>I', b[p + 4:p + 8])[0]
        if n < 8 or p + n > end:
            return
        yield t, p, n
        p += n


class Game:
    def __init__(self, gdir):
        self.dir = gdir
        self.idx = xor69(open(os.path.join(gdir, 'SAMNMAX.000'), 'rb').read())
        self.dat = xor69(open(os.path.join(gdir, 'SAMNMAX.001'), 'rb').read())
        self.maxs = {}
        self.dirs = {}          # 'Room'... -> [(room, offset)]
        self.arrays = []        # (num, a, b, type) as readArrayFromIndexFile reads them
        self.dobj = 0
        for t, p, n in blocks(self.idx, 0, len(self.idx)):
            b = self.idx[p + 8:p + n]
            if t == 'MAXS':
                if n != 38:
                    raise SystemExit(f'MAXS of {n} bytes: not ScummEngine_v6::readMAXS (38)')
                v = struct.unpack('<15H', b[:30])
                self.maxs = {k: x for k, x in zip(MAXS_NAMES, v) if k}
            elif t in DIRS:
                c = struct.unpack('<H', b[:2])[0]
                rooms = b[2:2 + c]
                offs = struct.unpack(f'<{c}I', b[2 + c:2 + 5 * c])
                self.dirs[DIRS[t]] = list(zip(rooms, offs))
            elif t == 'DOBJ':
                self.dobj = struct.unpack('<H', b[:2])[0]
            elif t == 'AARY':
                # ScummEngine_v6::readArrayFromIndexFile: LE16 num, a, b, c until num == 0;
                # defineArray(num, c == 1 ? kBitArray : kIntArray, 0, 0, a, b) ... see script_v6
                q = 0
                while q + 2 <= len(b):
                    num = struct.unpack('<H', b[q:q + 2])[0]
                    if num == 0:
                        break
                    a, bb, c = struct.unpack('<3H', b[q + 2:q + 8])
                    self.arrays.append((num, a, bb, c))
                    q += 8
        # readRoomsOffsets: LECF, LOFF: a count byte, then (room byte, LE32 offset of its ROOM)
        d = self.dat
        if d[0:4] != b'LECF' or d[8:12] != b'LOFF':
            raise SystemExit('SAMNMAX.001: no LECF > LOFF')
        self.loff = {}
        for i in range(d[16]):
            r, o = struct.unpack('<BI', d[17 + 5 * i:22 + 5 * i])
            self.loff[r] = o

    def resource(self, typ, i):
        """(room, absolute offset, tag, size) of a global resource, or None."""
        if typ == 'Room':
            o = self.loff.get(i)
            if o is None:
                return None
            room = i
        else:
            room, off = self.dirs[typ][i]
            if room == 0 or room not in self.loff:
                return None
            o = self.loff[room] + off
        tag = self.dat[o:o + 4].decode('latin1')
        size = struct.unpack('>I', self.dat[o + 4:o + 8])[0]
        return room, o, tag, size

    def all_resources(self):
        for typ in ('Room', 'Script', 'Sound', 'Costume', 'Charset'):
            n = len(self.dirs[typ])
            for i in range(n):
                r = self.resource(typ, i)
                if r:
                    yield (typ, i) + r


def cmd_index(g):
    print('MAXS', ', '.join(f'{k} {v}' for k, v in g.maxs.items()))
    for typ, d in g.dirs.items():
        print(f'{typ:8s} {len(d):4d} entries, {sum(1 for r, o in d if r)} present')
    print('DOBJ', g.dobj, 'global objects')
    print('AARY', len(g.arrays), 'global arrays (num, dim a, dim b, type):')
    for a in g.arrays:
        print('   ', a)
    print('LOFF', len(g.loff), 'rooms')


def cmd_list(g):
    for typ, i, room, off, tag, size in g.all_resources():
        print(typ, i, room, off, tag, size)


def cmd_check(g, oracle):
    """ScummVM's createResource sizes (res+ ROUND type idx size) against the blocks here."""
    # a sound is its SOUN block's contents (ScummEngine::readSoundResource keeps what is inside
    # the SOUN header: the SOU/MIDI block), every other resource the whole block
    ours = {(t, i): (tag, size - 8 if tag == 'SOUN' else size)
            for t, i, room, off, tag, size in g.all_resources()}
    seen = {}
    for line in open(oracle, encoding='latin1'):
        f = line.split()
        if len(f) == 5 and f[0] == 'res+' and f[2] in DIRS.values():
            seen[(f[2], int(f[3]))] = int(f[4])
    same = diff = 0
    for k, size in sorted(seen.items()):
        tag, mine = ours.get(k, ('-', None))
        if mine == size:
            same += 1
        else:
            diff += 1
            print(f'{k[0]} {k[1]}: ScummVM {size}, block {tag} {mine}'
                  + (f' ({size - mine:+d})' if mine is not None else ''))
    print(f'{same} the same, {diff} different, of {len(seen)} resources the run loaded')
    return diff == 0


def main():
    a = sys.argv[1:]
    if not a or a[0] not in ('index', 'list', 'check'):
        print(__doc__)
        return 2
    cmd = a.pop(0)
    oracle = a.pop() if cmd == 'check' else None
    gdir = a[0] if a else localcfg.get('SNM_DIR')
    if not gdir:
        raise SystemExit('no GAME_DIR and no SNM_DIR in local.ini')
    g = Game(gdir)
    if cmd == 'index':
        cmd_index(g)
    elif cmd == 'list':
        cmd_list(g)
    else:
        return 0 if cmd_check(g, oracle) else 1
    return 0


if __name__ == '__main__':
    sys.exit(main())

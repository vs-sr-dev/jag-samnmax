#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Every script of a SCUMM v5 game through descumm, and which opcodes the game uses.

Usage:
    python tools/foa_scripts.py <game dir> <out dir> --descumm EXE --scummvm SRC
                                [--ops OPS_C] [--base ATLANTIS]

Writes <out dir>/<name>.bin (each block with its header, as descumm -5 wants it) and its
listing <name>.txt, then reports:
  - the opcodes used (by ScummVM's v5 table, engines/scumm/script_v5.cpp setupOpcodes), with
    how many scripts use each;
  - with --ops, the handler functions the game needs that the given C file does not define
    (first use: JaguarMI's csrc/scumm/ops_v5.c);
  - the sub-opcodes descumm names per family (actorOps, roomOps, verbOps...), as a list to
    check the C's cases against.
Names: sc_NNN (global), rRRR_lsNNN (local), rRRR_en / rRRR_ex, rRRR_oc_OOOO (an object's
VERB block).  descumm (scummvm-tools, GPL) is a development tool, never part of the ROM.
"""
import argparse
import collections
import os
import re
import struct
import subprocess


def blocks(b, off, end):
    while off + 8 <= end:
        tag = b[off:off + 4]
        size = struct.unpack_from('>I', b, off + 4)[0]
        if size < 8 or off + size > end:
            return
        yield off, size, tag
        off += size


def v5_table(src):
    t = {}
    for m in re.finditer(r'OPCODE\(0x([0-9A-Fa-f]{2}),\s*(\w+)\)',
                         open(os.path.join(src, 'engines/scumm/script_v5.cpp')).read()):
        t.setdefault(int(m.group(1), 16), m.group(2))
    return t


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dir')
    ap.add_argument('out')
    ap.add_argument('--descumm', required=True)
    ap.add_argument('--scummvm', required=True, help='ScummVM source tree')
    ap.add_argument('--ops', help='C file whose o5_/o4_ functions count as implemented')
    ap.add_argument('--base', default='ATLANTIS')
    a = ap.parse_args()
    b = bytes(x ^ 0x69 for x in open(os.path.join(a.dir, a.base + '.001'), 'rb').read())
    idx = bytes(x ^ 0x69 for x in open(os.path.join(a.dir, a.base + '.000'), 'rb').read())
    os.makedirs(a.out, exist_ok=True)

    # global script numbers: DSCR = count, rooms[count], offsets[count] (offset within LFLF)
    dscr = None
    for o, s, t in blocks(idx, 0, len(idx)):
        if t == b'DSCR':
            n = struct.unpack_from('<H', idx, o + 8)[0]
            rooms = idx[o + 10:o + 10 + n]
            offs = struct.unpack_from('<%dI' % n, idx, o + 10 + n)
            dscr = {(rooms[i], offs[i]): i for i in range(n) if rooms[i]}
    loff = {}
    for lo, ls, lt in blocks(b, 0, len(b)):
        for fo, fs, ft in blocks(b, lo + 8, lo + ls):
            if ft == b'LOFF':
                n = b[fo + 8]
                for i in range(n):
                    r, off = struct.unpack_from('<BI', b, fo + 9 + 5 * i)
                    loff[off] = r
    items = []
    for lo, ls, lt in blocks(b, 0, len(b)):
        for fo, fs, ft in blocks(b, lo + 8, lo + ls):
            if ft != b'LFLF':
                continue
            room = None
            for ro, rs, rt in blocks(b, fo + 8, fo + fs):
                if rt == b'ROOM':
                    room = loff.get(ro, -1)
                    for co, cs, ct in blocks(b, ro + 8, ro + rs):
                        if ct == b'LSCR':
                            items.append(('r%03d_ls%03d' % (room, b[co + 8]), b[co:co + cs]))
                        elif ct == b'ENCD':
                            items.append(('r%03d_en' % room, b[co:co + cs]))
                        elif ct == b'EXCD':
                            items.append(('r%03d_ex' % room, b[co:co + cs]))
                        elif ct == b'OBCD':
                            hd = verb = None
                            for po, ps, pt in blocks(b, co + 8, co + cs):
                                if pt == b'CDHD':
                                    hd = struct.unpack_from('<H', b, po + 8)[0]
                                elif pt == b'VERB':
                                    verb = b[po:po + ps]
                            if verb:
                                items.append(('r%03d_oc_%04d' % (room, hd or 0), verb))
                elif rt == b'SCRP':
                    num = None
                    for rel in (ro - fo, ro - fo - 8, ro - lo, ro):   # which base DSCR counts from
                        if dscr and (room, rel) in dscr:
                            num = dscr[(room, rel)]
                            break
                    items.append(('sc_%03d' % num if num is not None else 'r%03d_sc@%x' % (room, ro - fo),
                                  b[ro:ro + rs]))

    table = v5_table(a.scummvm)
    used = collections.Counter()
    first = {}
    subops = collections.defaultdict(collections.Counter)
    errors = []
    for name, blk in items:
        bp = os.path.join(a.out, name + '.bin')
        tp = os.path.join(a.out, name + '.txt')
        with open(bp, 'wb') as f:
            f.write(blk)
        r = subprocess.run([a.descumm, '-5', bp], capture_output=True, text=True, errors='replace')
        with open(tp, 'w') as f:
            f.write(r.stdout)
        if r.returncode or 'ERROR' in r.stdout or 'Unknown' in r.stdout:
            errors.append(name)
        seen = set()
        for line in r.stdout.splitlines():
            m = re.match(r'\[[0-9A-F]+\] \(([0-9A-F]{2})\)\s+(.*)', line.strip())
            if not m:
                continue
            op = int(m.group(1), 16)
            fn = table.get(op, '?%02X' % op)
            seen.add(fn)
            body = m.group(2)
            fam = re.match(r'(\w+)\((.*)', body)
            if fam and fam.group(1) in ('ActorOps', 'actorOps', 'RoomOps', 'roomOps', 'VerbOps',
                                        'verbOps', 'CursorCommand', 'cursorCommand', 'StringOps',
                                        'stringOps', 'ResourceRoutines', 'resourceRoutines',
                                        'MatrixOps', 'matrixOps', 'SoundKludge', 'soundKludge',
                                        'SystemOps', 'systemOps', 'saveLoadGame', 'wait', 'Wait'):
                for sub in re.findall(r'([A-Za-z][A-Za-z0-9]*)\(', fam.group(2)):
                    subops[fn][sub] += 1
        for fn in seen:
            used[fn] += 1
            first.setdefault(fn, name)
    print('%d scripts dumped to %s (%d with descumm errors%s)' % (
        len(items), a.out, len(errors), (': ' + ', '.join(errors[:10])) if errors else ''))
    print('\n== handlers used: %d' % len(used))
    impl = None
    if a.ops:
        impl = set(re.findall(r'^(?:static\s+)?void\s+(o[45]_\w+)\s*\(', open(a.ops).read(), re.M))
    for fn, n in sorted(used.items(), key=lambda x: x[0]):
        mark = '' if impl is None else ('' if fn in impl else '   <-- not in ' + os.path.basename(a.ops))
        print('  %-28s %5d  (first: %s)%s' % (fn, n, first[fn], mark))
    if impl is not None:
        missing = sorted(f for f in used if f not in impl)
        print('\n== missing from %s: %d  %s' % (a.ops, len(missing), ', '.join(missing)))
    print('\n== sub-opcodes by family (descumm names)')
    for fn in sorted(subops):
        print('  %s: %s' % (fn, ', '.join('%s %d' % kv for kv in sorted(subops[fn].items()))))


if __name__ == '__main__':
    main()

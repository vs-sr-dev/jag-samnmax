#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Survey of a SCUMM v5 game's data (first target: Indiana Jones and the Fate of Atlantis,
DOS floppy): the numbers of docs/feasibility.md.

Usage:
    python tools/foa_survey.py <game dir> [--base ATLANTIS] [--rooms]

Format notes (v5, "big header"):
- every block is a 4-character tag + BE32 size (header included);
- ATLANTIS.000 (index) and ATLANTIS.001 (data) are both XORed with 0x69;
- LECF > LOFF + LFLF*; LFLF = ROOM + the room's SCRP/SOUN/COST/CHAR resources;
- ROOM > RMHD (width, height, objects: LE16), CYCL, TRNS, EPAL, BOXD, BOXM, CLUT, SCAL,
  RMIM > RMIH (z-planes) + IM00 > SMAP + ZPnn; OBIM > IMHD + IMnn > SMAP + ZPnn;
  OBCD, EXCD, ENCD, NLSC, LSCR;
- SMAP = header + one LE32 offset per 8-pixel strip (from the SMAP block start), the strips
  (first byte = codec).
"""
import argparse
import collections
import lzma
import os
import struct
import zlib


def blocks(b, off, end):
    while off + 8 <= end:
        tag = b[off:off + 4].decode('latin1')
        size = struct.unpack_from('>I', b, off + 4)[0]
        if size < 8 or off + size > end:
            return
        yield off, size, tag
        off += size


def child(b, off, size, want):
    for o, s, t in blocks(b, off + 8, off + size):
        if t == want:
            return o, s
    return None


def smap_codecs(b, so, ss, nstrips):
    offs = [struct.unpack_from('<I', b, so + 8 + 4 * i)[0] for i in range(nstrips)] + [ss]
    out = []
    for i in range(nstrips):
        if offs[i] == 0 or offs[i] >= ss:
            out.append((None, 0))
            continue
        nxt = min([o for o in offs[i + 1:] if o > offs[i]] or [ss])
        out.append((b[so + offs[i]], nxt - offs[i]))
    return out


def fam(c):
    if c is None:
        return 'none'
    if c == 1:
        return 'raw(1)'
    if 14 <= c <= 18 or 24 <= c <= 28:
        return 'basic(14-18/24-28)'
    if 34 <= c <= 38 or 44 <= c <= 48:
        return 'basic-trans(34-38/44-48)'
    if 64 <= c <= 68 or 104 <= c <= 108:
        return 'majmin(64-68/104-108)'
    if 84 <= c <= 88 or 124 <= c <= 128:
        return 'majmin-trans(84-88/124-128)'
    return 'other(%d)' % c


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dir')
    ap.add_argument('--base', default='ATLANTIS')
    ap.add_argument('--rooms', action='store_true', help='one line per room')
    a = ap.parse_args()
    raw = open(os.path.join(a.dir, a.base + '.001'), 'rb').read()
    b = bytes(x ^ 0x69 for x in raw)
    idx = bytes(x ^ 0x69 for x in open(os.path.join(a.dir, a.base + '.000'), 'rb').read())

    print('== index %s.000: %d bytes' % (a.base, len(idx)))
    for o, s, t in blocks(idx, 0, len(idx)):
        extra = ''
        if t == 'MAXS':
            v = struct.unpack_from('<9H', idx, o + 8)
            extra = ('vars %d, unk %d, bitvars %d, localobj %d, arrays %d, unk %d, verbs %d,'
                     ' fl-objects %d, inventory %d' % v)
        elif t[0] == 'D':
            n = struct.unpack_from('<H', idx, o + 8)[0]
            extra = '%d entries' % n
        print('  %s %6d  %s' % (t, s, extra))

    tags = collections.Counter()
    cnts = collections.Counter()
    rooms = []
    codec_b = collections.Counter()
    codec_room = collections.Counter()
    codec_obj = collections.Counter()
    zcount = collections.Counter()
    snd = collections.Counter()
    sndn = collections.Counter()
    cat = collections.defaultdict(bytearray)   # category -> concatenated blocks (compressibility)
    scal_rooms = 0
    for lo, ls, lt in blocks(b, 0, len(b)):
        assert lt == 'LECF'
        for fo, fs, ft in blocks(b, lo + 8, lo + ls):
            tags[ft] += fs
            if ft != 'LFLF':
                continue
            for ro, rs, rt in blocks(b, fo + 8, fo + fs):
                tags['LFLF/' + rt] += rs
                cnts[rt] += 1
                if rt == 'SOUN':
                    cat['sound'] += b[ro:ro + rs]

                    def walk(o, e, depth):
                        for so, ss, st in blocks(b, o, e):
                            if st in ('SOU ', 'SOUN') and depth < 3:
                                walk(so + 8, so + ss, depth + 1)
                            else:
                                snd[st] += ss
                                sndn[st] += 1
                    walk(ro + 8, ro + rs, 0)
                elif rt == 'COST':
                    cat['costume'] += b[ro:ro + rs]
                elif rt == 'SCRP':
                    cat['script'] += b[ro:ro + rs]
                elif rt == 'CHAR':
                    cat['charset'] += b[ro:ro + rs]
                if rt != 'ROOM':
                    continue
                r = {'off': ro, 'size': rs, 'obim': 0, 'nobim': 0, 'rmim': 0, 'zp': 0,
                     'scripts': 0, 'scal': False}
                for co, cs, ct in blocks(b, ro + 8, ro + rs):
                    tags['ROOM/' + ct] += cs
                    if ct == 'RMHD':
                        r['w'], r['h'], r['nobj'] = struct.unpack_from('<HHH', b, co + 8)
                    elif ct == 'SCAL':
                        sc = struct.unpack_from('<16H', b, co + 8)
                        r['scal'] = any(sc)
                    elif ct == 'RMIM':
                        r['rmim'] = cs
                        cat['room image'] += b[co:co + cs]
                        nz = struct.unpack_from('<H', b, co + 16)[0]
                        r['zp'] = nz
                        zcount[nz] += 1
                        im = child(b, co, cs, 'IM00')
                        sm = child(b, im[0], im[1], 'SMAP')
                        cs_ = smap_codecs(b, sm[0], sm[1], r['w'] // 8)
                        for c, n in cs_:
                            codec_b[fam(c)] += n
                            codec_room[c] += 1
                        r['codecs'] = sorted(set(c for c, _ in cs_ if c is not None))
                        for zo, zs, zt in blocks(b, im[0] + 8, im[0] + im[1]):
                            if zt.startswith('ZP'):
                                tags['zplanes'] += zs
                    elif ct == 'OBIM':
                        r['obim'] += cs
                        r['nobim'] += 1
                        cat['object image'] += b[co:co + cs]
                        hd = child(b, co, cs, 'IMHD')
                        w = struct.unpack_from('<H', b, hd[0] + 8 + 12)[0] if hd else 0
                        for io, isz, it in blocks(b, co + 8, co + cs):
                            if it.startswith('IM') and it != 'IMHD':
                                sm = child(b, io, isz, 'SMAP')
                                if sm and w:
                                    for c, n in smap_codecs(b, sm[0], sm[1], w // 8):
                                        codec_obj[c] += 1
                                        codec_b[fam(c)] += n
                    elif ct in ('OBCD', 'LSCR', 'EXCD', 'ENCD'):
                        r['scripts'] += cs
                        cat['room script/obj code'] += b[co:co + cs]
                    else:
                        cat['room other'] += b[co:co + cs]
                scal_rooms += r['scal']
                rooms.append(r)

    total = len(b)
    print('\n== data %s.001: %d bytes (%.2f MiB)' % (a.base, total, total / 1048576))
    for t in sorted(tags, key=lambda t: -tags[t]):
        if '/' in t or t == 'zplanes':
            print('  %-14s %9d  %5.1f%%  %s' % (t, tags[t], 100 * tags[t] / total,
                                               ('x%d' % cnts[t.split('/')[1]]) if '/' in t and t.startswith('LFLF') else ''))
    print('\n== sound sub-blocks (bytes, count)')
    for t in sorted(snd, key=lambda t: -snd[t]):
        print('  %-6r %9d  %4d' % (t, snd[t], sndn[t]))
    print('\n== rooms: %d' % len(rooms))
    sizes = collections.Counter((r['w'], r['h']) for r in rooms)
    print('  sizes: ' + ', '.join('%dx%d:%d' % (w, h, n) for (w, h), n in sorted(sizes.items(), key=lambda x: -x[1])))
    big = sorted(rooms, key=lambda r: -r['w'] * r['h'])[:6]
    print('  largest: ' + ', '.join('%dx%d' % (r['w'], r['h']) for r in big))
    print('  z-planes per room: ' + ', '.join('%d:%d' % kv for kv in sorted(zcount.items())))
    print('  rooms with scale slots: %d' % scal_rooms)
    print('  largest ROOM blocks: ' + ', '.join('%d' % r['size'] for r in sorted(rooms, key=lambda r: -r['size'])[:6]))
    print('\n== strip codecs (count of strips): rooms ' +
          ', '.join('%s:%d' % (c, n) for c, n in sorted(codec_room.items(), key=lambda x: (x[0] is None, x[0] or 0))))
    print('   objects ' + ', '.join('%s:%d' % (c, n) for c, n in sorted(codec_obj.items(), key=lambda x: (x[0] is None, x[0] or 0))))
    print('   bytes by family: ' + ', '.join('%s %d' % kv for kv in sorted(codec_b.items(), key=lambda x: -x[1])))
    print('\n== compressibility (zlib -9 / xz), what a packer could expect')
    allc = 0
    for k in sorted(cat, key=lambda k: -len(cat[k])):
        d = bytes(cat[k])
        z = len(zlib.compress(d, 9))
        x = len(lzma.compress(d, preset=9))
        allc += len(d)
        print('  %-22s %9d -> zlib %9d (%.2f)  xz %9d (%.2f)' % (k, len(d), z, z / len(d), x, x / len(d)))
    print('  (categorised %d of %d bytes)' % (allc, total))
    if a.rooms:
        print('\n== per room')
        for i, r in enumerate(rooms):
            print('  #%-3d %4dx%-3d z%d obj%-3d rmim %7d obim %7d (%3d) scripts %6d codecs %s%s'
                  % (i, r['w'], r['h'], r['zp'], r['nobj'], r['rmim'], r['obim'], r['nobim'],
                     r['scripts'], r.get('codecs'), ' scal' if r['scal'] else ''))


if __name__ == '__main__':
    main()

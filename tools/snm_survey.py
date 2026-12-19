#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Survey of Sam & Max Hit the Road's data (SCUMM v6, CD).  Read-only on the game folder.

    python tools/snm_survey.py GAME_DIR

GAME_DIR holds SAMNMAX.000 (index), SAMNMAX.001 (data) and MONSTER.SOU (the voices).
Prints: the index (MAXS, directories, global arrays), the data by block type, the rooms'
sizes, strip codecs and z-planes, the sound resources' kinds, the costumes, and the voice
file (entries, sample format, lengths, gaps between entries).
"""
import collections
import hashlib
import os
import struct
import sys


def xor69(b):
    return bytes(c ^ 0x69 for c in b)


def blocks(b, p, end):
    """SCUMM v5/v6 big headers: 4-char tag + BE32 size (header included)."""
    while p + 8 <= end:
        t = b[p:p+4].decode('latin1')
        n = struct.unpack('>I', b[p+4:p+8])[0]
        if n < 8 or p + n > end:
            return
        yield t, p, n
        p += n


def survey_index(path):
    raw = open(path, 'rb').read()
    print('SAMNMAX.000', len(raw), 'bytes, MD5', hashlib.md5(raw).hexdigest())
    idx = xor69(raw)
    for t, p, n in blocks(idx, 0, len(idx)):
        if t == 'MAXS':
            names = ['vars', '-', 'bitvars', 'localobjs', 'arrays', '-', 'verbs', 'flobjects',
                     'inventory', 'rooms', 'scripts', 'sounds', 'charsets', 'costumes',
                     'globalobjs']
            v = struct.unpack('<15H', idx[p+8:p+38])
            print('MAXS', ', '.join(f'{a} {b}' for a, b in zip(names, v) if a != '-'))
        elif t == 'AARY':
            q, arrs = p + 8, []
            while q + 8 <= p + n:
                num, a, b_, c = struct.unpack('<4H', idx[q:q+8])
                if num == 0:
                    break
                arrs.append((num, a, b_, c))
                q += 8
            print('AARY', len(arrs), 'global arrays (num, dim1, dim2, type):', arrs)
        elif t.startswith('D'):
            print(t, struct.unpack('<H', idx[p+8:p+10])[0], 'entries')


def strip_codecs(b, p, n, w):
    out = []
    for i in range(w // 8):
        o = struct.unpack('<I', b[p+8+4*i:p+12+4*i])[0]
        if 8 <= o < n:
            out.append(b[p+o])
    return out


def survey_data(path):
    dat = xor69(open(path, 'rb').read())
    assert dat[:4] == b'LECF'
    p = 8
    assert dat[p:p+4] == b'LOFF'
    room_at = {}
    for i in range(dat[p+8]):
        r = dat[p+9+5*i]
        room_at[struct.unpack('<I', dat[p+10+5*i:p+14+5*i])[0]] = r
    tot, cnt = collections.Counter(), collections.Counter()
    roomsub, codecs, zplanes, sizes = (collections.Counter() for _ in range(4))
    soun, costs, lflfs = collections.Counter(), [], []
    for t, p, n in blocks(dat, 8, len(dat)):
        tot[t] += n
        cnt[t] += 1
        if t != 'LFLF':
            continue
        L = {'room': room_at.get(p + 8, '?'), 'size': n, 'ncost': 0, 'cost': 0}
        for t2, p2, n2 in blocks(dat, p+8, p+n):
            tot['LFLF/'+t2] += n2
            cnt['LFLF/'+t2] += 1
            if t2 == 'ROOM':
                w = 0
                for t3, p3, n3 in blocks(dat, p2+8, p2+n2):
                    roomsub[t3] += n3
                    if t3 == 'RMHD':
                        w, h, _ = struct.unpack('<3H', dat[p3+8:p3+14])
                        sizes[(w, h)] += 1
                        L['w'] = w
                    elif t3 == 'RMIM':
                        for t4, p4, n4 in blocks(dat, p3+8, p3+n3):
                            if t4 == 'IM00':
                                nz = 0
                                for t5, p5, n5 in blocks(dat, p4+8, p4+n4):
                                    if t5 == 'SMAP':
                                        for c in strip_codecs(dat, p5, n5, w):
                                            codecs[c] += 1
                                    elif t5.startswith('ZP'):
                                        nz += 1
                                zplanes[nz] += 1
                    elif t3 == 'OBIM':
                        for t4, p4, n4 in blocks(dat, p3+8, p3+n3):
                            if t4.startswith('IM') and t4 != 'IMHD':
                                for t5, p5, n5 in blocks(dat, p4+8, p4+n4):
                                    roomsub['OBIM/'+t5] += n5
            elif t2 == 'SOUN':
                soun[dat[p2+8:p2+12].decode('latin1')] += 1
            elif t2 == 'COST':
                costs.append(n2)
                L['ncost'] += 1
                L['cost'] += n2
        lflfs.append(L)

    print('\n== data by block (count, bytes, MiB)')
    for k, v in sorted(tot.items(), key=lambda kv: -kv[1]):
        print(f'  {k:12} {cnt[k]:5} {v:10} {v/1048576:6.2f}')
    print('\n== ROOM sub-blocks')
    for k, v in sorted(roomsub.items(), key=lambda kv: -kv[1]):
        print(f'  {k:12} {v:10}')
    print('\n== room sizes (w, h): rooms', sorted(sizes.items(), key=lambda kv: -kv[1]))
    print('== room strip codecs (codec: strips)', dict(sorted(codecs.items())))
    print('== z-planes (planes: rooms)', dict(sorted(zplanes.items())))
    print('== SOUN first chunk', dict(soun))
    costs.sort()
    print(f'== costumes {len(costs)}: sum {sum(costs)}, median {costs[len(costs)//2]}, '
          f'largest {costs[-5:]}')
    print('== the LFLFs with the most costume bytes (room, width, LFLF, costumes, bytes)')
    for L in sorted(lflfs, key=lambda L: -L['cost'])[:10]:
        print(f"  room {L['room']:3} w {L.get('w')} LFLF {L['size']} costumes {L['ncost']} {L['cost']}")


def survey_voices(path):
    d = open(path, 'rb').read()
    assert d[:4] == b'SOU '
    p, lens, gaps = 8, [], []
    rates, packs = collections.Counter(), collections.Counter()
    while p < len(d):
        if d[p:p+4] != b'VCTL':          # the file has junk between some entries
            i = d.find(b'VCTL', p)
            if i < 0:
                gaps.append((p, len(d) - p))
                break
            gaps.append((p, i - p))
            p = i
        q = p + struct.unpack('>I', d[p+4:p+8])[0]
        assert d[q:q+19] == b'Creative Voice File'
        r, tot = q + struct.unpack('<H', d[q+20:q+22])[0], 0
        while d[r] != 0:
            bl = d[r+1] | d[r+2] << 8 | d[r+3] << 16
            if d[r] == 1:
                rates[1000000 // (256 - d[r+4])] += 1
                packs[d[r+5]] += 1
                tot += bl - 2
            else:
                tot += bl
            r += 4 + bl
        lens.append(tot)
        p = r + 1
    lens.sort()
    s = sum(lens)
    rate = max(rates, key=rates.get)
    print(f'\n== MONSTER.SOU {len(d)} bytes: {len(lens)} voices, rates {dict(rates)}, '
          f'pack {dict(packs)} (0 = 8-bit unsigned PCM)')
    print(f'  samples {s} = {s/rate/3600:.2f} h; median {lens[len(lens)//2]}, '
          f'p90 {lens[int(len(lens)*.9)]}, p99 {lens[int(len(lens)*.99)]}, max {lens[-1]}')
    print(f'  gaps between entries (offset, bytes): {gaps}')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    g = sys.argv[1]
    survey_index(os.path.join(g, 'SAMNMAX.000'))
    survey_data(os.path.join(g, 'SAMNMAX.001'))
    survey_voices(os.path.join(g, 'MONSTER.SOU'))

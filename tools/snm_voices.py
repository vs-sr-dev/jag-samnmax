#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Sam & Max's voices and digital effects (MONSTER.SOU) for the Jaguar: 10.9 kHz, and their table.

    python tools/snm_voices.py [GAME_DIR] [--out DIR] [--only OFFS,...]
        -> DIR/voices.bin, DIR/soutab.bin               (default build/snm/voices)

MONSTER.SOU ('SOU ' + 8) is a row of entries, each a VCTL block (its mouth sync times, 16-bit
big endian) and a Creative VOC, with some junk between entries (and an 18 998-byte hole at
188 584 068 nothing points to).  The scripts name an entry by the offset of its VCTL (the
voices' escape code 10, the effects' debugMessage), the engine's sound.c startTalkSound.

Checked here, for every entry (else the tool stops): the VCTL is 10 bytes holding the one time
0x0FFF (no lip-sync in the data: the mouth stays open the whole line); the VOC is one sound-data
block (type 1), time constant 211 (22 222 Hz), pack 0 (8-bit unsigned), then the terminator.
So what the logic needs of an entry is its sample count N: the length the oracle and sound.c
give it, ceil(N * 60 * (256 - 211) / 1000000) = ceil(N * 27 / 10000) jiffies.

The samples at the DSP's output rate, 10 933.76 Hz (SCLK 37, tools/memory_map.py): the DSP adds
one voice sample to each sample it outputs.  (Session 9's listening test chose ~11 kHz over
10.1 kHz; session 10 fixed the output at SCLK 37, the most the DSP affords with Sam & Max's
music.)  22 222 -> 10 934 Hz is the fraction UP / DOWN = 185 / 376 (4 ppm off, 0.007 cent; the
closest with UP < 256, found from memory_map.AUDIO_SCLK and written into the table):
scipy's polyphase resampler (Kaiser window, beta 8), 8-bit SIGNED (what the DSP adds),
M = ceil(N * 185 / 376) bytes (N * 185 fits 32 bits: N < 2^24).  voices.bin is the entries'
samples in a row, in the table's order.

soutab.bin (big endian, csrc/cd/soutab.c): 'SOUT', count, EVERY (32), UP, DOWN, then a u32 per
EVERY entries: the byte offset in voices.bin of entry k * EVERY; then per entry, sorted by its
MONSTER.SOU offset, 7 bytes: the offset (u32) and N (u24).  An entry's place in voices11.bin is
its block's offset plus the M of the entries before it in that block.

--only: the given entries only (a development disc with a few voices; the table still lists
every entry, the samples of the others left out and their N kept).
"""
import os
import struct
import sys

import numpy as np
from scipy.signal import resample_poly

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import localcfg  # noqa: E402
import memory_map  # noqa: E402

EVERY = 32


def fraction():
    """UP / DOWN closest to the DSP's rate over the VOCs' 22 222 Hz, UP < 256 (N * UP < 2^32)"""
    r = (26590906 / (64 * (memory_map.AUDIO_SCLK + 1))) / (1e6 / (256 - 211))
    return min(((up, round(up / r)) for up in range(1, 256)),
               key=lambda f: abs(f[0] / f[1] / r - 1))


UP, DOWN = fraction()               # SCLK 37: 185 / 376
SYNC = 0x0FFF


def entries(d):
    """(VCTL offset, sample offset, N) for every entry, checked"""
    assert d[:4] == b'SOU ', 'not a SOU file'
    out, p, junk = [], 8, 0
    while p < len(d):
        if d[p:p + 4] != b'VCTL':
            i = d.find(b'VCTL', p)
            if i < 0:
                junk += len(d) - p
                break
            junk += i - p
            p = i
        n = struct.unpack('>I', d[p + 4:p + 8])[0]
        assert n == 10 and struct.unpack('>H', d[p + 8:p + 10])[0] == SYNC, \
            f'VCTL at {p}: {d[p:p + n].hex()}'
        q = p + n
        assert d[q:q + 19] == b'Creative Voice File', f'no VOC after the VCTL at {p}'
        r = q + struct.unpack('<H', d[q + 20:q + 22])[0]
        assert d[r] == 1, f'VOC at {q}: first block type {d[r]}'
        bl = d[r + 1] | d[r + 2] << 8 | d[r + 3] << 16
        tc, pack = d[r + 4], d[r + 5]
        assert tc == 211 and pack == 0, f'VOC at {q}: tc {tc} pack {pack}'
        assert d[r + 4 + bl] == 0, f'VOC at {q}: more than one block'
        out.append((p, r + 6, bl - 2))
        p = r + 4 + bl + 1
    return out, junk


def out_len(n):
    """M: the samples an entry of N has at the DSP's rate (csrc/cd/soutab.c the same)"""
    return (n * UP + DOWN - 1) // DOWN


def resample(x):
    """22 222 Hz unsigned 8-bit -> 10 934 Hz signed 8-bit (out_len(N) samples)"""
    s = np.frombuffer(x, np.uint8).astype(np.float64) - 128
    y = resample_poly(s, UP, DOWN, window=('kaiser', 8.0))
    return np.clip(np.round(y), -128, 127).astype(np.int8).tobytes()


def main():
    a = sys.argv[1:]
    out = os.path.join(os.path.dirname(HERE), 'build', 'snm', 'voices')
    only = None
    if '--out' in a:
        i = a.index('--out')
        out = a[i + 1]
        del a[i:i + 2]
    if '--only' in a:
        i = a.index('--only')
        only = {int(x) for x in a[i + 1].split(',')}
        del a[i:i + 2]
    game = a[0] if a else localcfg.get('SNM_DIR')
    d = open(os.path.join(game, 'MONSTER.SOU'), 'rb').read()
    ents, junk = entries(d)
    offs = [e[0] for e in ents]
    assert offs == sorted(offs)
    if only:
        missing = only - set(offs)
        assert not missing, f'--only: not an entry: {sorted(missing)}'

    os.makedirs(out, exist_ok=True)
    blocks, pos, tab = [], 0, bytearray()
    with open(os.path.join(out, 'voices.bin'), 'wb') as f:
        for i, (p, s, n) in enumerate(ents):
            if i % EVERY == 0:
                blocks.append(pos)
            m = out_len(n)
            if only is None or p in only:
                y = resample(d[s:s + n])
                assert len(y) == m
                f.write(y)
            else:
                f.write(bytes(m))              # silence: the places stay the same
            pos += m
            assert n < 1 << 24
            tab += struct.pack('>I', p) + struct.pack('>I', n)[1:]
    t = b'SOUT' + struct.pack('>IIII', len(ents), EVERY, UP, DOWN)
    t += b''.join(struct.pack('>I', b) for b in blocks) + bytes(tab)
    open(os.path.join(out, 'soutab.bin'), 'wb').write(t)
    secs = sum(e[2] for e in ents) / 22222
    print(f'snm_voices: {len(ents)} entries ({secs / 3600:.2f} h), junk {junk} bytes; '
          f'{UP}/{DOWN} of 22 222 Hz; voices.bin {pos:,} bytes, soutab.bin {len(t):,} bytes'
          + (f' ({len(only)} entries with samples)' if only else ''))


if __name__ == '__main__':
    main()

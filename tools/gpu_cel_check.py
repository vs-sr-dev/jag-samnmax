#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
# developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING.
"""The GPU's costume cels (src/gpu_room.s, GQ_CEL) against ScummVM's byleRLEDecode.

    python tools/gpu_cel_check.py [CELS_FILE ...] [--vary N] [--seed S] [--every N]

As tools/gpu_strip_check.py does for the strips: the REAL GPU server (build/main.bin, through
build/main.lst) runs in tools/opl2/jrisc.py and is handed one GQ_CEL per cel, its block filled
as csrc/jag/jag_gfx.c plat_drawCel fills it (the fields map.inc names); what it writes into a
front buffer, through a z-plane, is compared byte for byte with BaseCostumeRenderer::
skipCelLines + byleRLEDecode (base-costume.cpp; csrc/ref/costume_ref.c is the C copy),
transcribed below.  The front buffer holds a pattern first, so a pixel written that should not
be shows; the z-plane is a pseudo-random pattern of bits.

The cels are the ones the game drew: scumm_pc --cels FILE writes each with its CelDraw and its
run-length stream (default: build/cels/*.cels).  Each distinct one is checked as drawn, then
--vary N more times (default 6) with other scales, scale indices, directions, x scale index
steps (v4 +1, v5 the direction), column skips, positions across the edges and z-planes; a v5
cel (its dump carries the shadow table) half the time with the shadow colour 13 put into its
palette and a shuffled table, so that the shadow (_shadowTable[*dst]) is drawn.
Exit 1 at the first difference.
"""
import glob
import os
import random
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, 'opl2'))
import jrisc  # noqa: E402
from gpu_strip_check import Gpu as StripGpu, serve, map_inc, lst_symbols, server_code  # noqa: E402

PITCH = 320                         # the main screen (v < 7)
STRIPS = 40                         # the z-plane's bytes a row
FRONT = 0x060000                    # the front buffer in the simulated DRAM (rows -64 .. 255)
MASK = 0x0A0000                     # the z-plane (rows -64 .. 255)
SRC = 0x0C0000                      # the run-length stream (+ its alignment)
TABLE = 0x0B8000                    # smallCostumeScaleTable
PTABS = 0x0B9000                    # room for the 68000's per-cel tables, if the block has them
SHADOW = 0x0BA000                   # v5's shadow table (CEL_SHADOW), when the cel has one
ROWS_ABOVE = 64


class Gpu(StripGpu):
    """gpu_strip_check's GPU, plus sharq and sh (gq_cel uses them)."""

    def step(self, in_slot=False):
        w = self.word(self.pc)
        op, s, d = w >> 10, (w >> 5) & 31, w & 31
        if op == 23:                                    # sh Rs, Rd: by Rs, > 0 right, < 0 left
            self.pc += 2
            self.steps += 1
            n = self.r[s] & 0x3F                         # the TRM: 6 bits, signed
            n = n - 64 if n & 32 else n
            v = self.r[d]
            if n >= 0:
                self.c = bool(v & 1)
                v = v >> n if n < 32 else 0
            else:
                self.c = bool(v >> 31)
                v = (v << -n) & jrisc.M32 if n > -32 else 0
            self.r[d] = self.zn(v)
            return
        if op == 27:                                    # sharq: arithmetic, n = s or 32
            self.pc += 2
            self.steps += 1
            n = s or 32
            v = self.r[d]
            self.c = bool(v & 1)
            if v >> 31:
                v = (v | ~jrisc.M32) >> n
            else:
                v >>= n
            self.r[d] = self.zn(v)
            return
        super().step(in_slot)


def scale_table():
    src = open(os.path.join(REPO, 'csrc', 'scumm', 'costume.c')).read()
    body = src[src.index('smallCostumeScaleTable[256]'):]
    body = body[body.index('{') + 1:body.index('}')]
    t = [int(x, 0) for x in re.findall(r'0x[0-9A-Fa-f]+|\d+', body)]
    if len(t) != 256:
        raise SystemExit('gpu_cel_check: smallCostumeScaleTable not found in costume.c')
    return bytes(t)


# --- ScummVM: skipCelLines + byleRLEDecode (the classic renderer's path, no shadow) ---------
def reference(front, mask, c, data, table):
    """front[(y + ROWS_ABOVE) * PITCH + x], mask[(y + ROWS_ABOVE) * STRIPS + x // 8]"""
    src = 0
    rep_len = rep_color = 0
    if c['skipLines']:
        num = c['skipLines'] * c['height']
        while True:
            rep_len = data[src]
            src += 1
            rep_color = rep_len >> c['colorShr']
            rep_len &= c['colorMask']
            if not rep_len:
                rep_len = data[src]
                src += 1
            num -= rep_len
            if num <= 0:
                rep_len = (1 - num) & 0xFF
                break
    x = c['x']
    skip_width = c['skipWidth']
    sxi = c['scaleXIndex']
    dest = (c['y'] + ROWS_ABOVE) * PITCH + x
    mrow = (c['y'] + ROWS_ABOVE) * STRIPS
    dst = dest
    length, color = rep_len, rep_color
    y = c['y']
    height = c['height']
    syi = c['scaleYIndex']
    maskbit = 0x80 >> (x & 7)
    mk = mrow + int(x / 8)                       # C's division: x / 8 truncates
    first = bool(length)
    while True:
        if not first:
            length = data[src]
            src += 1
            color = length >> c['colorShr']
            length &= c['colorMask']
            if not length:
                length = data[src]
                src += 1
        while True:
            if not first:
                if c['scaleY'] == 255 or table[syi & 0xFF] < c['scaleY']:
                    masked =(y < 0 or y >= c['boundsBottom'] or x < 0 or
                              x >= c['boundsRight'] or (mask[mk] & maskbit))
                    if color and not masked:
                        pcolor = c['palette'][color]
                        if pcolor == 13 and c.get('shadow'):     # v5: _shadowTable[*dst]
                            pcolor = c['shadow'][front[dst]]
                        front[dst] = pcolor
                    dst += PITCH
                    mk += STRIPS
                    y += 1
                if c['scaleY'] != 255:
                    syi += 1
                height -= 1
                if not height:
                    skip_width -= 1
                    if not skip_width:
                        return
                    height = c['height']
                    y = c['y']
                    syi = c['scaleYIndex']
                    if c['scaleX'] == 255 or table[sxi] < c['scaleX']:
                        x += c['scaleXStep']
                        if x < 0 or x >= c['boundsRight']:
                            return
                        maskbit = 0x80 >> (x & 7)
                        dest += c['scaleXStep']
                    sxi = (sxi + c['scaleXIndexStep']) & 0xFF
                    dst = dest
                    mk = mrow + int(x / 8)
            first = False
            length = (length - 1) & 0xFF                 # StartPos: } while (--len)
            if not length:
                break


FIELDS = ['x', 'y', 'width', 'height', 'skipLines', 'skipWidth', 'scaleX', 'scaleY',
          'scaleXIndex', 'scaleYIndex', 'scaleXStep', 'scaleXIndexStep', 'colorMask',
          'colorShr', 'boundsRight', 'boundsBottom', 'zbuf']


def read_cels(paths):
    seen, out = set(), []
    for p in paths:
        for line in open(p):
            if not line.startswith('cel ') or line in seen:
                continue
            seen.add(line)
            f = line.split()
            c = dict(zip(FIELDS, (int(v) for v in f[1:18])))
            c['palette'] = bytes.fromhex(f[18])
            c['data'] = bytes.fromhex(f[19]) if len(f) > 19 else b''
            # the shadow table (v5), "-" or absent: none
            c['shadow'] = bytes.fromhex(f[20]) if len(f) > 20 and f[20] != '-' else None
            out.append(c)
    return out


def variants(c, n, rng):
    """n other draws of the same cel: what paintCel could hand over, edges included"""
    out = []
    w, h = c['width'], c['height']
    for _ in range(n):
        v = dict(c)
        scaled = rng.random() < 0.8
        v['scaleX'] = rng.choice([255, 255, 200, 160, 128, 90, 40, 12, 1]) if scaled else 255
        v['scaleY'] = rng.choice([255, 220, 180, 128, 70, 30, 5]) if scaled else 255
        if v['scaleX'] == 255 and v['scaleY'] == 255 and scaled:
            v['scaleY'] = 128
        v['scaleXIndex'] = rng.randrange(256)
        v['scaleYIndex'] = rng.randrange(256)
        v['scaleXStep'] = rng.choice([1, -1])
        v['scaleXIndexStep'] = rng.choice([1, v['scaleXStep']])
        sl = rng.choice([0, 0, 0, rng.randrange(w)]) if w > 1 else 0
        v['skipLines'] = sl
        v['skipWidth'] = rng.randrange(1, w - sl + 1)
        v['x'] = rng.choice([rng.randrange(0, 320), rng.randrange(-8, 8), rng.randrange(312, 328)])
        v['y'] = rng.choice([rng.randrange(0, 144), rng.randrange(-40, 4),
                             rng.randrange(100, 160)])
        v['boundsBottom'] = rng.choice([144, 200, c['boundsBottom']])
        v['zbuf'] = rng.randrange(4)
        if c.get('shadow') and rng.random() < 0.5:   # v5: the shadow colour, a shuffled table
            pal = bytearray(c['palette'])
            for _ in range(rng.randrange(1, 4)):
                pal[rng.randrange(1, 32)] = 13
            v['palette'] = bytes(pal)
            v['shadow'] = bytes(rng.randrange(256) for _ in range(256))
        out.append(v)
    return out


def main():
    args = sys.argv[1:]
    vary, seed, every = 6, 1, 1
    for opt in ('--vary', '--seed', '--every'):
        if opt in args:
            i = args.index(opt)
            val = int(args[i + 1])
            del args[i:i + 2]
            if opt == '--vary':
                vary = val
            elif opt == '--seed':
                seed = val
            else:
                every = val
    paths = args or sorted(glob.glob(os.path.join(REPO, 'build', 'cels', '*.cels')))
    cels = read_cels(paths)
    if not cels:
        raise SystemExit('gpu_cel_check: no cels (scumm_pc --cels build/cels/NAME.cels ...)')
    rng = random.Random(seed)
    table = scale_table()

    eq = map_inc()
    names = [k[4:] for k in eq if k.startswith('CEL_') and k not in ('CEL_LONGS', 'CEL_RING')]
    code, sy = server_code()
    dram = bytearray(0x200000)
    gpu = Gpu(dram, code, b'', sy['GpuServer'])
    tail_cell, head_cell, ring = eq['GQ_TAIL'], eq['GQ_HEAD'], eq['GQ_RING']
    gpu.run_until(sy['gq_pause'], limit=10_000)
    dram[TABLE:TABLE + 256] = table
    block = eq['CELBUF']
    seq = 0
    n_checked = 0
    steps0 = gpu.steps
    pat_front = bytes((i * 37 + (i // PITCH) * 11 + 5) & 0xFF for i in range(PITCH * 320))
    for k, c0 in enumerate(cels):
        if k % every:
            continue
        for v_i, c in enumerate([c0] + variants(c0, vary, rng)):
            data = c0['data']
            # the z-plane: some bits set, deterministic per draw
            mrng = random.Random(seed * 1000003 + k * 101 + v_i)
            maskbuf = bytearray(mrng.choice([0, 0, 0x81, 0x10, 0xFF, 0x24]) if mrng.random() < 0.3
                                else 0 for _ in range(STRIPS * 320))
            front = bytearray(pat_front)
            reference(front, maskbuf, c, data, table)
            # the GPU's side: buffers, stream, block (as plat_drawCel: xstart 0)
            dram[FRONT:FRONT + len(pat_front)] = pat_front
            plane = MASK                                  # one plane: the zbuf's
            dram[plane:plane + len(maskbuf)] = maskbuf
            align = (k + v_i) & 3
            dram[SRC + align:SRC + align + len(data) + 8] = data + b'\xAA' * 8
            f = {
                'SRC': SRC + align,
                'SKIPN': c['skipLines'] * c['height'] if c['skipLines'] else 0,
                'DEST': FRONT + (c['y'] + ROWS_ABOVE) * PITCH + c['x'],
                'MROW': plane + (c['y'] + ROWS_ABOVE) * STRIPS,
                'X': c['x'], 'Y': c['y'], 'H': c['height'], 'SKIPW': c['skipWidth'],
                'SCALEX': 0xFFFFFFFF if c['scaleX'] == 255 else c['scaleX'],
                'SCALEY': 0xFFFFFFFF if c['scaleY'] == 255 else c['scaleY'],
                'SXI': c['scaleXIndex'], 'SYI': c['scaleYIndex'], 'STEP': c['scaleXStep'],
                'XIS': c['scaleXIndexStep'],
                'CMASK': c['colorMask'], 'CSHR': c['colorShr'], 'BR': c['boundsRight'],
                'BB': c['boundsBottom'], 'TABLE': TABLE,
                'SHADOW': SHADOW if c.get('shadow') else 0,
            }
            if c.get('shadow'):
                dram[SHADOW:SHADOW + 256] = c['shadow']
            if 'PTAB' in names:                          # the identity row table (see gq_cel:
                dram[PTABS:PTABS + 256] = bytes(range(256))   # it builds a scaled one)
                f['PTAB'] = PTABS
                if 'CELPGPU' in eq:                      # poisoned: the GPU must write it
                    dram[eq['CELPGPU']:eq['CELPGPU'] + 256] = b'\xEE' * 256
            # the palette inside the block (a slice past the end would grow the bytearray
            # silently; session 5: on hardware it overwrote the next block's SRC)
            assert eq['CEL_PAL'] * 4 + 32 <= eq['CEL_LONGS'] * 4, 'CEL_PAL past the block'
            blk = bytearray(eq['CEL_LONGS'] * 4)
            for name in names:
                if name in f:
                    struct.pack_into('>I', blk, eq['CEL_' + name] * 4, f[name] & 0xFFFFFFFF)
            blk[eq['CEL_PAL'] * 4:eq['CEL_PAL'] * 4 + 32] = c['palette']
            dram[block:block + len(blk)] = blk
            cmd = ring + (seq & (eq['GQ_N'] - 1)) * 32
            dram[cmd:cmd + 8] = struct.pack('>II', eq['GQ_CEL'], block)
            seq += 1
            dram[head_cell:head_cell + 4] = struct.pack('>I', seq & 0xFFFF)
            serve(gpu, dram, tail_cell, seq, 20_000_000)
            got = dram[FRONT:FRONT + len(front)]
            if got != front:
                for i in range(len(front)):
                    if got[i] != front[i]:
                        break
                yy, xx = divmod(i, PITCH)
                print(f'cel {k} draw {v_i}: {dict((n, c[n]) for n in FIELDS)}')
                print(f'  first difference at x {xx} y {yy - ROWS_ABOVE}: GPU {got[i]:02x} '
                      f'ScummVM {front[i]:02x}')
                sys.exit(1)
            n_checked += 1
        if k % 50 == 0:
            print(f'  {k} of {len(cels)} cels...', flush=True)
    print(f'gpu_cel_check: {n_checked} draws of {len(cels) // every} cels equal to ScummVM\'s '
          f'({(gpu.steps - steps0) / max(n_checked, 1):,.0f} GPU instructions a draw)')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
# developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING.
"""The GPU's strip decoders (src/gpu_room.s, GQ_STRIP) against ScummVM's, every strip of a v5 game.

    python tools/gpu_strip_check.py [GAME_DIR] [--every N] [--rooms A,B,..] [--shift S]
                                    [--build BIN LST MAP]

GAME_DIR: Fate of Atlantis (ATLANTIS.001, the default FOA_DIR) or Sam & Max (SAMNMAX.001,
SNM_DIR); the v6 rooms and objects have the v5 layout (RMIM/IM00/SMAP, IMHD), the BOMP object
images are skipped.  --build: another server's binary, listing and map (session 5: the H1b
hardware test's, assembled on its own) instead of the build's build/main.bin, main.lst and
include/map.inc.  The server starts at GpuServer ($F03020 since H1b: the vectors stay free).

As tools/m0_ref.py did for MI1, before the Jaguar is involved: the REAL GPU server (build/
main.bin, located through build/main.lst; assembled with GPU_V5) runs in tools/opl2/jrisc.py
and is handed one GQ_STRIP command per strip, the strip's bytes in a cartridge image at the
alignment they have; what it writes is compared, byte for byte, with ScummVM's decoders
(gfx.cpp drawStripBasicH / drawStripBasicV / drawStripComplex / drawStripRaw, transcribed
below in Python).  The buffer is filled with a pattern first, so a transparent pixel the GPU
writes (or a pixel outside the strip) shows.  Every room image and every object image state
of the game; the transparent codecs with the room's TRNS colour.  --every N: one strip in N.
Exit 1 on the first difference.
"""
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, os.path.join(HERE, 'opl2'))
import jrisc  # noqa: E402

WINDOW = 0xC00000                  # the banks' window: each image is shown there


class Gpu(jrisc.Gpu):
    """The GPU as jrisc.Gpu, plus mult and rorq (gq_strip uses them) and a cartridge."""

    def __init__(self, dram, code, rom, org=jrisc.G_RAM):
        super().__init__(dram, code, org)
        self.rom = rom                                  # the window's bytes

    def rd32(self, a):
        a &= 0xFFFFFC
        if WINDOW <= a < WINDOW + 0x100000:
            o = a - WINDOW
            return int.from_bytes(self.rom[o:o + 4].ljust(4, b'\xff'), 'big')
        return super().rd32(a)

    def step(self, in_slot=False):
        w = self.word(self.pc)
        op, s, d = w >> 10, (w >> 5) & 31, w & 31
        r = self.r
        if op == 16:                                    # mult: low 16 x low 16
            self.pc += 2
            self.steps += 1
            r[d] = self.zn((r[s] & 0xFFFF) * (r[d] & 0xFFFF))
            return
        if op == 29:                                    # rorq
            self.pc += 2
            self.steps += 1
            n = (s or 32) & 31
            v = r[d]
            r[d] = self.zn(((v >> n) | (v << (32 - n))) & jrisc.M32 if n else v)
            return
        super().step(in_slot)


def serve(gpu, dram, tail_cell, seq, limit):
    """Runs the GPU until GQ_TAIL reaches seq (the commands handed over are done)."""
    start = gpu.steps
    while struct.unpack_from('>I', dram, tail_cell)[0] != seq & 0xFFFF:
        gpu.step()
        if gpu.steps - start > limit:
            raise SystemExit(f'the GPU did not finish command {seq} (pc ${gpu.pc:06X})')


BUILD = {'bin': os.path.join(REPO, 'build', 'main.bin'),
         'lst': os.path.join(REPO, 'build', 'main.lst'),
         'map': os.path.join(REPO, 'include', 'map.inc')}


def build_args(args):
    """--build BIN LST MAP: removed from args, into BUILD."""
    if '--build' in args:
        i = args.index('--build')
        BUILD['bin'], BUILD['lst'], BUILD['map'] = args[i + 1:i + 4]
        del args[i:i + 4]


def server_code(names=()):
    """The GPU server's image and its symbols (GpuRom..GpuRomEnd of the binary; it runs from
    GpuServer)."""
    sy = lst_symbols(['GpuRom', 'GpuRomEnd', 'GpuServer', 'gq_pause', 'gr_go', 'GpuGo'] +
                     list(names))
    code = bytearray(open(BUILD['bin'], 'rb').read()[sy['GpuRom']:sy['GpuRomEnd']])
    o = sy['gr_go'] - sy['GpuServer']                 # released at once: no CD_initm here
    code[o:o + 4] = struct.pack('>I', sy['GpuGo'])
    return bytes(code), sy


def game_data(game_dir):
    """The game's resource file, decrypted: ATLANTIS.001 or SAMNMAX.001."""
    for name in ('ATLANTIS.001', 'SAMNMAX.001'):
        p = os.path.join(game_dir, name)
        if os.path.exists(p):
            return bytes(x ^ 0x69 for x in open(p, 'rb').read())
    raise SystemExit(f'gpu_strip_check: no ATLANTIS.001 or SAMNMAX.001 in {game_dir}')


def map_inc():
    eq = {}
    for line in open(BUILD['map']):
        m = re.match(r'(\w+)\s+EQU\s+\$([0-9A-Fa-f]+)', line)
        if m:
            eq[m.group(1)] = int(m.group(2), 16)
    return eq


def lst_symbols(names):
    syms = {}
    for line in open(BUILD['lst'], errors='replace'):
        for m in re.finditer(r'(\S+) ([0-9A-F]{16})  [a-z]', line):
            if m.group(1) in names:
                syms[m.group(1)] = int(m.group(2), 16)
    return syms


# --- ScummVM's decoders (gfx.cpp), writing into buf[y * pitch + x] ---------------------
class Bits:
    """The LSB-first bit stream every codec reads (FILL_BITS / MAJMIN_FILL_BITS give the same
    order: byte after byte, each from its bit 0)."""

    def __init__(self, data, pos):
        self.d, self.p, self.bits, self.n = data, pos, 0, 0

    def get(self, k):
        while self.n < k:
            self.bits |= self.d[self.p] << self.n
            self.p += 1
            self.n += 8
        v = self.bits & ((1 << k) - 1)
        self.bits >>= k
        self.n -= k
        return v


def basic(buf, pitch, data, pos, h, shift, vert, trns):
    color = data[pos]
    bs = Bits(data, pos + 1)
    inc = -1
    coords = ([(x, y) for x in range(8) for y in range(h)] if vert else
              [(x, y) for y in range(h) for x in range(8)])
    for x, y in coords:
        if trns is None or color != trns:
            buf[y * pitch + x] = color
        if not bs.get(1):
            pass
        elif not bs.get(1):
            color = bs.get(shift)
            inc = -1
        elif not bs.get(1):
            color = (color + inc) & 0xFF
        else:
            inc = -inc
            color = (color + inc) & 0xFF


def majmin(buf, pitch, data, pos, h, shift, trns):
    color = data[pos]
    bs = Bits(data, pos + 1)
    repeat, count = False, 0
    for y in range(h):
        for x in range(8):
            if trns is None or color != trns:
                buf[y * pitch + x] = color
            if not repeat:
                if bs.get(1):
                    if bs.get(1):
                        diff = (bs.get(3) - 4) & 0xFF
                        if diff:
                            color = (color + diff) & 0xFF
                        else:
                            repeat = True
                            count = bs.get(8) - 1
                    else:
                        color = bs.get(shift)
            else:
                count -= 1
                if count == 0:
                    repeat = False


def raw(buf, pitch, data, pos, h):
    for y in range(h):
        for x in range(8):
            buf[y * pitch + x] = data[pos + y * 8 + x]


def reference(buf, pitch, data, pos, h, trns):
    """decompressBitmap: the codec byte at data[pos]; returns the GQ_STRIP header."""
    code = data[pos]
    shift = code % 10
    if 14 <= code <= 18 or 24 <= code <= 28 or 34 <= code <= 38 or 44 <= code <= 48:
        vert = code < 20 or 34 <= code <= 38
        tr = 34 <= code
        basic(buf, pitch, data, pos + 1, h, shift, vert, trns if tr else None)
        return shift | (0x100 if vert else 0) | (0x200 if tr else 0)
    if 64 <= code <= 68 or 104 <= code <= 108 or 84 <= code <= 88 or 124 <= code <= 128:
        tr = 84 <= code <= 88 or 124 <= code
        majmin(buf, pitch, data, pos + 1, h, shift, trns if tr else None)
        return shift | 0x400 | (0x200 if tr else 0)
    if code == 1:
        raw(buf, pitch, data, pos + 1, h)
        return 8 | 0x800
    raise SystemExit(f'codec {code}: not a v5 codec this port decodes')


# --- the game's images ---------------------------------------------------------------
def blocks(b, off, end):
    while off + 8 <= end:
        tag = bytes(b[off:off + 4])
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


def images(data, rooms_wanted):
    """(room, what, SMAP offset, strips, height, TRNS) for every room image and object state"""
    assert data[0:4] == b'LECF'
    n = data[16]
    room_of = {struct.unpack_from('<I', data, 18 + 5 * i)[0]: data[17 + 5 * i] for i in range(n)}
    for ro, room in sorted(room_of.items(), key=lambda kv: kv[1]):
        if rooms_wanted and room not in rooms_wanted:
            continue
        rs = struct.unpack_from('>I', data, ro + 4)[0]
        w = h = 0
        trns = 255
        for co, cs, ct in blocks(data, ro + 8, ro + rs):
            if ct == b'RMHD':
                w, h = struct.unpack_from('<HH', data, co + 8)
            elif ct == b'TRNS':
                trns = data[co + 8]
        for co, cs, ct in blocks(data, ro + 8, ro + rs):
            if ct == b'RMIM':
                im = child(data, co, cs, b'IM00')
                sm = child(data, im[0], im[1], b'SMAP')
                yield room, 'room', sm[0], w // 8, h, trns
            elif ct == b'OBIM':
                hd = child(data, co, cs, b'IMHD')
                ow, oh = struct.unpack_from('<HH', data, hd[0] + 8 + 12)
                obj = struct.unpack_from('<H', data, hd[0] + 8)[0]
                for io, isz, it in blocks(data, co + 8, co + cs):
                    if it[:2] == b'IM' and it != b'IMHD':
                        sm = child(data, io, isz, b'SMAP')
                        if sm and ow and oh:
                            yield room, f'object {obj} {it.decode()}', sm[0], ow // 8, oh, trns


def main():
    args = sys.argv[1:]
    every, rooms = 1, set()
    if '--every' in args:
        i = args.index('--every')
        every = int(args[i + 1])
        del args[i:i + 2]
    if '--rooms' in args:
        i = args.index('--rooms')
        rooms = {int(x) for x in args[i + 1].split(',')}
        del args[i:i + 2]
    shift = 0
    if '--shift' in args:                                # the image S bytes further on, as in
        i = args.index('--shift')                        # a cache block (session 8)
        shift = int(args[i + 1])
        del args[i:i + 2]
    build_args(args)
    sys.path.insert(0, HERE)
    import localcfg
    game_dir = args[0] if args else localcfg.get('FOA_DIR')
    data = game_data(game_dir)

    eq = map_inc()
    if not eq.get('GPU_V5'):
        raise SystemExit('gpu_strip_check: the server is not a GPU_V5 build (build FOA first)')
    code, sy = server_code()                             # as dsp_check.py slices the DSP's
    dram = bytearray(0x200000)
    gpu = Gpu(dram, code, b'', sy['GpuServer'])
    tail_cell, head_cell, ring = eq['GQ_TAIL'], eq['GQ_HEAD'], eq['GQ_RING']
    gpu.run_until(sy['gq_pause'], limit=10_000)         # the server's start: idle

    pitch = 1280
    dst = 0x100000
    seq = 0
    n_strips = n_checked = 0
    steps0 = gpu.steps
    last_trns = None
    for room, what, smap, nstrips, h, trns in images(data, rooms):
        if trns != last_trns:                            # GQ_TABLES: the room's TRNS
            c = ring + (seq & (eq['GQ_N'] - 1)) * 32
            dram[c:c + 8] = struct.pack('>II', eq['GQ_TABLES'], trns)
            seq += 1
            dram[head_cell:head_cell + 4] = struct.pack('>I', seq & 0xFFFF)
            serve(gpu, dram, tail_cell, seq, 10_000)
            last_trns = trns
        base = smap & ~3                                 # the image in the window, its
        gpu.rom = bytes(shift) + data[base:base + 0x100000]   # alignment kept (+ --shift)
        for k in range(nstrips):
            n_strips += 1
            if (n_strips - 1) % every:
                continue
            off = struct.unpack_from('<I', data, smap + 8 + 4 * k)[0]
            pos = smap + off
            for y in range(h):                           # the pattern, then the reference
                dram[dst + y * pitch:dst + y * pitch + 8] = bytes((x * 37 + y * 11 + 5) & 0xFF
                                                                  for x in range(8))
            ref = bytearray(dram[dst:dst + h * pitch])
            hdr = reference(ref, pitch, data, pos, h, trns)
            c = ring + (seq & (eq['GQ_N'] - 1)) * 32
            dram[c:c + 32] = struct.pack('>8I', eq['GQ_STRIP'], WINDOW + pos + 1 - base + shift, hdr, dst,
                                         pitch, h, 0, 0)
            seq += 1
            dram[head_cell:head_cell + 4] = struct.pack('>I', seq & 0xFFFF)
            serve(gpu, dram, tail_cell, seq, 400_000)
            got = dram[dst:dst + h * pitch]
            if got != ref:
                for y in range(h):
                    a = got[y * pitch:y * pitch + 8]
                    b = ref[y * pitch:y * pitch + 8]
                    if a != b:
                        print(f'room {room} {what} strip {k} (codec {data[pos]}, hdr ${hdr:03X}, '
                              f'TRNS {trns}): row {y}: GPU {a.hex()} ScummVM {b.hex()}')
                        break
                sys.exit(1)
            n_checked += 1
    print(f'gpu_strip_check: {n_checked} of {n_strips} strips equal to ScummVM\'s '
          f'({(gpu.steps - steps0) / max(n_checked, 1):,.0f} GPU instructions a strip)')


if __name__ == '__main__':
    main()

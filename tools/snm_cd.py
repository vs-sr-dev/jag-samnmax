#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Sam & Max's data track (track 3 of the game's .jcd) and its extent table.

    python tools/snm_cd.py [GAME_DIR] [--out DIR]       -> DIR/track3.bin, DIR/cdtab.bin
                                                           (default build/snm/cd)

The files (tools/cdtrack.py's numbers, the engine's GameImage file numbers): 0 SAMNMAX.000,
1 SAMNMAX.001, both decrypted; 2 the saves for the hardware's test runs (--saves DIR, default
build/snm/cd_saves if it exists: DIR/sNN.sav, our format, at NN * 256 KB; the ROM's
JMI_LOADSAVE=NN loads one at JMI_LOADAT).  The extents: the whole index; the data file's LECF header and
LOFF (readRoomsOffsets: 8 + the LOFF block); every global resource ScummVM loads (tools/
v6jag.py all_resources: rooms, scripts, sounds, costumes, charsets; the block whole, header
included, as loadResource reads it).  Every extent is read back through the drive's rule
(cdtrack.gd_read) and compared.  scumm_pc --cd DIR plays the drive over these files.

THE VOICES (session 10): tools/snm_voices.py's voices.bin as a cdtrack STREAM after the
extents, and after the extent table in cdtab.bin (so in the boot image, CDTAB, and in the PC's
simulated drive): 'VREG', BE32 the piece size, the pieces' marker base, the number of runs,
0, then per run BE32 k0, count, pos0 (cdtrack.add_stream); then soutab.bin as it is.
JMI_VOICES (or --voices) says which: none (the default: no VREG, no table, no voices), all
(98 MB: an SD write of ~7 minutes), or a file of VCTL offsets, one a line (a development disc:
the pieces those entries need).
The game's bytes: build/ only, never committed.
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import localcfg  # noqa: E402
import cdtrack  # noqa: E402
import v6jag  # noqa: E402


def main():
    a = sys.argv[1:]
    out = os.path.join(os.path.dirname(HERE), 'build', 'snm', 'cd')
    if '--out' in a:
        i = a.index('--out')
        out = a[i + 1]
        del a[i:i + 2]
    saves = os.path.join(os.path.dirname(HERE), 'build', 'snm', 'cd_saves')
    if '--saves' in a:
        i = a.index('--saves')
        saves = a[i + 1]
        del a[i:i + 2]
    voices = os.environ.get('JMI_VOICES', 'none')
    if '--voices' in a:
        i = a.index('--voices')
        voices = a[i + 1]
        del a[i:i + 2]
    gdir = a[0] if a else localcfg.get('SNM_DIR')
    g = v6jag.Game(gdir)
    files = {0: g.idx, 1: g.dat}
    loff = struct.unpack('>I', g.dat[12:16])[0]
    ext = [(0, 0, len(g.idx)), (1, 0, 8 + loff)]
    kinds = {}
    for typ, i, room, off, tag, size in g.all_resources():
        ext.append((1, off, size))
        kinds[typ] = kinds.get(typ, 0) + 1
    if os.path.isdir(saves):
        blob = bytearray()
        for name in sorted(os.listdir(saves)):
            if not (len(name) == 7 and name[0] == 's' and name[1:3].isdigit() and name.endswith('.sav')):
                continue
            d = open(os.path.join(saves, name), 'rb').read()
            off = int(name[1:3]) << 18
            if len(d) > 1 << 18:
                raise SystemExit(f'snm_cd: {name} over 256 KB')
            blob += bytes(off + len(d) - len(blob)) if len(blob) < off + len(d) else b''
            blob[off:off + len(d)] = d
            ext.append((2, off, len(d)))
            kinds['SAVE'] = kinds.get('SAVE', 0) + 1
        files[2] = bytes(blob)
    flobs = flob_extents(g)
    packs = obcd_packs(g)
    files[3] = Sparse({**flobs, **packs})
    for off, data in list(flobs.items()) + list(packs.items()):
        ext.append((3, off, len(data)))
    kinds['FLOB'] = len(flobs)
    kinds['OBCD PACK'] = len(packs)
    track, tab, entries = cdtrack.build(files, ext)
    vnote = ''
    if voices != 'none':
        vdir = os.path.join(os.path.dirname(HERE), 'build', 'snm', 'voices')
        if not os.path.exists(os.path.join(vdir, 'voices.bin')):     # a first build: made once
            import subprocess
            if subprocess.call([sys.executable, os.path.join(HERE, 'snm_voices.py'), gdir,
                                '--out', vdir]):
                raise SystemExit('snm_cd: tools/snm_voices.py failed')
        track, tab, vnote = add_voices(track, tab, entries, voices)
    for k, (f, o, s, pos) in enumerate(entries):
        data, over = cdtrack.gd_read(track, pos, cdtrack.MARKER_BASE + k, s)
        if data != files[f][o:o + s] or over > 31:
            raise SystemExit(f'snm_cd: extent {k} ({f}, {o:#x}) read back wrong (over {over})')
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, 'track3.bin'), 'wb').write(track)
    open(os.path.join(out, 'cdtab.bin'), 'wb').write(tab)
    print(f'snm_cd: {len(entries)} extents ({", ".join(f"{v} {k.lower()}s" for k, v in kinds.items())}, '
          f'index, LOFF), track 3 {len(track):,} bytes ({(len(track) + 2351) // 2352} frames), '
          f'table {len(tab):,} bytes; every extent read back through the drive\'s rule{vnote} -> {out}')


# The rooms the scripts' loadFlObject take objects from (session 11: descumm -6 over all 1804
# scripts, SCRP LSCR ENCD EXCD VERB; the objects are sometimes variables, the rooms never).
FLOB_ROOMS = (19, 31, 67, 69, 80, 81, 82, 83, 93, 94)


def flob_extents(g):
    """File 3: every object of FLOB_ROOMS as the engine's rtFlObject copy (csrc/scumm/world.c
    flob_bind): 'FLOB', BE32 8 + the OBCD's size + the OBIM's, the OBCD block, the OBIM block,
    at the offset (object << 15) + room.  loadFlObject reads it whole instead of the room
    (room 94, 65 KB, at every room change: session 11's out-of-memory)."""
    out = {}
    for room in FLOB_ROOMS:
        o = g.loff[room]
        d = g.dat
        if d[o:o + 4] != b'ROOM':
            raise SystemExit(f'snm_cd: room {room} is not a ROOM block')
        end = o + struct.unpack('>I', d[o + 4:o + 8])[0]
        cds, ims = {}, {}
        for t, p, n in v6jag.blocks(d, o + 8, end):
            sub = 'CDHD' if t == 'OBCD' else 'IMHD' if t == 'OBIM' else None
            if not sub:
                continue
            for t2, p2, n2 in v6jag.blocks(d, p + 8, p + n):
                if t2 == sub:
                    obj = struct.unpack('<H', d[p2 + 8:p2 + 10])[0]
                    (cds if t == 'OBCD' else ims).setdefault(obj, d[p:p + n])
                    break
        for obj, cd in cds.items():
            im = ims.get(obj)
            if im is None:
                raise SystemExit(f'snm_cd: object {obj} of room {room} has no OBIM')
            size = 8 + len(cd) + len(im)
            if size + room > 1 << 15 or (obj << 15) + room >= OBCD_PACK_KEY:
                raise SystemExit(f'snm_cd: object {obj} of room {room}: {size} bytes')
            out[(obj << 15) + room] = b'FLOB' + struct.pack('>I', size) + cd + im
    return out


# Each room's object code (its OBCD blocks, in order) at OBCD_PACK_KEY + (room << 13) of file 3
# (8 KB apart: extents may not overlap; the largest is ~5 KB; the FLOBs' keys stay below): an
# object of another room picked up (o6_pickupObject) is copied from it, not from the whole room
# (session 12: the dinosaur's tooth of room 59 picked up in room 58, 63 + 75 KB at once, ran the
# cache out of memory on the hardware).  csrc/scumm/scumm.h OBCD_PACK_KEY.
OBCD_PACK_KEY = 0xF0000000


def obcd_packs(g):
    out = {}
    for room, o in sorted(g.loff.items()):
        d = g.dat
        if d[o:o + 4] != b'ROOM':
            continue
        end = o + struct.unpack('>I', d[o + 4:o + 8])[0]
        pack = b''.join(d[p:p + n] for t, p, n in v6jag.blocks(d, o + 8, end) if t == 'OBCD')
        if len(pack) > 1 << 13:
            raise SystemExit(f'snm_cd: room {room}: its OBCDs are {len(pack)} bytes')
        if pack:
            out[OBCD_PACK_KEY + (room << 13)] = pack
    return out


class Sparse:
    """A file of extents at far-apart offsets (file 3): only the slices that are extents."""
    def __init__(self, parts):
        self.parts = parts

    def __getitem__(self, s):
        data = self.parts.get(s.start, b'')
        return data[:s.stop - s.start]


def add_voices(track, tab, entries, voices):
    """voices.bin's pieces (all, or those the VCTL offsets in the file `voices` need) after the
    extents; VREG and soutab.bin after the table.  Returns (track, tab, a note)."""
    vdir = os.path.join(os.path.dirname(HERE), 'build', 'snm', 'voices')
    vbin = open(os.path.join(vdir, 'voices.bin'), 'rb').read()
    stab = open(os.path.join(vdir, 'soutab.bin'), 'rb').read()
    C = cdtrack.STREAM_CHUNK
    npieces = (len(vbin) + C - 1) // C
    if voices == 'all':
        runs = [(0, npieces)]
    else:
        # the places of the entries (csrc/cd/soutab.c's rule: block offset + the M before)
        assert stab[:4] == b'SOUT'
        cnt, every, up, down = struct.unpack('>IIII', stab[4:20])
        nb = (cnt + every - 1) // every
        ents = stab[20 + 4 * nb:]
        place, pos = {}, 0
        for i in range(cnt):
            off = struct.unpack('>I', ents[7 * i:7 * i + 4])[0]
            n = int.from_bytes(ents[7 * i + 4:7 * i + 7], 'big')
            m = (n * up + down - 1) // down
            place[off] = (pos, m)
            pos += m
        assert pos == len(vbin), 'soutab.bin and voices.bin from different runs'
        want = set()
        for ln in open(voices):
            if ln.strip():
                p, m = place[int(ln.split()[0])]
                want.update(range(p // C, (p + m - 1) // C + 1))
        runs = []
        for k in sorted(want):
            if runs and runs[-1][0] + runs[-1][1] == k:
                runs[-1] = (runs[-1][0], runs[-1][1] + 1)
            else:
                runs.append((k, 1))
    track = bytearray(track)
    vruns, marks = cdtrack.add_stream(track, vbin, runs)
    cdtrack.check_markers(track, entries, marks)
    for k0, cnt, pos0 in vruns:                 # read back: each run's ends, every 50th
        for k in sorted({k0, k0 + cnt - 1} | set(range(k0, k0 + cnt, 50))):
            size = min(C, len(vbin) - k * C)
            data, over = cdtrack.gd_read(track, pos0 + (k - k0) * (64 + C),
                                         cdtrack.STREAM_MARKER + k, size)
            if data != vbin[k * C:k * C + size] or over > 31:
                raise SystemExit(f'snm_cd: voice piece {k} read back wrong (over {over})')
    vreg = b'VREG' + struct.pack('>IIII', C, cdtrack.STREAM_MARKER, len(vruns), 0)
    vreg += b''.join(struct.pack('>III', *r) for r in vruns)
    pieces = sum(c for _k, c in runs)
    return (bytes(track), tab + vreg + stab,
            f'; voices: {pieces} of {npieces} pieces in {len(vruns)} runs ({pieces * C / 1e6:.1f} MB)')


if __name__ == '__main__':
    main()

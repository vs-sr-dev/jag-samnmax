#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The CD title's disc (tools/cart_build.py's twin when cart/cart.json says 'cd').

    python tools/cd_build.py [--out FILE]        default build/jaguarmi.jcd

The boot image, loaded by the GameDrive at CD_LOAD ($4000) in one piece: build/main.bin in
DCODE, build/engine.bin in DBLOB, the extent table (cdtab.bin) in CDTAB, each at the address
tools/memory_map.py decided (padded with zeros between them; a blob that outgrows its region
is a build error).  The data track: tools/snm_cd.py's track3.bin.  The container is the KB's
(JaguarDocs tests/bench/mk_jcd.py, metodi/gamedrive_cd.md 1.1-1.4: a session 0 of silence,
the boot track, the data track, a last track of zeros).
The game's bytes: the .jcd stays in build/ (never committed).
"""
import os
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import memory_map as mm  # noqa: E402
import localcfg  # noqa: E402

FRAME = 2352


def boot_image():
    lay, _ = mm.dram_layout()
    regs = {n: (a, s) for n, a, s in lay}
    base = regs['DCODE'][0]
    img = bytearray()
    for name, rel in (('DCODE', os.path.join('build', 'main.bin')),
                      ('DBLOB', os.path.join('build', 'engine.bin')),
                      ('CDTAB', os.path.join(mm.CD['dir'], 'cdtab.bin'))):
        a, s = regs[name]
        data = open(os.path.join(mm.REPO, rel), 'rb').read()
        if len(data) > s:
            raise SystemExit(f'{rel}: {len(data):,} bytes do not fit {name} ({s:,})')
        img += b'\0' * (a - base - len(img))
        img += data
        print(f'  {name:<6} ${a:06X} {len(data):>9,} bytes <- {rel}')
    return base, bytes(img)


def main():
    if not mm.CD:
        raise SystemExit('cd_build: cart/cart.json is a cartridge (tools/cart_build.py)')
    out = os.path.join(mm.REPO, 'build', 'jaguarmi.jcd')
    if '--out' in sys.argv:
        out = sys.argv[sys.argv.index('--out') + 1]
    sys.path.insert(0, os.path.join(localcfg.get('KB'), 'tests', 'bench'))
    import mk_jcd  # noqa: E402

    base, code = boot_image()
    track = open(os.path.join(mm.REPO, mm.CD['dir'], 'track3.bin'), 'rb').read()
    t3 = track + b'\0' * (-len(track) % FRAME)
    boot = mk_jcd.boot_track(code, base)
    tracks = [(0, b'\0' * (mk_jcd.AUDIO_FRAMES * FRAME), mk_jcd.AUDIO_FRAMES, mk_jcd.AUDIO_FRAMES),
              (1, boot, len(boot) // FRAME, len(boot) // FRAME),
              (1, mk_jcd.rev4(t3), len(t3) // FRAME, len(t3) // FRAME),
              (1, b'\0' * (67 * FRAME), 67, mk_jcd.AUTH_SPAN)]
    img = mk_jcd.make(tracks)
    open(out, 'wb').write(img)
    print(f'cd_build: {os.path.relpath(out, mm.REPO)} ({len(img):,} bytes); boot image '
          f'{len(code):,} bytes at ${base:X} (CRC-32 {zlib.crc32(code):08X}), data track '
          f'{len(track):,} bytes')
    mk_jcd.toc(out)


if __name__ == '__main__':
    main()

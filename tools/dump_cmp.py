#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The Jaguar's pixel dump (JMI_DUMPAT=N: "Ds"/"Db" lines, csrc/jag/jag_gfx.c dump_rows)
against the PC's system screen of the same round (scumm_pc --ppm DIR --ppm-idx: fNNNNN.pgm).

    python tools/dump_cmp.py COM8_TEXT PC_PGM [--png OUT]

COM8_TEXT is the decoded log (the hex of "jaggd.py listen" turned back into text).  Prints the
rows and columns that differ (by 8-pixel strip) and, with --png, writes the two screens and a
map of the differences side by side (palette indices shown as grey levels).
"""
import sys


def jag_rows(path, kind):
    rows = {}
    for ln in open(path, encoding='latin-1'):
        p = ln.split()
        if len(p) == 4 and p[0] == 'D' + kind:
            y, part = int(p[1]), int(p[2])
            rows.setdefault(y, bytearray(320))[part * 40:part * 40 + 40] = bytes.fromhex(p[3])
    return rows


def pgm(path):
    d = open(path, 'rb').read()
    # P5\n320 200\n255\n
    i = 0
    for _ in range(3):
        i = d.index(b'\n', i) + 1
    return d[i:i + 320 * 200]


def main():
    a = sys.argv[1:]
    out = None
    if '--png' in a:
        k = a.index('--png')
        out = a[k + 1]
        del a[k:k + 2]
    jag = jag_rows(a[0], 's')
    pc = pgm(a[1])
    if len(jag) != 200:
        print(f'the dump has {len(jag)} rows of 200')
    bad_rows, strips = [], {}
    for y in range(200):
        r = jag.get(y)
        if r is None:
            continue
        diff = [x for x in range(320) if r[x] != pc[y * 320 + x]]
        if diff:
            bad_rows.append(y)
            for x in diff:
                strips[x // 8] = strips.get(x // 8, 0) + 1
    if not bad_rows:
        print('the system screens are equal')
        return 0
    print(f'{len(bad_rows)} rows differ, {bad_rows[0]}..{bad_rows[-1]}')
    print('pixels by strip (x/8): ' + ', '.join(f'{s}:{n}' for s, n in sorted(strips.items())))
    y = bad_rows[0]
    r = jag[y]
    xs = [x for x in range(320) if r[x] != pc[y * 320 + x]]
    x0 = xs[0]
    print(f'row {y} from x {x0}: Jaguar {r[x0:x0 + 16].hex(" ")}')
    print(f'{"":>{len(str(y)) + 11 + len(str(x0))}}PC     {pc[y * 320 + x0:y * 320 + x0 + 16].hex(" ")}')
    if out:
        from PIL import Image
        img = Image.new('L', (960, 200))
        for yy in range(200):
            r = jag.get(yy, bytearray(320))
            for xx in range(320):
                j, p = r[xx], pc[yy * 320 + xx]
                img.putpixel((xx, yy), j)
                img.putpixel((320 + xx, yy), p)
                img.putpixel((640 + xx, yy), 255 if j != p else 0)
        img.resize((1920, 400)).save(out)
        print('wrote', out)
    return 1


if __name__ == '__main__':
    sys.exit(main())

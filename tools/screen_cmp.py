#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The screen and the palette after each round: the oracle ScummVM's against scumm_pc's.

    python tools/screen_cmp.py ORACLE_OUT PC_OUT [--upto N]

ORACLE_OUT: tools/oracle_scummvm.ps1 -InputFile -Rounds (the oracle build prints "sc ROUND
crc H" when the screen's hash changed after a round and "pal ROUND crc C" when the palette's
CRC32 did).  PC_OUT: scumm_pc --sccrc --palcrc on the same input (its "pal" lines come whenever
the palette was set: consecutive equal values are folded here, on both sides).  With -Acts
(oracle_z) and scumm_pc --zcrc, the z-plane buffer's "z" lines too.  Each kind is
compared as its sequence of (round, value) changes up to round N (default: the oracle's last);
the first difference is printed with its neighbours.  "cur" (the cursor: the oracle build's since
jag-samnmax's session 3, scumm_pc --curcrc) only when both sides have it.  Exit status 1 if any differs.
"""
import re
import sys

LINE = re.compile(r'^(sc|pal|z|cur) (\d+) crc ([0-9a-f]+)\s*$')


def changes(path, upto):
    seq = {'sc': [], 'pal': [], 'z': [], 'cur': []}
    last = {}
    with open(path, encoding='latin-1') as f:
        for ln in f:
            m = LINE.match(ln)
            if not m:
                continue
            kind, rnd, val = m.group(1), int(m.group(2)), m.group(3)
            if upto is not None and rnd > upto:
                continue
            if last.get(kind) == val:
                continue
            last[kind] = val
            seq[kind].append((rnd, val))
    return seq


def main():
    args = sys.argv[1:]
    upto = None
    if '--upto' in args:
        i = args.index('--upto')
        upto = int(args[i + 1])
        del args[i:i + 2]
    if len(args) != 2:
        raise SystemExit(__doc__)
    ora = changes(args[0], upto)
    if upto is None:
        rounds = [r for s in ora.values() for r, _ in s]
        upto = max(rounds) if rounds else 0
    pc = changes(args[1], upto)
    bad = 0
    for kind in ('sc', 'pal', 'z', 'cur'):
        a, b = ora[kind], pc[kind]
        if kind == 'cur' and not (a and b):
            continue
        n = 0
        while n < len(a) and n < len(b) and a[n] == b[n]:
            n += 1
        if n == len(a) == len(b):
            print('%-3s identical: %d changes up to round %d' % (kind, n, upto))
            continue
        bad = 1
        print('%-3s DIFFER after %d equal changes (up to round %d):' % (kind, n, upto))
        print('    ScummVM:  ' + ' '.join('%d:%s' % x for x in a[max(0, n - 2):n + 3]))
        print('    scumm_pc: ' + ' '.join('%d:%s' % x for x in b[max(0, n - 2):n + 3]))
    sys.exit(bad)


if __name__ == '__main__':
    main()

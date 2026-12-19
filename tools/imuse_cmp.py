# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""iMUSE against ScummVM: the "IMUSE cb ..." and "OPL cb reg val" lines of two runs.

    python tools/imuse_cmp.py ORACLE.out OURS.txt [--context N] [--no-timer]

ORACLE.out: the stdout of an oracle run of the oracle build of ScummVM
(tools/scummvm_oracle.patch, oracle_scummvm.ps1 -ScummVM <SCUMMVM_DBG> -Music adlib).
OURS.txt: scumm_pc's, e.g. `scumm_pc GAME --imuse-replay ORACLE.out` (the oracle's calls
replayed at the same timer callbacks: the comparison is then exact, line for line).

Both sides' lines are taken in order, the hex lower-cased; the first difference is shown with
the lines before it.  --no-timer leaves out the "timer" queries (one a frame).
"""
import sys


def lines(path, no_timer):
    out = []
    with open(path, encoding='utf-8', errors='replace') as f:
        for raw in f:
            raw = raw.strip()
            if raw.startswith('OPL '):
                parts = raw.split()
                if len(parts) == 4:
                    out.append('OPL %s %02x %02x' % (parts[1], int(parts[2], 16), int(parts[3], 16)))
            elif raw.startswith('IMUSE '):
                if no_timer and ' timer = ' in raw:
                    continue
                out.append(raw)
    return out


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    ctx = 8
    if '--context' in sys.argv:
        ctx = int(sys.argv[sys.argv.index('--context') + 1])
        args = [a for a in args if a != str(ctx)]
    no_timer = '--no-timer' in sys.argv
    if len(args) != 2:
        print(__doc__)
        return 2
    a = lines(args[0], no_timer)
    b = lines(args[1], no_timer)
    n = min(len(a), len(b))
    for i in range(n):
        if a[i] != b[i]:
            print('first difference at line %d of %d / %d:' % (i + 1, len(a), len(b)))
            for j in range(max(0, i - ctx), i):
                print('    ' + a[j])
            print('  oracle: ' + a[i])
            print('  ours:   ' + b[i])
            for j in range(i + 1, min(n, i + 4)):
                print('  oracle: %-30s ours: %s' % (a[j], b[j]))
            return 1
    if len(a) != len(b):
        print('identical for %d lines; then oracle %d, ours %d lines' % (n, len(a), len(b)))
        longer = a if len(a) > len(b) else b
        print('  next: ' + longer[n])
        return 1
    opl = sum(1 for x in a if x.startswith('OPL '))
    print('identical: %d lines (%d OPL writes, %d iMUSE calls)' % (n, opl, n - opl))
    return 0


if __name__ == '__main__':
    sys.exit(main())

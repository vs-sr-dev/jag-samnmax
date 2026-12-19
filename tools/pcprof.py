#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The sampling profiler's report: where the 68000 spent the time phase.

    python tools/pcprof.py COM8_LOG [--top N] [--file FILE.c] [--func NAME] [--syms DIR]

(--func: that function's buckets with their instructions, from build/engine.lst.  The build's
files must be those of the ROM that made the log: build/ and include/map.inc, or --syms DIR
holding engine.sym, engine.lst, main.lst and map.inc copied from that build.)

A ROM built with JMI_PCPROF=N (kHz) counts, N thousand times a second, the PC TOM's PIT
interrupted, in 16-byte buckets over the code in DRAM (src/main.s IrqHandler, JaguarDocs
T-PIT-01..06), and sends the time phase's buckets to COM8 at its end ("pp" lines,
csrc/jag/jag_main.c pp_dump).  Here each bucket goes to the function that holds it: the C
blob's from build/engine.sym (nm), src/main.s's from build/main.lst (offsets from DCODE);
then the functions by samples, and the source files (csrc/**/*.c, by the functions each
defines).  A sample taken while the mask was up lands where it came down (ViHandler's
re-arming, mostly): those few are the interrupt's own, not the instruction's.
"""
import bisect
import collections
import glob
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


SYMS = None                                     # --syms DIR: a build's files kept aside


def syms_path(folder, name):
    return os.path.join(SYMS, name) if SYMS else os.path.join(REPO, folder, name)


def map_inc():
    eq = {}
    for line in open(syms_path('include', 'map.inc')):
        m = re.match(r'(\w+)\s+EQU\s+\$([0-9A-Fa-f]+)', line)
        if m:
            eq[m.group(1)] = int(m.group(2), 16)
    return eq


def symbols(eq):
    syms = []                                   # (address, name)
    for line in open(syms_path('build', 'engine.sym')):
        p = line.split()
        if len(p) == 3 and p[1] in 'TtWw':
            syms.append((int(p[0], 16), p[2]))
    # src/main.s: the listing's symbol table, 68000 labels as offsets from DCODE
    seen = set()
    for line in open(syms_path('build', 'main.lst'), errors='replace'):
        # 't': a label in the code ('a' is an EQU: WID4 = $1000 once took cd_read's poll loop)
        for m in re.finditer(r'(\S+) ([0-9A-F]{16})  t', line):
            name, v = m.group(1), int(m.group(2), 16)
            if v < eq['DCODE_SIZE'] and not name.startswith('.') and name not in seen:
                seen.add(name)
                syms.append((eq['DCODE'] + v, 'main.s:' + name))
    syms.sort()
    return syms


def files_of_functions():
    out = {}
    for path in glob.glob(os.path.join(REPO, 'csrc', '**', '*.c'), recursive=True):
        rel = os.path.relpath(path, REPO).replace('\\', '/')
        for line in open(path, encoding='utf-8', errors='replace'):
            m = re.match(r'^[A-Za-z_][\w \*]*?\b(\w+)\s*\([^;]*$', line)
            if m and not line.startswith(('return', 'if', 'else', 'while', 'for', 'switch')):
                out.setdefault(m.group(1), rel)
    return out


def main():
    args = sys.argv[1:]
    top = 40
    only = None
    if '--top' in args:
        i = args.index('--top')
        top = int(args[i + 1])
        del args[i:i + 2]
    if '--file' in args:
        i = args.index('--file')
        only = args[i + 1]
        del args[i:i + 2]
    global SYMS
    if '--syms' in args:
        i = args.index('--syms')
        SYMS = args[i + 1]
        del args[i:i + 2]
    func = None
    if '--func' in args:
        i = args.index('--func')
        func = args[i + 1]
        del args[i:i + 2]
    if not args:
        raise SystemExit(__doc__)
    head, buckets = None, {}
    for line in open(args[0], encoding='latin-1', errors='replace'):
        m = re.search(r'\bpp ([0-9a-f]+) ([0-9a-f]+) (\d+) (\d+) (\d+)\s*$', line)
        if m:
            head = [int(m.group(1), 16), int(m.group(2), 16), int(m.group(3)), int(m.group(4)),
                    int(m.group(5))]
            buckets = {}
            continue
        m = re.search(r'\bpp ([0-9a-f]+) (\d+)\s*$', line)
        if m and head:
            buckets[int(m.group(1), 16)] = int(m.group(2))
    if not head:
        raise SystemExit('pcprof: no "pp" lines in the log (a JMI_PCPROF build?)')
    lo, span, out, total, khz = head
    got = sum(buckets.values())
    eq = map_inc()
    syms = symbols(eq)
    addrs = [a for a, _ in syms]
    fn = collections.Counter()
    for off, n in buckets.items():
        a = lo + off
        i = bisect.bisect_right(addrs, a) - 1
        fn[syms[i][1] if i >= 0 else '?'] += n
    files = files_of_functions()
    by_file = collections.Counter()
    for name, n in fn.items():
        if name.startswith('main.s:'):
            by_file['src/main.s'] += n
        elif name.startswith('__'):
            by_file['libgcc'] += n
        else:
            by_file[files.get(name.split('.')[0], '?')] += n
    alls = got + out
    secs = alls / (khz * 1000) if khz else 0
    print(f'pcprof: {alls} samples at {khz} kHz (~{secs:.1f} s), {out} outside the code '
          f'(the handler\'s own), buckets {got} (the ROM said {total})')
    print('\n== by file')
    for f, n in by_file.most_common():
        print(f'  {100 * n / alls:6.2f} %  {n:7d}  {f}')
    print(f'\n== by function (top {top})' + (f', {only} only' if only else ''))
    shown = 0
    for name, n in fn.most_common():
        f = files.get(name.split('.')[0], 'src/main.s' if name.startswith('main.s:') else '')
        if only and only not in f:
            continue
        print(f'  {100 * n / alls:6.2f} %  {n:7d}  {name:40s} {f}')
        shown += 1
        if shown >= top:
            break
    if func:
        func_buckets(func, lo, buckets, syms, alls)


def func_buckets(func, lo, buckets, syms, alls):
    """--func NAME: the function's buckets, hottest first, each with its instructions from
    build/engine.lst (objdump -d of the C blob)."""
    start = [a for a, n in syms if n == func]
    if not start:
        raise SystemExit(f'pcprof: no function {func}')
    start = start[0]
    end = min([a for a, _ in syms if a > start] or [start + 0x10000])
    lst = {}
    for line in open(syms_path('build', 'engine.lst'), errors='replace'):
        m = re.match(r'\s+([0-9a-f]+):\t(.*)$', line)
        if m:
            a = int(m.group(1), 16)
            if start <= a < end:
                lst[a] = m.group(2).split('\t', 1)[-1].strip()
    hot = sorted(((n, lo + off) for off, n in buckets.items() if start <= lo + off < end),
                 reverse=True)
    total = sum(n for n, _ in hot)
    print(f'\n== {func} ${start:x}..${end:x}: {total} samples ({100 * total / alls:.2f} %), '
          f'by 16-byte bucket')
    for n, a in hot:
        print(f'  {100 * n / alls:6.2f} %  {n:6d}  ${a:x}  +{a - start:x}')
        for ia in sorted(x for x in lst if a <= x < a + 16):
            print(f'                 {ia:x}  {lst[ia]}')


if __name__ == '__main__':
    main()

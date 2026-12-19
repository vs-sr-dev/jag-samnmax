#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The resource heap of an oracle run (tools/oracle_scummvm.ps1 -Heap, the oracle build with
tools/scummvm_snm.patch), room by room.

    python tools/heap_report.py build/oracle/TAG.out [...]

The run prints "res+ ROUND type idx size" / "res- ROUND type idx size" for every resource made
and freed, "exp ROUND old new" for every expiry, and after each round "heap ROUND room R alloc
A peak P buf B dyn D rel L pin N [use U lock K]" (see the patch).  For each room visit:
  - the peak of the heap WITHOUT the screens (rtBuffer: fixed buffers on the Jaguar), i.e. what
    the Jaguar's resource cache would have held at that moment under ScummVM's thresholds;
  - the peak of the pinned set (reloadable resources locked or in use) + the dynamic ones: the
    floor of a cache that keeps every lock, as ScummVM does;
  - the peak of the resources in use + the dynamic ones: the floor of a cache that takes the
    scripts' locks as a wish (the entry scripts of rooms 25, 35, 47, 54 lock every costume of
    the room, 400-700 KB, while the game calls itself playable from a 500 KB heap);
  - what was resident at that floor, by type, and the largest items;
  - the loads (CD reads on the Jaguar): count, bytes, and how many were reloads of something
    the expiry had dropped earlier.
"""
import collections
import sys

RELOADABLE = {'Room', 'Script', 'Costume', 'Sound', 'Charset', 'RoomScripts', 'RoomImage',
              'Image'}


def report(path):
    resident = {}            # (type, idx) -> size
    dropped = set()          # reloadable resources the run freed once
    visits = []              # one dict per room visit
    cur = None
    thresholds = None
    last_round = 0

    def new_visit(room, rnd):
        v = dict(room=room, first=rnd, last=rnd, heap=0, heap_at=rnd, floor=0, floor_at=rnd, used=0,
                 floor_set=None, loads=0, load_bytes=0, reloads=0, reload_bytes=0, expiries=0)
        visits.append(v)
        return v

    for line in open(path, encoding='latin1'):
        f = line.split()
        if not f:
            continue
        if f[0] == 'heap' and len(f) >= 2 and f[1] == 'thresholds':
            thresholds = (int(f[2]), int(f[3]))
            continue
        if f[0] in ('res+', 'res-') and len(f) == 5:
            rnd, typ, idx, size = int(f[1]), f[2], int(f[3]), int(f[4])
            key = (typ, idx)
            if f[0] == 'res+':
                resident[key] = size
                if cur is not None and typ in RELOADABLE:
                    cur['loads'] += 1
                    cur['load_bytes'] += size
                    if key in dropped:
                        cur['reloads'] += 1
                        cur['reload_bytes'] += size
            else:
                resident.pop(key, None)
                if typ in RELOADABLE:
                    dropped.add(key)
            continue
        if f[0] == 'exp' and cur is not None:
            cur['expiries'] += 1
            continue
        if f[0] == 'heap' and len(f) in (16, 20):
            rnd = int(f[1])
            vals = dict(zip(f[2::2], map(int, f[3::2])))
            room = vals['room']
            if cur is None or cur['room'] != room:
                cur = new_visit(room, rnd)
            cur['last'] = rnd
            last_round = rnd
            heap = vals['peak'] - vals['buf']
            if heap > cur['heap']:
                cur['heap'], cur['heap_at'] = heap, rnd
            if 'use' in vals:
                cur['used'] = max(cur['used'], vals['use'] + vals['dyn'])
            floor = vals['pin'] + vals['dyn']
            if floor > cur['floor']:
                cur['floor'], cur['floor_at'] = floor, rnd
                cur['floor_set'] = dict(resident)
    print(f'== {path}: {len(visits)} room visits, {last_round + 1} rounds'
          + (f', thresholds {thresholds[0]}/{thresholds[1]}' if thresholds else
             ', ScummVM thresholds 400000/550000'))
    print(' room  rounds        heap(no bufs)  floor(pin+dyn)  in use+dyn  loads   KB  reloads   KB  exp')
    for v in visits:
        print(f" {v['room']:4d}  {v['first']:6d}-{v['last']:<6d}  {v['heap']/1024:9.1f} KB"
              f"  {v['floor']/1024:9.1f} KB  {v['used']/1024:7.1f} KB"
              f"   {v['loads']:5d} {v['load_bytes']/1024:5.0f}"
              f"  {v['reloads']:5d} {v['reload_bytes']/1024:5.0f}  {v['expiries']:3d}")
    worst = max(visits, key=lambda v: v['floor']) if visits else None
    if worst and worst['floor_set']:
        print(f"\nhighest floor: room {worst['room']} at round {worst['floor_at']},"
              f" {worst['floor']/1024:.1f} KB; resident then (all, not only the pinned):")
        by = collections.defaultdict(lambda: [0, 0])
        for (t, i), s in worst['floor_set'].items():
            if t == 'Buffer':
                continue
            by[t][0] += 1
            by[t][1] += s
        for t, (n, s) in sorted(by.items(), key=lambda x: -x[1][1]):
            print(f'   {t:12s} {n:4d} {s/1024:8.1f} KB')
        big = sorted(((s, t, i) for (t, i), s in worst['floor_set'].items() if t != 'Buffer'),
                     reverse=True)[:12]
        print('   largest:', ', '.join(f'{t} {i} {s/1024:.1f}' for s, t, i in big))


if __name__ == '__main__':
    for p in sys.argv[1:]:
        report(p)

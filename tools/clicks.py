#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Shorthand clicks -> an oracle input file (oracle_input, tools/scummvm_oracle.patch).

    python tools/clicks.py OUT "R:x,y" "R:x,yR" "R:k27" ...

R:x,y   the mouse goes to game pixel (x, y) at round R, the left button goes down at R+1 and up
        at R+2; "R:x,yR" with the right button; "R:kN" the key with ASCII N at round R.
"""
import sys

out = []
for a in sys.argv[2:]:
    r, _, what = a.partition(':')
    r = int(r)
    if what.startswith('k'):
        out.append(f'{r} key {int(what[1:])}')
        continue
    btn = 'L'
    if what[-1] in 'RL':
        btn, what = what[-1], what[:-1]
    x, y = (int(v) for v in what.split(','))
    out += [f'{r} move {x} {y}', f'{r + 1} down {btn}', f'{r + 2} up {btn}']
open(sys.argv[1], 'w', newline='\n').write('\n'.join(out) + '\n')
print(sys.argv[1], len(out), 'events')

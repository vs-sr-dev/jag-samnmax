#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""FOA's regression on the PC: every oracle run so far against scumm_pc on the cartridge's image.

    python tools/foa_regress.py [NAMES...] [--game DIR] [--no-px]

scumm_pc (build/pc/scumm_pc.exe: sh tools/build_pc.sh) runs the cartridge's image (cart/,
what build.bat made) with each run's arguments; its output is compared with ScummVM's
(build/oracle/<name>.out):
  - foa_boot, foa_long, foa_click1, foa_cp1, foa_cp5: the opcode trace with writeVar's values
    (trace_cmp.py --vars); the copy protection's runs with the music on, as the oracle had it;
  - foa_ad2: ScummVM's iMUSE calls replayed at their callbacks, every OPL write (imuse_cmp.py);
  - foa_px: ScummVM's 249 screens of the opening, pixel for pixel (shot_cmp.py).
One line per run; the exit status is 1 if any differs.  NAMES picks some of them.
"""
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PC = os.path.join(REPO, 'build', 'pc', 'scumm_pc.exe')
ORA = os.path.join(REPO, 'build', 'oracle')
OUT = os.path.join(REPO, 'build', 'pc', 'regress')
STEPS = '6000'                                   # past every run's end (the longest ~4 500)

TRACE = {
    'foa_boot': ['--soundcard', '0', '--debugmode', '1'],
    'foa_long': ['--soundcard', '0', '--debugmode', '1'],
    'foa_click1': ['--soundcard', '0', '--debugmode', '1',
                   '--input', os.path.join(ORA, 'foa_click1.in')],
    'foa_cp1': ['--copyprot', '1', '--soundcard', '3', '--debugmode', '1'],
    'foa_cp5': ['--copyprot', '1', '--soundcard', '3', '--debugmode', '1',
                '--input', os.path.join(ORA, 'foa_cp5.in')],
}


def tool(name, *args):
    r = subprocess.run([sys.executable, os.path.join(REPO, 'tools', name)] + list(args),
                       capture_output=True, text=True)
    lines = [ln for ln in (r.stdout + r.stderr).splitlines() if ln.strip()]
    return r.returncode, lines


def run_pc(args, out):
    with open(out, 'w') as f:
        r = subprocess.run([PC] + args, stdout=f, stderr=subprocess.STDOUT)
    return r.returncode


def main():
    args = sys.argv[1:]
    game = os.path.join(REPO, 'cart')
    if '--game' in args:
        i = args.index('--game')
        game = args[i + 1]
        del args[i:i + 2]
    px = '--no-px' not in args
    args = [a for a in args if a != '--no-px']
    names = args or (list(TRACE) + ['foa_ad2'] + (['foa_px'] if px else []))
    if not os.path.exists(PC):
        raise SystemExit('foa_regress: no build/pc/scumm_pc.exe (sh tools/build_pc.sh)')
    os.makedirs(OUT, exist_ok=True)
    bad = 0
    for name in names:
        out = os.path.join(OUT, name + '.txt')
        if name in TRACE:
            run_pc([game, STEPS] + TRACE[name], out)
            rc, lines = tool('trace_cmp.py', os.path.join(ORA, name + '.out'), out, '8', '--vars')
            # identical only if ScummVM's whole run was matched
            if rc == 0 and lines and 'ScummVM' in lines[0]:
                n = lines[0].split('identical for ')[1].split(' ')[0]
                full = lines[0].split('ScummVM ')[1].split(',')[0]
                if n != full:
                    rc = 1
                    lines[0] += '  (SHORT: ScummVM ran further)'
        elif name == 'foa_ad2':
            run_pc([game, '--imuse-replay', os.path.join(ORA, 'foa_ad2.out')], out)
            rc, lines = tool('imuse_cmp.py', os.path.join(ORA, 'foa_ad2.out'), out)
        elif name == 'foa_px':
            rc, lines = tool('shot_cmp.py', os.path.join(ORA, 'foa_px.burst'), '--',
                             game, '2400', '--soundcard', '0', '--debugmode', '1')
        else:
            raise SystemExit(f'foa_regress: no run {name}')
        say = (lines[0] if name in TRACE else lines[-1]) if rc == 0 and lines else ''
        print(f'{name:11s} {"OK  " if rc == 0 else "DIFF"} {say}')
        if rc != 0:
            bad += 1
            for ln in lines[:24]:
                print('    ' + ln)
    print(f'foa_regress: {len(names) - bad} of {len(names)} as the oracle')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The game's files -> the cartridge's game image, whichever game the folder holds.

    python tools/game2jag.py [GAME_DIR]      default: SNM_DIR, else FOA_DIR (local.ini / the environment)

Told by the index file, as scumm_pc tells them: 000.LFL Monkey Island 1 (v4, a flat
cartridge: tools/mi2jag.py), ATLANTIS.000 Fate of Atlantis (v5, banked: tools/v5jag.py),
SAMNMAX.000 Sam & Max (v6, a CD title: tools/snm2jag.py).  Each writes cart/cart.json (what
tools/memory_map.py lays out) and cart/rooms_max.txt; the cartridges cart/game.bin, the CD
title build/snm/cd (the data track and its extent table).
"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))


def main():
    game_dir = (sys.argv[1] if len(sys.argv) > 1 else
                os.environ.get('SNM_DIR') or os.environ.get('FOA_DIR'))
    if not game_dir:
        raise SystemExit('game2jag: no game folder (argument, or SNM_DIR in local.ini)')

    def has(name):
        return (os.path.isfile(os.path.join(game_dir, name)) or
                os.path.isfile(os.path.join(game_dir, 'd1', name)))
    if has('000.LFL'):
        tool = 'mi2jag.py'
    elif has('ATLANTIS.000'):
        tool = 'v5jag.py'
    elif has('SAMNMAX.000'):
        tool = 'snm2jag.py'
    else:
        raise SystemExit(f'game2jag: no game this engine knows in {game_dir}')
    sys.exit(subprocess.call([sys.executable, os.path.join(HERE, tool), game_dir]))


if __name__ == '__main__':
    main()

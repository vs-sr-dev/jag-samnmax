#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""The GameDrive bank probe's ROM (JaguarDocs T-GD-08): a ROM built with JMI_BANKTEST=1,
grown to 9 MB, with a marker in the last 16 bytes of each MB of the file: "BANKPROBE", the
MB's number (a byte), then $A5 x 6.  csrc/jag/jag_main.c bank_test reads them through the
six pages and with page 5 set to each bank.

    python tools/bank_rom.py [IN.j64] [OUT.j64]   default build/jaguarmi.j64 -> build/bank9.j64

The markers in the first 6 MB overwrite whatever lies there (game data the probe never
reads); the code and the C blob are in the first MB, far below its end.
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
MB = 0x100000


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(REPO, 'build', 'jaguarmi.j64')
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(REPO, 'build', 'bank9.j64')
    rom = bytearray(open(src, 'rb').read())
    if len(rom) > 9 * MB:
        raise SystemExit(f'{src}: {len(rom)} bytes, more than 9 MB')
    blob_end = 0x12000 + 0x40000                 # ROM_CODE + the C blob's room, well inside MB 0
    rom += b'\xFF' * (9 * MB - len(rom))
    for k in range(9):
        # at the middle of each MB (the probe reads these), and at its last 16 bytes: the
        # first run found the top of page 5 ($DFFFF0) showing something else than any bank
        for at in (k * MB + 0x80000, k * MB + MB - 16):
            assert at > blob_end
            rom[at:at + 16] = b'BANKPROBE' + bytes([k]) + b'\xA5' * 6
    open(dst, 'wb').write(rom)
    print(f'bank_rom: {dst}, {len(rom):,} bytes, markers MB 0-8')


if __name__ == '__main__':
    main()

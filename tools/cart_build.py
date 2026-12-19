#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""Cartridge packer: every blob at the offset tools/memory_map.py decided.

    python tools/cart_build.py [--out FILE]

Concatenating with .incbin would make every data address depend on the size of the assembled
code; here they are fixed by contract, and a blob that outgrows its region is a build error
instead of a silent overwrite.  (JagSkyroads' and JagGOT's.)
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import memory_map as mm
from cart_header import write_boot_header

REPO = mm.REPO
ROM_NAME = 'jaguarmi.j64'


def main():
    if mm.CD:                            # a CD title (tools/snm2jag.py): the disc instead
        import cd_build
        return cd_build.main()
    out = os.path.join(REPO, 'build', ROM_NAME)
    if '--out' in sys.argv:
        out = sys.argv[sys.argv.index('--out') + 1]

    lay, _ = mm.cart_layout()
    cart = bytearray(b'\xFF' * mm.cart_size())
    code_addr = lay[0][1]
    write_boot_header(cart, code_addr)

    for sym, addr, ofs, size, fn in lay:
        if sym == 'ROM_CODE':
            rel = os.path.join('build', 'main.bin')
        elif sym == 'ROM_CBLOB':
            rel = os.path.join('build', 'engine.bin')     # csrc/build_jag.sh
        else:
            rel = os.path.join('cart', fn)
        data = open(os.path.join(REPO, rel), 'rb').read()
        if len(data) > size:
            raise SystemExit(f"{rel}: {len(data):,} bytes do not fit {sym} ({size:,})")
        cart[ofs:ofs + len(data)] = data
        print(f"  {sym:<11} ${addr:06X} {len(data):>9,} bytes <- {rel}")

    # a banked cartridge (tools/v5jag.py): bank n is the ROM file's n-th megabyte
    banks = mm.cart_banks()
    if banks:
        fn, first, count = banks
        data = open(os.path.join(REPO, 'cart', fn), 'rb').read()
        if len(data) != count * mm.BANK:
            raise SystemExit(f"cart/{fn}: {len(data):,} bytes for {count} banks")
        cart[first * mm.BANK:(first + count) * mm.BANK] = data
        print(f"  banks {first}..{first + count - 1}  {len(data):>9,} bytes <- cart/{fn}")

    open(out, 'wb').write(bytes(cart))
    print(f"cart_build: {os.path.relpath(out, REPO)} ({len(cart) >> 20} MB, entry ${code_addr:06X})")


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""A SCUMM v5 game (big headers: Fate of Atlantis) -> the cartridge's game image, banked.

    python tools/v5jag.py GAME_DIR [--out DIR]        default out: cart/

The data does not fit the 6 MB a flat cartridge shows (docs/feasibility.md sec.2), so the
cartridge uses the GameDrive's banks (way B): the 68000 and the GPU see six 1 MB pages
$800000-$DFFFFF; pages 0-3 stay on banks 0-3 (fixed), page 4 shows the bank of the room
being played (GD BIOS ROMSetPage at room entry, csrc/jag/jag_main.c plat_imageBank).

What goes where:
  fixed   cart/game.bin: the index and the data file, rewritten:
          - every ROOM block without its pictures (RMIM, the room's image, and the OBIMs,
            the objects' images): they move to the banks; the rest of the room (its scripts,
            object code, boxes, palette, scale slots) stays, readable from any room;
          - every SOU without the chunks the AdLib never plays (readSoundResource's choice
            with MDT_ADLIB: the best of TOWS / SBL / ADL / MAC; ROL, GMD, AMI, SPK are -1):
            the SOU keeps just that chunk, or nothing (the 4 ROL-only sounds);
          - LOFF and the directories (DSCR, DSOU, DCOS, DCHR) follow the new offsets;
          - a new index block DIMG: per room, the bank of its pictures (0: in its ROOM, as
            the original) and their offset in the bank, read_dir_v5's format.
  banked  cart/banks.bin, bank FIRST_BANK onwards, 1 MB each: per room a block JIMG (BE32
          size) holding the room's RMIM and OBIMs as they were, in order: the engine looks
          for them in it as it would in the ROOM (csrc/scumm/res.c res_roomImages).  No room
          straddles two banks; the last 256 bytes of every bank stay empty ($DFFFxx shows
          Butch's registers whatever bank page 5 maps: JaguarDocs T-GD-08).

Rooms kept whole in the fixed pages (IN_PLACE): those whose pictures are read while another
room is shown.  FOA: room 98, the inventory: setVerbObject(98, obj) takes the verb images
(the inventory icons) from it in every room.  (Room 58's own verb images are set by its local
script and replaced by text in its exit script.)  The engine checks it: a banked room's
pictures asked for while another room is current are an error.

Also writes cart/cart.json (what tools/memory_map.py lays out) and cart/rooms_max.txt.
"""
import json
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)

BANK = 1 << 20
BANK_TAIL = 256                    # left empty at the end of every bank
FIRST_BANK = 4                     # banks 0-3: the fixed pages
FIXED_LIMIT = FIRST_BANK * BANK    # the fixed pages: header, code, C blob, game.bin
BANKS_MAX = 16

GAMES = {
    # index file: (game id, rooms kept whole: why)
    'ATLANTIS.000': ('atlantis', {98: 'the inventory: setVerbObject(98, obj) in every room'}),
}

# The floating objects (o5_resourceRoutines SO_LOAD_OBJECT, loadFlObject(object, room)): an
# object of another room shown in the room in play.  Its OBCD stays in its ROOM (fixed pages,
# read in place); its OBIM is in that room's bank, not the one shown, so a copy of it goes to
# the index's FLIM block (fixed pages).  FOA's every loadFlObject has constant arguments: this
# is the whole list (descumm: grep loadFlObject build/scripts), (room, object).
FLOBJECTS = {
    'atlantis': [(57, 804), (89, 1160), (89, 1159), (90, 1162), (90, 1161), (64, 1387),
                 (56, 786), (56, 787), (56, 788), (56, 789), (56, 790), (56, 791), (56, 792),
                 (88, 1158)],
}

KEEP_SOU = {b'TOWS': 16, b'SBL ': 15, b'ADL ': 10, b'MAC ': 2}   # readSoundResource, MDT_ADLIB


def be32(b, o):
    return struct.unpack_from('>I', b, o)[0]


def blocks(b, off, end):
    while off + 8 <= end:
        tag = bytes(b[off:off + 4])
        size = be32(b, off + 4)
        if size < 8 or off + size > end:
            raise SystemExit(f'bad block {tag!r} at {off:#x}')
        yield off, size, tag
        off += size


def block(tag, payload):
    return tag + struct.pack('>I', 8 + len(payload)) + payload


def sou_kept(b, o, size):
    """The SOUN block at o, rewritten: SOUN > SOU > the chunk readSoundResource picks for the
    AdLib (walked as ScummVM walks it: chunk sizes exclude their header), or an empty SOU."""
    if bytes(b[o + 8:o + 12]) != b'SOU ':
        raise SystemExit(f'SOUN at {o:#x} is not a SOU')
    total = be32(b, o + 12)
    p, pos, best, best_pri = o + 16, 0, None, -1
    while pos < total:
        tag, n = bytes(b[p:p + 4]), be32(b, p + 4) + 8
        pri = KEEP_SOU.get(tag, -1)
        if pri > best_pri:
            best, best_pri = (p, n), pri
        pos += n
        p += n
    chunk = bytes(b[best[0]:best[0] + best[1]]) if best else b''
    sou = b'SOU ' + struct.pack('>I', len(chunk)) + chunk
    return block(b'SOUN', sou)


def convert(game_dir, out_dir):
    idx_name = next((n for n in GAMES if os.path.isfile(os.path.join(game_dir, n))), None)
    if not idx_name:
        raise SystemExit(f'no v5 game in {game_dir} (looked for {", ".join(GAMES)})')
    game_id, in_place = GAMES[idx_name]
    base = idx_name[:-4]
    idx = bytearray(x ^ 0x69 for x in open(os.path.join(game_dir, idx_name), 'rb').read())
    old = bytearray(x ^ 0x69 for x in open(os.path.join(game_dir, base + '.001'), 'rb').read())

    # LECF > LOFF + LFLF*: the old offsets of every ROOM
    assert old[0:4] == b'LECF' and old[8:12] == b'LOFF'
    nrooms = old[16]
    room_of = {}
    for i in range(nrooms):
        room_of[struct.unpack_from('<I', old, 18 + 5 * i)[0]] = old[17 + 5 * i]
    loff_size = be32(old, 12)

    # the new data file: every LFLF child re-emitted; old offset -> new offset per child
    body = bytearray()
    moved = {}                         # old absolute offset of an LFLF child -> new
    new_room_base = {}                 # room -> new offset of its ROOM
    old_room_base = {v: k for k, v in room_of.items()}
    images = {}                        # room -> JIMG block
    pos0 = 8 + loff_size               # LFLFs start after LECF's header and LOFF
    kept_sou = dropped_sou = 0
    for fo, fs, ft in blocks(old, pos0, len(old)):
        if ft != b'LFLF':
            raise SystemExit(f'{ft!r} in LECF')
        lflf = bytearray()
        start = pos0 + len(body)       # the new LFLF's offset
        for co, cs, ct in blocks(old, fo + 8, fo + fs):
            new_at = start + 8 + len(lflf)
            moved[co] = new_at
            if ct == b'ROOM':
                room = room_of[co]
                new_room_base[room] = new_at
                kids, pics = bytearray(), bytearray()
                code = False
                for ro, rs, rt in blocks(old, co + 8, co + cs):
                    code = code or rt in (b'OBCD', b'EXCD', b'ENCD', b'LSCR')
                    if rt in (b'RMIM', b'OBIM') and room not in in_place:
                        # the trace counts the room's code from the ROOM as the original
                        # file has it (csrc/scumm/script.c): the pictures must precede it
                        if code:
                            raise SystemExit(f'room {room}: a picture after the code')
                        pics += old[ro:ro + rs]
                    else:
                        kids += old[ro:ro + rs]
                if pics:
                    images[room] = block(b'JIMG', bytes(pics))
                lflf += block(b'ROOM', bytes(kids))
            elif ct == b'SOUN':
                s = sou_kept(old, co, cs)
                kept_sou += len(s)
                dropped_sou += cs - len(s)
                lflf += s
            else:
                lflf += old[co:co + cs]
        body += block(b'LFLF', bytes(lflf))

    # LOFF with the new ROOM offsets, in the old order
    loff = bytearray(old[16:8 + loff_size])          # the count, then (room, LE32) each
    for i in range(nrooms):
        struct.pack_into('<I', loff, 2 + 5 * i, new_room_base[loff[1 + 5 * i]])
    data = block(b'LECF', block(b'LOFF', bytes(loff)) + bytes(body))
    assert len(block(b'LOFF', bytes(loff))) == loff_size

    # the directories: offsets from the room's ROOM; a resource is an LFLF child, or (FOA's
    # costume 182, used by no script) a point inside one copied whole, which moves with it
    starts = sorted(moved)

    def translate(a):
        if a in moved:
            return moved[a]
        import bisect
        c = starts[bisect.bisect_right(starts, a) - 1]
        if bytes(old[c:c + 4]) in (b'ROOM', b'SOUN') or a >= c + be32(old, c + 4):
            raise SystemExit(f'a directory entry points at {a:#x}, inside a block rewritten')
        print(f'v5jag: note: a directory entry points {a - c} bytes into the '
              f'{bytes(old[c:c + 4]).decode()} at {c:#x}; it moves with it')
        return moved[c] + (a - c)

    def fix_dir(o):
        n = struct.unpack_from('<H', idx, o + 8)[0]
        for i in range(n):
            room = idx[o + 10 + i]
            p = o + 10 + n + 4 * i
            offs = struct.unpack_from('<I', idx, p)[0]
            if room == 0 or room not in old_room_base:
                continue
            a = translate(old_room_base[room] + offs)
            struct.pack_into('<I', idx, p, a - new_room_base[room])

    for o, s, t in blocks(idx, 0, len(idx)):
        if t in (b'DSCR', b'DSOU', b'DCOS', b'DCHR'):
            fix_dir(o)

    # the banks: first fit, largest first, no room across a bank, the tail left empty
    cap = BANK - BANK_TAIL
    bins = []                          # [used, [(room, offset)]]
    place = {}
    for room in sorted(images, key=lambda r: (-len(images[r]), r)):
        n = len(images[room])
        if n > cap:
            raise SystemExit(f'room {room}: its pictures ({n:,} bytes) exceed a bank')
        for k, bn in enumerate(bins):
            if (bn[0] + 3) // 4 * 4 + n <= cap:
                break
        else:
            bins.append([0, []])
            k = len(bins) - 1
        at = (bins[k][0] + 3) // 4 * 4
        bins[k][0] = at + n
        place[room] = (FIRST_BANK + k, at)
    if FIRST_BANK + len(bins) > BANKS_MAX:
        raise SystemExit(f'{len(bins)} banks of pictures: more than the GameDrive has')
    banks = bytearray(b'\xFF' * (BANK * len(bins)))
    for room, (bank, at) in place.items():
        o = (bank - FIRST_BANK) * BANK + at
        banks[o:o + len(images[room])] = images[room]

    # DIMG: read_dir_v5's format over the rooms (LE16 count, a byte each, LE32 each)
    nr = max(list(room_of.values()) + [0]) + 1
    dimg = struct.pack('<H', nr) + bytes(place.get(r, (0, 0))[0] for r in range(nr)) + \
        b''.join(struct.pack('<I', place.get(r, (0, 0))[1]) for r in range(nr))
    idx += block(b'DIMG', dimg)

    # FLIM: the floating objects' OBIMs (FLOBJECTS above): LE16 count, then per object its
    # room (byte), its number (LE16) and its OBIM's offset from the block's data (LE32); then
    # the OBIM blocks, each 4-aligned
    flobs = FLOBJECTS.get(game_id, [])
    if flobs:
        heads, obims = bytearray(struct.pack('<H', len(flobs))), bytearray()
        table_len = 2 + 7 * len(flobs)
        for room, obj in flobs:
            co = old_room_base[room]
            found = None
            for ro, rs, rt in blocks(old, co + 8, co + be32(old, co + 4)):
                if rt != b'OBIM':
                    continue
                imhd = next(o for o, s2, t in blocks(old, ro + 8, ro + rs) if t == b'IMHD')
                if struct.unpack_from('<H', old, imhd + 8)[0] == obj:
                    found = bytes(old[ro:ro + rs])
                    break
            if found is None:
                raise SystemExit(f'FLIM: object {obj} has no OBIM in room {room}')
            obims += bytes(-(table_len + len(obims)) % 4)
            heads += struct.pack('<BHI', room, obj, table_len + len(obims))
            obims += found
        idx += block(b'FLIM', bytes(heads) + bytes(obims))
        print(f'v5jag: FLIM: the pictures of {len(flobs)} floating objects, {len(obims):,} bytes')

    # game.bin: 'V5GM', the file count, (offset, size) per file: the index, the data
    files = [bytes(idx), bytes(data)]
    hdr_len = 8 + 8 * len(files)
    out = bytearray(hdr_len + (-hdr_len % 32))
    table = []
    for f in files:
        table.append((len(out), len(f)))
        out += f
        out += bytes(-len(out) % 32)
    out[0:hdr_len] = b'V5GM' + struct.pack('>I', len(files)) + b''.join(
        struct.pack('>II', o, n) for o, n in table)

    os.makedirs(out_dir, exist_ok=True)
    open(os.path.join(out_dir, 'game.bin'), 'wb').write(out)
    open(os.path.join(out_dir, 'banks.bin'), 'wb').write(banks)

    # the room buffer the largest room needs (tools/memory_map.py, as mi2jag.py)
    sys.path.insert(0, HERE)
    from memory_map import blit_width
    need = 0
    for co, room in room_of.items():
        rmhd = next(o for o, s, t in blocks(old, co + 8, co + be32(old, co + 4)) if t == b'RMHD')
        w, h = struct.unpack_from('<HH', old, rmhd + 8)
        need = max(need, blit_width(w) * max(h, 200))
    open(os.path.join(out_dir, 'rooms_max.txt'), 'w').write(f'{need}\n')
    json.dump({'game': game_id, 'fixed_limit': FIXED_LIMIT,
               'blobs': [['ROM_GAME', 'game.bin']],
               'banks': {'file': 'banks.bin', 'first': FIRST_BANK, 'count': len(bins)}},
              open(os.path.join(out_dir, 'cart.json'), 'w'), indent=1)

    pics = sum(len(v) for v in images.values())
    print(f'v5jag: {game_id}: game.bin {len(out):,} bytes (data {len(old):,} -> {len(data):,}: '
          f'pictures -{pics:,}, sounds -{dropped_sou:,}); {len(images)} rooms\' pictures in '
          f'{len(bins)} banks ({", ".join(f"{b[0]:,}" for b in bins)}); in place: '
          f'{", ".join(str(r) for r in sorted(in_place))}')


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    out = os.path.join(REPO, 'cart')
    if '--out' in sys.argv:
        out = sys.argv[sys.argv.index('--out') + 1]
    convert(sys.argv[1], out)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan.  See LICENSE.
"""A data track of a .jcd and its extent table: the game-independent half of the CD layer.

The engine asks for a byte range of one of the game's files by its place in that file (file,
offset), as it would read the file itself; the disc holds each loadable range (an EXTENT: a
resource block, the index, a header) behind its own marker, and the table maps (file, offset)
to where it is on the track:

    track data:  for each extent, in table order:
                 16 x the marker (a BE long, MARKER_BASE + the extent's number), the bytes,
                 zeros to a multiple of 4
    cdtab.bin:   'CDTB', BE16 version 1, BE16 count, then per extent (sorted by file, offset)
                 16 bytes: file (byte), 3 zero bytes, BE32 offset, BE32 size, BE32 pos (the
                 first marker long's offset in the track's data)

The GameDrive's reads (JaguarDocs metodi/gamedrive_cd.md 1.4): CD_initm once, then CD_read at
the frame pos // 2352 of the track with the marker: the drive delivers 512 bytes of zeros, then
the data from the 512-byte block holding that frame, and the GPU handler skips everything up
to 16 consecutive marker longs.  The marker values are unique (no other extent's marker can
match) and far from what the data hold (no 64-byte run of $CDxxxxxx is expected; checked
here).  csrc/cd/cdtab.c reads the table; csrc/pc/cd_sim.c plays the drive on the PC.
"""
import struct

MARKER_BASE = 0xCD000000
# A STREAM (Sam & Max's voices, session 10): a long file read piece by piece while it plays.
# Its pieces of STREAM_CHUNK bytes are numbered k from the file's start; the disc holds some
# runs of them (all, or the ones a development disc wants), each piece behind 16 x
# (STREAM_MARKER + k), the next piece right after: piece k of a run starting at pos0 with piece
# k0 is at pos0 + (k - k0) * (64 + STREAM_CHUNK).  No table entry per piece (6 000 of them).
STREAM_CHUNK = 16384
STREAM_MARKER = 0xCD800000
FRAME = 2352
VERSION = 1


def build(files, extents):
    """files: {file number: bytes}; extents: [(file, offset, size)] (overlaps refused,
    duplicates merged).  Returns (track data, cdtab bytes, entries [(file, off, size, pos)])."""
    ext = sorted(set(extents))
    for (f0, o0, s0), (f1, o1, s1) in zip(ext, ext[1:]):
        if f0 == f1 and o1 < o0 + s0:
            raise SystemExit(f'cdtrack: extents overlap: file {f0} {o0:#x}+{s0:#x} and {o1:#x}')
    if len(ext) > 0xFFFF:
        raise SystemExit('cdtrack: too many extents')
    track = bytearray()
    entries = []
    for i, (f, o, s) in enumerate(ext):
        data = files[f][o:o + s]
        if len(data) != s:
            raise SystemExit(f'cdtrack: file {f} {o:#x}+{s:#x} past its end')
        m = MARKER_BASE + i
        pos = len(track)
        track += struct.pack('>I', m) * 16 + data + b'\0' * (-s % 4)
        entries.append((f, o, s, pos))
    check_markers(track, entries)
    tab = b'CDTB' + struct.pack('>HH', VERSION, len(entries))
    for f, o, s, pos in entries:
        tab += struct.pack('>B3xIII', f, o, s, pos)
    return bytes(track), tab, entries


def add_stream(track, data, runs):
    """Appends the runs [(k0, count)] of data's pieces to track (a bytearray); returns
    [(k0, count, pos0)] and the markers [(pos, 16, value)] for check_markers."""
    out, marks = [], []
    for k0, cnt in runs:
        pos0 = len(track)
        assert pos0 % 4 == 0
        for k in range(k0, k0 + cnt):
            d = data[k * STREAM_CHUNK:(k + 1) * STREAM_CHUNK]
            if not d:
                raise SystemExit(f'cdtrack: stream piece {k} past the end')
            marks.append((len(track), 16, STREAM_MARKER + k))
            track += struct.pack('>I', STREAM_MARKER + k) * 16 + d + bytes(-len(d) % 4)
        out.append((k0, cnt, pos0))
    return out, marks


def check_markers(track, entries, extra=()):
    """The runs of 16 or more equal longs $CDxxxxxx are exactly the markers: 16 long each, at
    each extent's pos, with its value (so no extent's marker is found anywhere else)."""
    n = len(track) // 4
    longs = struct.unpack(f'>{n}I', track[:4 * n])
    runs = []
    i = 0
    while i < n:
        j = i
        while j + 1 < n and longs[j + 1] == longs[i]:
            j += 1
        if j - i + 1 >= 16 and (longs[i] & 0xFF000000) == MARKER_BASE:
            runs.append((4 * i, j - i + 1, longs[i]))
        i = j + 1
    want = [(pos, 16, MARKER_BASE + k) for k, (f, o, s, pos) in enumerate(entries)] + list(extra)
    if runs != want:
        bad = [r for r in runs if r not in want][:3]
        raise SystemExit(f'cdtrack: marker runs differ from the extents: {bad}')


def read_table(tab):
    if tab[:4] != b'CDTB':
        raise SystemExit('cdtab: not a CDTB table')
    ver, n = struct.unpack('>HH', tab[4:8])
    return [struct.unpack('>B3xIII', tab[8 + 16 * i:24 + 16 * i]) for i in range(n)]


def gd_read(track, pos, marker, size):
    """What CD_read with the marker delivers into the buffer, as the KB measured the drive:
    (the data, the bytes written past size).  For checks on the PC (csrc/pc/cd_sim.c does
    the same for the engine)."""
    frame = pos // FRAME
    start = frame * FRAME // 512 * 512
    stream = b'\0' * 512 + track[start:pos + 64 + size + 64]
    k, run = 0, 0
    while k + 4 <= len(stream):
        v = struct.unpack('>I', stream[k:k + 4])[0]
        k += 4
        run = run + 1 if v == marker else 0
        if run == 16:
            break
    else:
        raise SystemExit('gd_read: marker not found')
    out = bytearray()
    while k < len(stream):
        out += stream[k:k + 4]
        k += 4
        if k % 32 == 0 and len(out) >= size:
            break
    return bytes(out[:size]), len(out) - size

# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Samuele Voltan
"""Extract the files of a LucasArts "LFG!" installer volume set (the floppy release of
Indiana Jones and the Fate of Atlantis: PCVIQA_A.ND4 .. PCVIQA_F.ND4).

Layout, as read from the volumes:
  volume   = "LFG!" u32le(size of the rest) payload
  payload of all volumes concatenated =
    archive name (14 bytes), u16le disk count, u32le total unpacked size,
    then per file: "FILE" u32le(chunk size) name (14 bytes) u32le unpacked size,
                   u16le u16le u16le (unknown: 2, 1, 0), PKWARE DCL "implode" stream
The DCL stream is decoded with the algorithm of zlib's contrib/blast (Mark Adler).

usage: lfg_extract.py OUTDIR VOLUME [VOLUME...]     (volumes in disk order, or one folder)
"""
import os
import struct
import sys

MAXBITS = 13
LITLEN = [11, 124, 8, 7, 28, 7, 188, 13, 76, 4, 10, 8, 12, 10, 12, 10, 8, 23, 8, 9, 7, 6,
          7, 8, 7, 6, 55, 8, 23, 24, 12, 11, 7, 9, 11, 12, 6, 7, 22, 5, 7, 24, 6, 11, 9, 6,
          7, 22, 7, 11, 38, 7, 9, 8, 25, 11, 8, 11, 9, 12, 8, 12, 5, 38, 5, 38, 5, 11, 7, 5,
          6, 21, 6, 10, 53, 8, 7, 24, 10, 27, 44, 253, 253, 253, 252, 252, 252, 13, 12, 45,
          12, 45, 12, 61, 12, 45, 44, 173]
LENLEN = [2, 35, 36, 53, 38, 23]
DISTLEN = [2, 20, 53, 230, 247, 151, 248]
BASE = [3, 2, 4, 5, 6, 7, 8, 9, 10, 12, 16, 24, 40, 72, 136, 264]
EXTRA = [0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8]


def build_table(rep):
    """Compact repeat counts -> lookup table indexed by the next MAXBITS stream bits
    (least significant first); entry = (symbol, length).  Codes are canonical and sent
    inverted, most significant bit first (blast.c decode())."""
    lengths = []
    for r in rep:
        lengths += [r & 15] * ((r >> 4) + 1)
    count = [0] * (MAXBITS + 1)
    for ln in lengths:
        count[ln] += 1
    code, first = 0, [0] * (MAXBITS + 2)
    for ln in range(1, MAXBITS + 1):
        code = (code + count[ln - 1]) << 1 if ln > 1 else 0
        first[ln] = code
    # canonical: symbols of one length take consecutive codes in symbol order
    nxt = first[:]
    table = [None] * (1 << MAXBITS)
    for sym, ln in enumerate(lengths):
        if ln == 0:
            continue
        c = nxt[ln]
        nxt[ln] += 1
        inv = c ^ ((1 << ln) - 1)
        rev = int(format(inv, '0%db' % ln)[::-1], 2)
        for hi in range(1 << (MAXBITS - ln)):
            table[rev | (hi << ln)] = (sym, ln)
    return table


LIT_T, LEN_T, DIST_T = build_table(LITLEN), build_table(LENLEN), build_table(DISTLEN)


def explode(data, pos, outsize):
    """Decode one DCL stream starting at byte pos; returns (bytes, end byte position)."""
    lit, dictbits = data[pos], data[pos + 1]
    if lit > 1 or dictbits not in (4, 5, 6):
        raise ValueError('bad DCL header %02x %02x at %d' % (lit, dictbits, pos))
    bp = (pos + 2) * 8
    out = bytearray()
    mask13 = (1 << MAXBITS) - 1
    frombytes = int.from_bytes
    while True:
        q = bp >> 3
        w = frombytes(data[q:q + 4], 'little') >> (bp & 7)
        if w & 1:
            sym, ln = LEN_T[(w >> 1) & mask13]
            bp += 1 + ln
            w >>= 1 + ln
            e = EXTRA[sym]
            length = BASE[sym] + (w & ((1 << e) - 1))
            bp += e
            if length == 519:
                break
            q = bp >> 3
            w = frombytes(data[q:q + 4], 'little') >> (bp & 7)
            sym, ln = DIST_T[w & mask13]
            w >>= ln
            sh = 2 if length == 2 else dictbits
            dist = ((sym << sh) | (w & ((1 << sh) - 1))) + 1
            bp += ln + sh
            if dist > len(out):
                raise ValueError('distance %d beyond output %d' % (dist, len(out)))
            start = len(out) - dist
            if dist >= length:
                out += out[start:start + length]
            else:
                for i in range(length):
                    out.append(out[start + i])
        else:
            if lit:
                sym, ln = LIT_T[(w >> 1) & mask13]
                out.append(sym)
                bp += 1 + ln
            else:
                out.append((w >> 1) & 0xFF)
                bp += 9
    if outsize is not None and len(out) != outsize:
        raise ValueError('unpacked %d bytes, header says %d' % (len(out), outsize))
    return bytes(out), (bp + 7) >> 3


def read_volumes(paths):
    payload = bytearray()
    for p in paths:
        with open(p, 'rb') as f:
            v = f.read()
        if v[:4] != b'LFG!':
            raise ValueError('%s: not an LFG volume' % p)
        size = struct.unpack_from('<I', v, 4)[0]
        if size != len(v) - 8:
            raise ValueError('%s: size %d, file holds %d' % (p, size, len(v) - 8))
        payload += v[8:]
    return bytes(payload)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    outdir = sys.argv[1]
    vols = sys.argv[2:]
    if len(vols) == 1 and os.path.isdir(vols[0]):
        d = vols[0]
        vols = sorted(os.path.join(d, n) for n in os.listdir(d) if n.upper().endswith('.ND4'))
    data = read_volumes(vols)
    name = data[0:14].split(b'\0')[0].decode('ascii')
    disks, total = struct.unpack_from('<HI', data, 14)
    print('archive %s: %d disks, %d bytes unpacked' % (name, disks, total))
    os.makedirs(outdir, exist_ok=True)
    pos, done = 20, 0
    while pos + 8 <= len(data) and data[pos:pos + 4] == b'FILE':
        csize = struct.unpack_from('<I', data, pos + 4)[0]
        fname = data[pos + 8:pos + 22].split(b'\0')[0].decode('ascii')
        usize = struct.unpack_from('<I', data, pos + 22)[0]
        u1, u2, u3 = struct.unpack_from('<HHH', data, pos + 26)
        body, end = explode(data, pos + 32, usize)
        with open(os.path.join(outdir, fname), 'wb') as f:
            f.write(body)
        print('  %-14s %9d bytes (chunk %d, stream %d, fields %d %d %d)'
              % (fname, usize, csize, end - pos - 32, u1, u2, u3))
        done += usize
        pos += 8 + csize
    print('unpacked %d of %d bytes; %d payload bytes left' % (done, total, len(data) - pos))


if __name__ == '__main__':
    main()

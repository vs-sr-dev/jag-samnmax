/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * checkhash.h - the hash of the picture checks: the room buffer, the z-planes, the front
 * buffer and the system screen ("bb", "z", "fb", "sc" and "banner" lines), the same on the
 * Jaguar (csrc/jag/jag_gfx.c, the trace phase) and on the PC (scumm_pc --bbcrc ...), which
 * the tools compare (tools/pal_crc.py).  Over the bytes as big-endian 32-bit words,
 * h = rol(h, 5) + w, a last partial word left-aligned: one word in a row differing always
 * shows.  Not CRC32 (session 4): the 68000 spent ~60 cycles a byte on its table, ~2 s a round
 * of the trace phase over ~175 KB; this is ~10.  The trace's own CRC32 stays (ScummVM's
 * lines, tools/trace_crc.py), as do the palette's and the cursor's (small).
 */
#ifndef CHECKHASH_H
#define CHECKHASH_H

#include <stdint.h>

#define CHK_SEED 0x9E3779B9u

static inline uint32_t chk_rol5(uint32_t h)
{
    return (h << 5) | (h >> 27);
}

static inline uint32_t chk_hash(uint32_t h, const uint8_t *p, uint32_t n)
{
    uint32_t w;
#ifdef __m68k__
    if (!((uintptr_t)p & 1)) {               /* the 68000 reads big-endian longs at even ones */
        const uint32_t *q = (const uint32_t *)p;
        uint32_t k = n >> 2;
        for (; k >= 4; k -= 4) {
            h = chk_rol5(h) + q[0];
            h = chk_rol5(h) + q[1];
            h = chk_rol5(h) + q[2];
            h = chk_rol5(h) + q[3];
            q += 4;
        }
        while (k--)
            h = chk_rol5(h) + *q++;
        p = (const uint8_t *)q;
        n &= 3;
    }
#endif
    for (; n >= 4; n -= 4, p += 4) {
        w = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        h = chk_rol5(h) + w;
    }
    if (n) {
        uint32_t i;
        w = 0;
        for (i = 0; i < n; i++)
            w |= (uint32_t)p[i] << (24 - 8 * i);
        h = chk_rol5(h) + w;
    }
    return h;
}

#endif

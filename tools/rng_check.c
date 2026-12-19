/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * rng_check.c - csrc/scumm/rng_jump.h's jump against the xorshift's steps, on the PC: for many
 * seeds and counts (the dissolves' 46 079 and 63 999 included, and past the table).
 *
 *   gcc -O2 -o build/pc/rng_check.exe tools/rng_check.c && build/pc/rng_check.exe
 */
#include <stdio.h>
#include "../csrc/scumm/rng_jump.h"

int main(void)
{
    static const uint32_t counts[] = { 0, 1, 2, 3, 31, 32, 255, 256, 46079, 46080, 63999,
                                       65535, 65536, 131071, 131072, 200000 };
    uint32_t seed = 1234, s;
    unsigned long n = 0, bad = 0;
    unsigned i, c, k;
    for (i = 0; i < 300; i++) {
        seed = rng_step(seed ^ (i * 2654435761u)) | 1;
        for (c = 0; c < sizeof(counts) / sizeof(counts[0]); c++, n++) {
            s = seed;
            for (k = 0; k < counts[c]; k++)
                s = rng_step(s);
            if (rng_advance(seed, counts[c]) != s)
                bad++;
        }
    }
    printf("rng_check: %lu seeds x counts, %lu differ\n", n, bad);
    return bad != 0;
}

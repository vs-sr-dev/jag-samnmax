/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * rng_jump.h - the game's random source (loop.c scumm_random: ScummVM's RandomSource, a
 * xorshift: x ^= x >> 13; x ^= x << 21; x ^= x >> 11) advanced n steps at once.
 *
 * The step is linear over GF(2): x' = M x for a 32 x 32 bit matrix M.  M is kept as its 32
 * columns (the step applied to each single bit), and M^(2^k) by squaring (column i of M^2 is M
 * applied to column i of M).  Advancing n steps applies M^(2^k) for each bit k of n: a few
 * hundred XORs instead of n steps.  Session 5: a pixel dissolve (dissolveEffect(1, 1)) draws
 * 46 079 numbers whose order the Jaguar does not show; only the source's state after them
 * matters to the game.  Checked against the steps by tools/rng_check.c.
 */
#ifndef RNG_JUMP_H
#define RNG_JUMP_H

#include <stdint.h>

#define RNG_JUMP_BITS 17                     /* n < 131 072: a dissolve has 64 000 at most */

static uint32_t rngJump[RNG_JUMP_BITS][32];  /* column i of M^(2^k) */
static int rngJumpReady;

static uint32_t rng_step(uint32_t x)
{
    x ^= x >> 13;
    x ^= x << 21;
    x ^= x >> 11;
    return x;
}

/* M applied to x, M given by its columns */
static uint32_t rng_apply(const uint32_t *col, uint32_t x)
{
    uint32_t r = 0;
    int i;
    for (i = 0; x; i++, x >>= 1)
        if (x & 1)
            r ^= col[i];
    return r;
}

static void rng_jump_init(void)
{
    int k, i;
    for (i = 0; i < 32; i++)
        rngJump[0][i] = rng_step(1UL << i);
    for (k = 1; k < RNG_JUMP_BITS; k++)
        for (i = 0; i < 32; i++)
            rngJump[k][i] = rng_apply(rngJump[k - 1], rngJump[k - 1][i]);
    rngJumpReady = 1;
}

/* x after n steps */
static uint32_t rng_advance(uint32_t x, uint32_t n)
{
    int k;
    if (!rngJumpReady)
        rng_jump_init();
    for (k = 0; n && k < RNG_JUMP_BITS; k++, n >>= 1)
        if (n & 1)
            x = rng_apply(rngJump[k], x);
    for (; n; n--) {                         /* beyond the table: n counts 2^17 steps */
        x = rng_apply(rngJump[RNG_JUMP_BITS - 1], x);
        x = rng_apply(rngJump[RNG_JUMP_BITS - 1], x);
    }
    return x;
}

#endif

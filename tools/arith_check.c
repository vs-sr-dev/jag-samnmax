/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * arith_check.c - csrc/scumm/arith.h's 68000 forms against C's operators, on the PC: the
 * 68000's divu.w (32 / 16 -> remainder:quotient, unchanged on overflow) and mulu.w (16 x 16 ->
 * 32) modelled in C, the same steps as the asm, over the edges and millions of pseudo-random
 * cases.
 *
 *   gcc -O2 -o build/pc/arith_check.exe tools/arith_check.c && build/pc/arith_check.exe
 */
#include <stdio.h>
#include <stdint.h>

static int overflow;

static uint32_t divu_w(uint32_t dn, uint16_t d)       /* the instruction */
{
    uint32_t q = dn / d, r = dn % d;
    if (q > 0xFFFF) {
        overflow = 1;
        return dn;
    }
    return (r << 16) | q;
}

static uint32_t modu(uint32_t a, uint32_t b)          /* ar_modu's 68000 path */
{
    uint32_t t = a >> 16;
    t = divu_w(t, (uint16_t)b);
    t = (t & 0xFFFF0000UL) | (a & 0xFFFF);
    t = divu_w(t, (uint16_t)b);
    return t >> 16;
}

static uint32_t mul32(uint32_t a, uint32_t b)         /* ar_mul32's 68000 path */
{
    const uint16_t al = (uint16_t)a, ah = (uint16_t)(a >> 16);
    const uint16_t bl = (uint16_t)b, bh = (uint16_t)(b >> 16);
    return (uint32_t)al * bl + (((uint32_t)ah * bl + (uint32_t)al * bh) << 16);
}

static uint32_t s = 0x12345678u;
static uint32_t rnd(void)
{
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}

int main(void)
{
    static const uint32_t edges[] = { 0, 1, 2, 0xFFFF, 0x10000, 0x10001, 0x7FFFFFFF, 0x80000000u,
                                      0xFFFFFFFFu, 0xDEADBF03u, 46079, 46080, 12345678 };
    static const uint32_t divs[] = { 1, 2, 3, 7, 255, 256, 320, 46079, 46080, 65534, 65535 };
    unsigned long n = 0, bad = 0;
    unsigned i, j;
    for (i = 0; i < sizeof(edges) / sizeof(edges[0]); i++)
        for (j = 0; j < sizeof(divs) / sizeof(divs[0]); j++, n++)
            if (modu(edges[i], divs[j]) != edges[i] % divs[j])
                bad++;
    for (i = 0; i < 20000000u; i++, n++) {
        uint32_t a = rnd(), b = (rnd() % 65535u) + 1;
        if (modu(a, b) != a % b)
            bad++;
        if (mul32(a, rnd() | 1) != a * (s | 1))
            bad++;
    }
    for (i = 0; i < sizeof(edges) / sizeof(edges[0]); i++)
        for (j = 0; j < sizeof(edges) / sizeof(edges[0]); j++)
            if (mul32(edges[i], edges[j]) != edges[i] * edges[j])
                bad++;
    printf("arith_check: %lu cases, %lu differ, divu.w overflow %s\n", n, bad,
           overflow ? "SEEN (wrong)" : "never");
    return bad || overflow;
}

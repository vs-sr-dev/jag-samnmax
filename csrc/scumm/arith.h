/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * arith.h - 32-bit arithmetic on the 68000, which multiplies 16 x 16 -> 32 (mulu.w, muls.w)
 * and divides 32 / 16 -> 16 (divu.w, divs.w) but has no 32-bit forms: gcc calls libgcc for
 * those, a few hundred cycles each.  Code that runs every tick or every round takes the short
 * form whenever it gives the same result, the C operator otherwise (and always on the PC).
 * (Session 3 wrote them for iMUSE; session 4 shares them with the rest of the engine.)
 */
#ifndef ARITH_H
#define ARITH_H

#include <stdint.h>

static inline uint32_t ar_mulu(uint32_t a, uint32_t b)
{
    if (!((a | b) >> 16))
        return (uint32_t)(uint16_t)a * (uint16_t)b;
    return a * b;
}

static inline uint32_t ar_divu(uint32_t a, uint32_t b)
{
#ifdef __m68k__
    if (b && !(b >> 16) && (a >> 16) < b) {          /* the quotient fits 16 bits */
        __asm__("divu.w %1,%0" : "+d"(a) : "d"((uint16_t)b));
        return a & 0xFFFF;
    }
#endif
    return a / b;
}

/* a * b, the low 32 bits (unsigned wrap-around), from three mulu.w (libgcc's __mulsi3 costs
 * the 68000 ~100 cycles more) */
static inline uint32_t ar_mul32(uint32_t a, uint32_t b)
{
#ifdef __m68k__
    const uint16_t al = (uint16_t)a, ah = (uint16_t)(a >> 16);
    const uint16_t bl = (uint16_t)b, bh = (uint16_t)(b >> 16);
    return (uint32_t)al * bl + (((uint32_t)ah * bl + (uint32_t)al * bh) << 16);
#else
    return a * b;
#endif
}

/* a % b for a divisor of 16 bits: two divu.w, the high word then the remainder with the low
 * word (each quotient fits 16 bits: the dividend's high word is below b); libgcc otherwise.
 * (Session 5: dissolveEffect(1, 1) draws 46 080 random numbers, 12 s on the 68000 with the
 * libgcc calls; checked against % in C by tools/arith_check.c) */
static inline uint32_t ar_modu(uint32_t a, uint32_t b)
{
#ifdef __m68k__
    if (b && !(b >> 16)) {
        uint32_t t = a >> 16;
        __asm__("divu.w %1,%0" : "+d"(t) : "d"((uint16_t)b));
        t = (t & 0xFFFF0000UL) | (a & 0xFFFF);        /* remainder:low word */
        __asm__("divu.w %1,%0" : "+d"(t) : "d"((uint16_t)b));
        return t >> 16;
    }
#endif
    return a % b;
}

static inline int32_t ar_muls(int32_t a, int32_t b)
{
    if (a == (int16_t)a && b == (int16_t)b)
        return (int32_t)(int16_t)a * (int16_t)b;
    return a * b;
}

/* a / b and a % b, truncated as C's (divs.w's remainder has the dividend's sign, as C's) */
static inline int32_t ar_divs(int32_t a, int32_t b, int32_t *rem)
{
#ifdef __m68k__
    if (b && b == (int16_t)b && a == (int16_t)a && !(a == -32768 && b == -1)) {
        int32_t q = a;
        __asm__("divs.w %1,%0" : "+d"(q) : "d"((int16_t)b));
        if (rem)
            *rem = (int16_t)(q >> 16);
        return (int16_t)q;
    }
#endif
    if (rem)
        *rem = a % b;
    return a / b;
}

#endif

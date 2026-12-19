/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/* cdtab.c - the disc's extent table: see cdtab.h. */
#include "cdtab.h"

static const uint8_t *table, *tail;
static int count;
static uint32_t tailLen;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

int cdtab_init(const uint8_t *tab, uint32_t len)
{
    table = 0;
    count = 0;
    if (len < 8 || tab[0] != 'C' || tab[1] != 'D' || tab[2] != 'T' || tab[3] != 'B' ||
        ((tab[4] << 8) | tab[5]) != 1)
        return -1;
    count = (tab[6] << 8) | tab[7];
    if (8 + 16 * (uint32_t)count > len) {
        count = 0;
        return -1;
    }
    table = tab + 8;
    tail = table + 16 * (uint32_t)count;
    tailLen = len - 8 - 16 * (uint32_t)count;
    return 0;
}

/* what follows the table (tools/snm_cd.py: VREG and soutab.bin, when the disc has voices) */
const uint8_t *cdtab_tail(uint32_t *len)
{
    *len = table ? tailLen : 0;
    return tail;
}

int cdtab_count(void)
{
    return count;
}

int cdtab_find(int file, uint32_t offs, CdExtent *e)
{
    int lo = 0, hi = count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const uint8_t *p = table + 16 * mid;
        int f = p[0];
        uint32_t o = be32(p + 4);
        if (f == file && o == offs) {
            e->index = mid;
            e->file = f;
            e->offs = o;
            e->size = be32(p + 8);
            e->pos = be32(p + 12);
            return 1;
        }
        if (f < file || (f == file && o < offs))
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

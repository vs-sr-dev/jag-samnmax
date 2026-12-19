/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/* soutab.c - MONSTER.SOU's entry table: see soutab.h and tools/snm_voices.py. */
#include "soutab.h"

static const uint8_t *blocks, *entries;
static uint32_t count, every, up, down;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t be24(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

int soutab_init(const uint8_t *tab, uint32_t len)
{
    uint32_t nb;
    count = 0;
    if (len < 20 || tab[0] != 'S' || tab[1] != 'O' || tab[2] != 'U' || tab[3] != 'T')
        return -1;
    every = be32(tab + 8);
    if (!every)
        return -1;
    up = be32(tab + 12);
    down = be32(tab + 16);
    if (!up || up > 255 || !down)
        return -1;
    nb = (be32(tab + 4) + every - 1) / every;
    if (20 + 4 * nb + 7 * be32(tab + 4) > len)
        return -1;
    count = be32(tab + 4);
    blocks = tab + 20;
    entries = blocks + 4 * nb;
    return 0;
}

/* an entry's bytes in voices.bin: its N at the DSP's rate */
uint32_t soutab_samples(uint32_t n)
{
    return (n * up + down - 1) / down;
}

int soutab_find(uint32_t offset, SouEntry *e)
{
    int32_t lo = 0, hi = (int32_t)count - 1;
    while (lo <= hi) {
        const int32_t mid = (lo + hi) / 2;
        const uint32_t o = be32(entries + 7 * (uint32_t)mid);
        if (o == offset) {
            const uint32_t first = (uint32_t)mid / every * every;
            uint32_t i, pos = be32(blocks + 4 * ((uint32_t)mid / every));
            for (i = first; i < (uint32_t)mid; i++)
                pos += (be24(entries + 7 * i + 4) * up + down - 1) / down;   /* N < 2^24 */
            e->n = be24(entries + 7 * (uint32_t)mid + 4);
            e->pos = pos;
            return 1;
        }
        if (o < offset)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return 0;
}

/* What sound.c's startTalkSound asks of an entry (plat_souEntry): its num mouth sync times and
 * its length in jiffies, ceil(n * 60 * (256 - 211) / 1000000) = ceil(n * 27 / 10000) (the
 * tool checked every VCTL is 10 bytes holding 0x0FFF, every VOC one block at tc 211).
 * 1; -1 num is not 1 (the script's VCTL length is not 10); 0 not an entry. */
int soutab_entry(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies)
{
    SouEntry e;
    if (num != 1)
        return -1;
    if (!soutab_find(vctl, &e))
        return 0;
    sync[0] = 0x0FFF;
    *lenJiffies = (e.n * 27 + 9999) / 10000;
    return 1;
}

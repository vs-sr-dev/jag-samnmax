/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/* soutab.h - MONSTER.SOU's entries for the Jaguar (tools/snm_voices.py's soutab.bin): per
 * entry, sorted by the offset of its VCTL in MONSTER.SOU, its sample count at 22 222 Hz (N,
 * what the logic needs: the length) and its place in voices.bin (ceil(N * UP / DOWN) samples at
 * the DSP's output rate, UP / DOWN from the table: 185 / 376 at SCLK 37).  Game-independent: any SCUMM MONSTER.SOU whose entries the tool accepts. */
#ifndef SOUTAB_H
#define SOUTAB_H
#include <stdint.h>

typedef struct {
    uint32_t n;              /* samples at 22 222 Hz */
    uint32_t pos;            /* the first of its ceil(n * UP / DOWN) bytes in voices.bin */
} SouEntry;

int soutab_init(const uint8_t *tab, uint32_t len);   /* 0, or -1: not a table */
int soutab_find(uint32_t offset, SouEntry *e);       /* 1 found, 0 not an entry */
uint32_t soutab_samples(uint32_t n);                 /* its bytes in voices.bin */
int soutab_entry(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies);  /* sound.c's */

#endif

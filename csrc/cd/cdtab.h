/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * cdtab.h - the disc's extent table (tools/cdtrack.py): where each loadable range of the
 * game's files is on the data track.  Game-independent: the engine names a range by its
 * place in the file it comes from (file, offset), as it would read the file itself.
 *
 * The table, as the tool writes it (big-endian): 'CDTB', BE16 version 1, BE16 count, then
 * 16 bytes an extent sorted by (file, offset): file, 3 zero bytes, offset, size, pos (the
 * first of its 16 marker longs, in the track's data).  Extent k's marker is CD_MARKER_BASE + k.
 */
#ifndef CDTAB_H
#define CDTAB_H

#include <stdint.h>

#define CD_MARKER_BASE 0xCD000000UL
#define CD_FRAME       2352
#define CD_SLACK       32           /* a read may write up to 31 bytes past its end */

typedef struct {
    int      index;                 /* its number: the marker is CD_MARKER_BASE + index */
    int      file;
    uint32_t offs, size;
    uint32_t pos;                   /* its first marker long, in the track's data */
} CdExtent;

int cdtab_init(const uint8_t *tab, uint32_t len);       /* 0: a CDTB table of version 1 */
int cdtab_count(void);
int cdtab_find(int file, uint32_t offs, CdExtent *e);   /* the extent that STARTS there: 1 */

const uint8_t *cdtab_tail(uint32_t *len);   /* the bytes after the table (VREG, soutab.bin) */

#endif

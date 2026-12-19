/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * cd_sim.c - the GameDrive's CD on the PC (scumm_pc --cd DIR): the data track and the extent
 * table tools/cdtrack.py wrote (DIR/track3.bin, DIR/cdtab.bin), read as the drive and the
 * BIOS's marker handler deliver them (JaguarDocs metodi/gamedrive_cd.md 1.4, measured):
 *   - CD_read at frame N: 512 bytes of zeros, then the track's data from the 512-byte block
 *     holding the frame (floor(N * 2352 / 512) * 512);
 *   - CD_initm's handler: everything skipped until 16 consecutive longs equal to the marker,
 *     then each long to the buffer; the end is looked at once per 32-byte block of the
 *     stream, so up to 31 bytes land past it (CD_SLACK).
 * Counted: the reads, the bytes the drive sent, the time at the KB's 352 KB/s + 1.6 ms a seek.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../cd/cdtab.h"
#include "cd_sim.h"

static uint8_t *track, *tab;
static uint32_t trackLen;
static uint32_t nReads;
static double bytesSent, msTotal;

static uint8_t *loadFile(const char *dir, const char *name, uint32_t *len)
{
    char path[1024];
    FILE *f;
    long n;
    uint8_t *b;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "rb");
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc(n ? (size_t)n : 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) {
        free(b);
        b = 0;
    }
    fclose(f);
    *len = (uint32_t)n;
    return b;
}

int cdsim_open(const char *dir)
{
    uint32_t tlen;
    track = loadFile(dir, "track3.bin", &trackLen);
    tab = loadFile(dir, "cdtab.bin", &tlen);
    if (!track || !tab || cdtab_init(tab, tlen)) {
        fprintf(stderr, "--cd %s: no track3.bin / cdtab.bin (python tools/snm_cd.py)\n", dir);
        return -1;
    }
    return 0;
}

static uint32_t streamLong(uint32_t start, uint32_t k)
{
    uint32_t a;
    if (k < 512)
        return 0;
    a = start + k - 512;
    if (a + 4 > trackLen)
        return 0xFFFFFFFFu;
    return ((uint32_t)track[a] << 24) | ((uint32_t)track[a + 1] << 16) |
           ((uint32_t)track[a + 2] << 8) | track[a + 3];
}

uint32_t cdsim_size(int file, uint32_t offs)
{
    CdExtent e;
    return cdtab_find(file, offs, &e) ? e.size : 0;
}

int cdsim_read(int file, uint32_t offs, uint8_t *dst, uint32_t size)
{
    CdExtent e;
    uint32_t marker, start, k, run = 0, put = 0;
    if (!cdtab_find(file, offs, &e) || size > e.size) {
        fprintf(stderr, "cd: no extent at file %d offset 0x%X (%u bytes)\n", file, (unsigned)offs,
                (unsigned)size);
        return -1;
    }
    marker = CD_MARKER_BASE + (uint32_t)e.index;
    start = e.pos / CD_FRAME * CD_FRAME / 512 * 512;
    for (k = 0;; k += 4) {
        if (start + k > trackLen + 512) {
            fprintf(stderr, "cd: marker %08X not found\n", (unsigned)marker);
            return -1;
        }
        run = streamLong(start, k) == marker ? run + 1 : 0;
        if (run == 16)
            break;
    }
    for (k += 4;; k += 4) {
        uint32_t v = streamLong(start, k);
        dst[put++] = (uint8_t)(v >> 24);
        dst[put++] = (uint8_t)(v >> 16);
        dst[put++] = (uint8_t)(v >> 8);
        dst[put++] = (uint8_t)v;
        if ((k + 4) % 32 == 0 && put >= size)
            break;
    }
    nReads++;
    if (getenv("CDSIM_LOG"))                 /* each read on stdout (with --frames: by round) */
        printf("cdr file %d offs %X size %u sent %u\n", file, (unsigned)offs, (unsigned)size,
               (unsigned)(k + 4));
    bytesSent += k + 4;
    msTotal += 1.6 + (k + 4) / 352.8;
    return 0;
}

void cdsim_stats(uint32_t *reads, double *mbytes, double *secs)
{
    *reads = nReads;
    *mbytes = bytesSent / (1024.0 * 1024.0);
    *secs = msTotal / 1000.0;
}

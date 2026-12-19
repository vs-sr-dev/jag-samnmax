/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/* cd_sim.h - the GameDrive's CD on the PC: see cd_sim.c. */
#ifndef CD_SIM_H
#define CD_SIM_H

#include <stdint.h>

int cdsim_open(const char *dir);                        /* DIR/track3.bin, DIR/cdtab.bin */
uint32_t cdsim_size(int file, uint32_t offs);           /* the extent there; 0: none */
int cdsim_read(int file, uint32_t offs, uint8_t *dst, uint32_t size);   /* + up to 31 past */
void cdsim_stats(uint32_t *reads, double *mbytes, double *secs);

#endif

/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/* voice_check - csrc/cd/voice.c against a simulated DSP and GameDrive (session 10).
 *
 *   gcc -O2 -Icsrc/cd -o build/voice_check tools/voice_check.c csrc/cd/voice.c
 *       csrc/cd/cdtab.c csrc/cd/soutab.c
 *   build/voice_check build/snm/cd build/snm/voices/voices.bin LIST [SAMPLES_A_ROUND]
 *
 * The disc as tools/snm_cd.py made it (cdtab.bin with VREG and soutab.bin after the table,
 * track3.bin), the drive as tools/cdtrack.py gd_read has it (the 512-byte block holding the
 * frame, 512 zeros first, the 16 marker longs, then 32 bytes at a time: up to 31 past the end,
 * the track's own bytes).  The DSP as src/dsp_audio.s and tools/opl2/dsp_check.py: on each of
 * the three channels a byte of its ring while rd < min(WR, END), the cells taken every 64
 * samples.  LIST: VCTL offsets (tools/snm_cd.py JMI_VOICES), taken two by two: the first on
 * the voice's channel, the second on both effects' channels, two and four rounds later, all
 * three playing at once.
 * Every byte the DSP plays must be the entry's own, in order, all of them - or, for every
 * third pair, the voice stopped part-way, as many as it played.  Rounds of SAMPLES_A_ROUND
 * samples (default 729: 15 rounds a second at 10 934 Hz) with voice_service between them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "voice.h"
#include "cdtab.h"
#include "soutab.h"

#define RING 32768u
typedef struct {
    uint8_t ring[RING + 32];
    uint32_t cell[7];
    uint32_t rd, lim, seq;
    long expPos, played;                        /* the sound's first byte in voices.bin */
    uint32_t expO, m;
} Chan;
static Chan chan[VOICE_CHANNELS];
static uint8_t *track, *vbin;
static long trackLen, vbinLen;
static uint32_t samples;
static int bad;

uint32_t plat_voiGet(int ch, int c) { return chan[ch].cell[c]; }
void plat_voiSet(int ch, int c, uint32_t v) { chan[ch].cell[c] = v; }
uint8_t *plat_voiRing(int ch) { return chan[ch].ring; }
uint32_t plat_voiRingSize(void) { return RING; }

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

int plat_streamRead(uint32_t pos, uint32_t marker, void *dst, uint32_t size)
{
    const long start = (long)(pos / 2352) * 2352 / 512 * 512;
    long k = start - 512, run = 0;
    uint32_t n = 0;
    uint8_t *d = dst;
    for (;; k += 4) {                           /* the marker */
        const uint32_t v = k < start ? 0 : be32(track + k);
        if (k + 4 > trackLen || k > (long)pos + 64)
            return -1;
        run = v == marker ? run + 1 : 0;
        if (run == 16)
            break;
    }
    for (k += 4; n < size || n % 32; k += 4, n += 4)   /* 32 bytes at a time */
        memcpy(d + n, k + 4 <= trackLen ? track + k : (const uint8_t *)"\0\0\0\0", 4);
    if (n - size > 31)
        return -1;
    return 0;
}

static void dsp(uint32_t n)
{
    int ch;
    while (n--) {
        for (ch = 0; ch < VOICE_CHANNELS; ch++) {
            Chan *c = &chan[ch];
            if (c->rd < c->lim) {
                const long want = c->expPos + (long)(c->rd - c->expO);
                if (want < 0 || want >= vbinLen || c->ring[c->rd & (RING - 1)] != vbin[want]) {
                    if (!bad)
                        fprintf(stderr, "voice_check: channel %d, byte %u wrong\n", ch,
                                (unsigned)c->rd);
                    bad = 1;
                }
                c->rd++;
                c->played++;
            }
        }
        if (++samples % 64 == 0)
            for (ch = 0; ch < VOICE_CHANNELS; ch++) {
                Chan *c = &chan[ch];
                if (c->cell[VC_SEQ] != c->seq) {
                    c->seq = c->cell[VC_SEQ];
                    c->rd = c->cell[VC_START];
                    c->cell[VC_SEEN] = c->seq;
                }
                c->lim = c->cell[VC_WR] < c->cell[VC_END] ? c->cell[VC_WR] : c->cell[VC_END];
                c->cell[VC_RD] = c->rd;
            }
    }
}

void plat_voiWait(void) { dsp(16); }

static uint8_t *load(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END);
    *len = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = malloc((size_t)*len + 64);
    if (fread(b, 1, (size_t)*len, f) != (size_t)*len) exit(2);
    fclose(f);
    return b;
}

static int start(int ch, unsigned vctl)
{
    SouEntry e;
    Chan *c = &chan[ch];
    if (!soutab_find(vctl, &e)) { fprintf(stderr, "%u: not an entry\n", vctl); exit(1); }
    c->m = soutab_samples(e.n);
    c->expPos = (long)e.pos;
    c->expO = e.pos % 16384;
    c->played = 0;
    if (!voice_start(ch, e.pos, c->m)) { fprintf(stderr, "%u: not started\n", vctl); exit(1); }
    return 1;
}

int main(int argc, char **argv)
{
    char path[512];
    long tabLen;
    uint8_t *tab;
    uint32_t tl, vl, per = argc > 4 ? (uint32_t)atol(argv[4]) : 729;
    const uint8_t *tail;
    FILE *lf;
    unsigned v[2], pairs = 0, stopped = 0, sounds = 0;
    uint32_t reads, under, missing;
    if (argc < 4) {
        fprintf(stderr, "usage: voice_check CD_DIR voices.bin LIST [SAMPLES_A_ROUND]\n");
        return 2;
    }
    snprintf(path, sizeof(path), "%s/cdtab.bin", argv[1]);
    tab = load(path, &tabLen);
    snprintf(path, sizeof(path), "%s/track3.bin", argv[1]);
    track = load(path, &trackLen);
    vbin = load(argv[2], &vbinLen);
    if (cdtab_init(tab, (uint32_t)tabLen)) { fprintf(stderr, "no table\n"); return 1; }
    tail = cdtab_tail(&tl);
    vl = voice_init(tail, tl);
    if (!vl || soutab_init(tail + vl, tl - vl)) { fprintf(stderr, "no VREG / soutab\n"); return 1; }
    lf = fopen(argv[3], "r");
    if (!lf) { perror(argv[3]); return 2; }
    for (;;) {
        int n = fscanf(lf, "%u", &v[0]), two, stop;
        uint32_t r;
        if (n != 1)
            break;
        two = fscanf(lf, "%u", &v[1]) == 1;
        pairs++;
        stop = pairs % 3 == 0;
        start(VOICE_CH, v[0]);
        sounds++;
        for (r = 0; ; r++) {
            dsp(per);
            voice_service();
            if (two && r == 2) {
                start(SFX_CH, v[1]);
                sounds++;
            }
            if (two && r == 4) {                /* the same on the other effects' channel */
                start(SFX2_CH, v[1]);
                sounds++;
            }
            if (stop && r == 7 && voice_active(VOICE_CH)) {
                voice_stop(VOICE_CH);
                stopped++;
            }
            if (r > 5 && !voice_active(VOICE_CH) && !voice_active(SFX_CH) && !voice_active(SFX2_CH))
                break;
            if (r > 100000) { fprintf(stderr, "never ends\n"); return 1; }
        }
        dsp(128);
        if ((!stop && chan[0].played != (long)chan[0].m) ||
            (two && (chan[1].played != (long)chan[1].m || chan[2].played != (long)chan[2].m))) {
            fprintf(stderr, "%u/%u: %ld of %u, %ld of %u bytes played\n", v[0], two ? v[1] : 0,
                    chan[0].played, (unsigned)chan[0].m, chan[1].played, (unsigned)chan[1].m);
            return 1;
        }
        if (bad)
            return 1;
        if (!two)
            break;
    }
    voice_stats(&reads, &under, &missing);
    printf("voice_check: %u sounds in %u pairs on three channels at once (%u voices stopped "
           "part-way) played byte for byte; %u pieces read, %u underruns, %u missing "
           "(%u samples a round)\n", sounds, pairs, stopped, (unsigned)reads, (unsigned)under,
           (unsigned)missing, (unsigned)per);
    return 0;
}

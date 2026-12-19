/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/* voice.c - sounds streamed from the disc while the DSP plays them: see voice.h.
 *
 * The stream (voices.bin) is cut in pieces of C bytes; the disc holds runs of them, piece k of
 * a run (k0, count, pos0) at pos0 + (k - k0) (64 + C), behind 16 x (marker + k).  A read starts
 * at a piece's marker, so a sound starting at byte pos of the stream starts at byte o = pos % C
 * of its first piece kf.  The DSP counts in the sound's own bytes: byte x of piece kf's start
 * is x, in the channel's ring at x & (ring - 1); the ring holds two pieces, piece kf + j in
 * slot j & 1.  The channels (the voice, the effects) are alike and independent.
 *
 * Start: END 0 (silence), START = o, SEQ + 1; once the DSP has taken it (SEEN: it stands still
 * at o), the first piece into slot 0 (and the second at once when the sound has less than half
 * a piece in the first), then WR, END = o + m last.  Then once a round: piece j goes into its
 * slot when the DSP has played what was there and, for slot 0, the 32 bytes the drive may write
 * past the piece (into slot 1's start); slot 1's overrun goes into the 32 bytes after the ring.
 * The DSP's rd as published (every 64 samples) is behind the real one: on the safe side. */
#include "voice.h"

typedef struct {
    uint32_t seq, kf, klast, knext, o, m, wr;
    int active;
} Stream;

static const uint8_t *runs;
static uint32_t C, marker, nruns;
static Stream st[VOICE_CHANNELS];
static uint32_t nReads, nUnder, nMissing;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

uint32_t voice_init(const uint8_t *p, uint32_t len)
{
    uint32_t n;
    int ch;
    C = 0;
    if (len < 20 || p[0] != 'V' || p[1] != 'R' || p[2] != 'E' || p[3] != 'G')
        return 0;
    n = be32(p + 12);
    if (20 + 12 * n > len || !be32(p + 4) || plat_voiRingSize() != 2 * be32(p + 4))
        return 0;
    C = be32(p + 4);
    marker = be32(p + 8);
    nruns = n;
    runs = p + 20;
    for (ch = 0; ch < VOICE_CHANNELS; ch++) {
        plat_voiSet(ch, VC_END, 0);
        plat_voiSet(ch, VC_VOL, 192);
    }
    return 20 + 12 * n;
}

/* where piece k is on the disc, or 0xFFFFFFFF: not on this one */
static uint32_t piecePos(uint32_t k)
{
    uint32_t i;
    for (i = 0; i < nruns; i++) {
        const uint32_t k0 = be32(runs + 12 * i), cnt = be32(runs + 12 * i + 4);
        if (k >= k0 && k - k0 < cnt)
            return be32(runs + 12 * i + 8) + (k - k0) * (64 + C);
    }
    return 0xFFFFFFFFu;
}

/* piece kf + j into its slot: its bytes up to the sound's end */
static int readPiece(int ch, uint32_t j)
{
    Stream *s = &st[ch];
    const uint32_t end = s->o + s->m, size = end - j * C < C ? end - j * C : C;
    if (plat_streamRead(piecePos(s->kf + j), marker + s->kf + j,
                        plat_voiRing(ch) + (j & 1) * C, size))
        return -1;
    nReads++;
    s->wr = j * C + size;
    return 0;
}

void voice_stop(int ch)
{
    plat_voiSet(ch, VC_END, 0);
    st[ch].active = 0;
}

int voice_start(int ch, uint32_t pos, uint32_t len)
{
    Stream *s = &st[ch];
    uint32_t k, t;
    voice_stop(ch);
    if (!C || !len)
        return 0;
    s->kf = pos / C;
    s->o = pos % C;
    s->m = len;
    s->klast = (pos + len - 1) / C;
    for (k = s->kf; k <= s->klast; k++)
        if (piecePos(k) == 0xFFFFFFFFu) {       /* a development disc without this sound */
            nMissing++;
            return 0;
        }
    s->seq++;
    plat_voiSet(ch, VC_START, s->o);
    plat_voiSet(ch, VC_SEQ, s->seq);
    for (t = 0; plat_voiGet(ch, VC_SEEN) != s->seq; t++) {
        if (t >= 200)                           /* the DSP not answering: no sound */
            return 0;
        plat_voiWait();
    }
    if (readPiece(ch, 0))
        return 0;
    s->knext = s->kf + 1;
    if (s->knext <= s->klast && C - s->o < C / 2) {   /* little of it in the first piece */
        if (readPiece(ch, 1))
            return 0;
        s->knext++;
    }
    plat_voiSet(ch, VC_WR, s->wr);
    plat_voiSet(ch, VC_END, s->o + s->m);
    s->active = 1;
    return 1;
}

int voice_active(int ch)
{
    Stream *s = &st[ch];
    if (s->active && plat_voiGet(ch, VC_RD) >= s->o + s->m)
        s->active = 0;
    return s->active;
}

void voice_service(void)
{
    int ch;
    for (ch = 0; ch < VOICE_CHANNELS; ch++) {
        Stream *s = &st[ch];
        uint32_t rd, j;
        if (!voice_active(ch) || s->knext > s->klast)
            continue;
        rd = plat_voiGet(ch, VC_RD);
        j = s->knext - s->kf;
        if (rd < (j - 1) * C + ((j & 1) ? 0 : 32))
            continue;                           /* its slot not played yet */
        if (rd >= s->wr)
            nUnder++;                           /* the DSP got there first: a gap */
        if (readPiece(ch, j)) {
            voice_stop(ch);
            continue;
        }
        plat_voiSet(ch, VC_WR, s->wr);
        s->knext++;
    }
}

void voice_stats(uint32_t *reads, uint32_t *underruns, uint32_t *missing)
{
    *reads = nReads;
    *underruns = nUnder;
    *missing = nMissing;
}

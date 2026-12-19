/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/* voice.h - sounds streamed from the disc while the DSP plays them (Sam & Max, session 10):
 * three channels alike, 0 the voice, 1 and 2 MONSTER.SOU's effects (a new one stops the one
 * playing on its channel).
 * Game-independent: a cdtrack STREAM (tools/cdtrack.py add_stream: pieces of VREG's size behind
 * their markers, in runs) and the DSP's voice cells (tools/memory_map.py VOI_*, src/dsp_audio.s
 * prof_out).  The platform gives the cells, the ring and a read of one piece. */
#ifndef VOICE_H
#define VOICE_H
#include <stdint.h>

enum { VC_WR, VC_END, VC_START, VC_SEQ, VC_VOL, VC_RD, VC_SEEN, VC_BASE };   /* BASE: ch 2's ring */
enum { VOICE_CH = 0, SFX_CH = 1, SFX2_CH = 2, VOICE_CHANNELS = 3 };

/* the platform's */
uint32_t plat_voiGet(int ch, int cell);              /* VC_RD, VC_SEEN: as the DSP published */
void     plat_voiSet(int ch, int cell, uint32_t v);  /* VC_WR grows only while playing */
uint8_t *plat_voiRing(int ch);                       /* plat_voiRingSize() bytes + 32 */
uint32_t plat_voiRingSize(void);
int      plat_streamRead(uint32_t pos, uint32_t marker, void *dst, uint32_t size);  /* 0 ok */
void     plat_voiWait(void);                   /* a moment (the DSP publishes every 64 samples) */

/* VREG (tools/snm_cd.py), at p: -> its length (soutab.bin follows), or 0: none / not one */
uint32_t voice_init(const uint8_t *p, uint32_t len);
/* on channel ch, the sound at byte pos of the stream, m bytes (samples at the DSP's rate): 1
 * started, 0 not (no region, a piece not on this disc, the DSP not answering) */
int  voice_start(int ch, uint32_t pos, uint32_t m);
void voice_stop(int ch);
int  voice_active(int ch);                     /* still playing (as the DSP last published) */
void voice_service(void);                      /* once a round: next pieces when they fit */
void voice_stats(uint32_t *reads, uint32_t *underruns, uint32_t *missing);

#endif

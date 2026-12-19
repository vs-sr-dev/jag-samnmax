/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * jag_audio.c - the game's AdLib music on the Jaguar (the port's own).
 *
 * The driver is the game's (csrc/scumm/sound.c sound_onTimer): MI1 the original one, ScummVM's
 * Player_AD (csrc/scumm/player_ad.c), at 472 Hz; v5 iMUSE with ScummVM's MidiDriver_ADLIB
 * (csrc/scumm/imuse*.c, adlib.c), at 250 Hz (AUDIO_TICK_HZ, tools/memory_map.py); the chip is a
 * YM3812 synthesised by the DSP (src/dsp_audio.s, JagSkyroads' and JagGOT's).  Between them, a
 * ring of 16-bit stream words in DRAM (AD_RING), JagGOT's stream grammar: reg << 8 | val a
 * write, $0001 the end of a tick, $FF00 back to the ring's start.  The DSP is the clock: it
 * plays the driver's ticks a second counted in samples, stops where the ring has been written to
 * (MUS_WR) and counts the ticks played (MUS_PLAYED).
 *
 * Two ways of running the driver, as the two phases of jag_main.c:
 *  - the trace phase (flat out, checked): ticks as scumm_pc's advance_audio, VAR_TIMER_NEXT
 *    jiffies x the tick rate / 60 before each round, and every write folded into a running CRC of the
 *    lines scumm_pc --opl prints ("OPL tick reg val"), logged as "A lines crc" every 256
 *    (tools/trace_crc.py --opl).  Nothing goes to the DSP.
 *  - real time: the video interrupt (c_audio, once a frame) runs the driver until it is
 *    AD_LEAD ticks ahead of the DSP (~8 ticks a frame at 472 Hz, ~4 at 250), each tick's writes then $0001 into the
 *    ring.  The main loop's own calls into the driver (a sound started by a script) write into
 *    the same tick buffer, under the driver's mutex (Player_AD's, iMUSE's: plat_ad_lock,
 *    AD_LOCK); while it is
 *    held the interrupt leaves the driver alone, and catches up the frame after.
 */
#include <string.h>
#include <stdio.h>
#include "jag.h"
#include "imuse.h"                  /* g_imuse_cb: the v5 tick in the trace's lines */

/* the writes of the tick being made (and of the main loop's calls since the last tick) */
#define TICK_MAX 1024
static uint16_t tickBuf[TICK_MAX];
static int tickN;            /* words in tickBuf */
static int tickEnd;          /* words up to and with the tick's $0001; 0 = no tick made yet */
static uint32_t tickLost;    /* writes that did not fit in tickBuf (never expected) */

static int mode;             /* 0 none, 1 the trace phase's check, 2 real time */
static int isrGo;            /* real time: the interrupt may run the driver (after scumm_init:
                                its sound_init sets the driver up, the interrupt must not tick
                                it half made) */
static uint32_t produced;    /* ticks written into the ring */
static uint32_t ringWr;      /* the ring's next word (an address); MUS_WR once a tick is whole */
static uint32_t ringFull;    /* frames the ring had no room (the DSP behind: never expected) */

/* the trace phase */
static uint32_t traceTick, tickAcc, oplCrc, oplLines;

static const char hexd[] = "0123456789ABCDEF";

static void crc_line(int reg, int val)
{
    char line[24], *o = line + sizeof(line);
    /* the tick as scumm_pc --opl prints it: v5, iMUSE's callback count (the oracle's) */
    uint32_t t = g.game->version >= 5 ? g_imuse_cb : traceTick, c;
    int n = 0;
    *--o = 0;
    *--o = hexd[val & 15];
    *--o = hexd[(val >> 4) & 15];
    *--o = ' ';
    *--o = hexd[reg & 15];
    *--o = hexd[(reg >> 4) & 15];
    *--o = ' ';
    do {
        *--o = (char)('0' + t % 10);
        t /= 10;
    } while (t);
    o -= 4;
    memcpy(o, "OPL ", 4);
    while (o[n])
        n++;
    c = jag_crc_more(~oplCrc, (const uint8_t *)o, (uint32_t)n);
    c = jag_crc_more(c, (const uint8_t *)"\n", 1);
    oplCrc = ~c;
    if (++oplLines % 256 == 0)
        jag_logf("A %u %x", (unsigned)oplLines, (unsigned)oplCrc);
}

void plat_opl_write(int reg, int val)
{
    if (mode == 1) {
        crc_line(reg, val);
        return;
    }
    if (mode != 2)
        return;
    if (tickN < TICK_MAX)
        tickBuf[tickN++] = (uint16_t)((reg & 0xFF) << 8 | (val & 0xFF));
    else
        tickLost++;
}

/* the driver's mutex (Player_AD's _mutex, IMuseInternal's _mutex): the interrupt does not run
 * the driver while the main loop is inside it */
void plat_ad_lock(int on)
{
    HW32(AD_LOCK) = (uint32_t)on;
}

/* pauseEngine (a message banner): ScummVM's mixer stops, Player_AD with it.  In real time
 * the interrupt leaves the driver alone (AD_LOCK) and the DSP holds the music (MUS_HOLD:
 * silent, the stream where it was; JagGOT's hold keys the notes off, so a held note does not
 * sound again after the banner as ScummVM's does).  The trace phase: no round runs, so no
 * tick either. */
void plat_pauseEngine(int pause)
{
    if (mode != 2)
        return;
    if (pause) {
        HW32(AD_LOCK) = 1;
        HW32(MUS_HOLD) = 1;
    } else {
        HW32(MUS_HOLD) = 0;
        HW32(AD_LOCK) = 0;
    }
}

/* the trace phase: delta jiffies of driver ticks, as scumm_pc's advance_audio */
void audio_trace_round(int jiffies)
{
    if (mode != 1)
        return;
    tickAcc += (uint32_t)jiffies * (uint32_t)sound_timerFrequency();
    while (tickAcc >= 60) {
        tickAcc -= 60;
        sound_onTimer();
        traceTick++;
    }
}

void audio_trace_end(void)
{
    if (mode == 1)
        jag_logf("A %u %x end", (unsigned)oplLines, (unsigned)oplCrc);
}

/* a phase starts (before scumm_init, whose sound_init runs ad_init): 1 the check, 2 real time.
 * Real time starts the ring from the place the DSP stands (it has played everything written
 * so far, or nothing). */
void audio_start(int m)
{
    mode = 0;
    isrGo = 0;
    traceTick = tickAcc = oplCrc = oplLines = 0;
    tickN = tickEnd = 0;
    if (m == 2 && g.soundcard) {
        ringWr = HW32(MUS_WR);
        produced = HW32(MUS_PLAYED);
        mode = 2;
    } else if (m == 1 && g.soundcard) {
        mode = 1;
    }
}

void audio_go(void)
{
    isrGo = 1;
}

/* the DSP's counter, read until two reads agree (the 68000 reads a long in two halves) */
static uint32_t played(void)
{
    uint32_t a, b = HW32(MUS_PLAYED);
    do {
        a = b;
        b = HW32(MUS_PLAYED);
    } while (a != b);
    return a;
}

/* the tick (tickBuf[0..tickEnd)) into the ring, if there is room; the main loop's writes made
 * after it stay in tickBuf for the next tick */
static int ring_put(void)
{
    const uint32_t start = AD_RING, end = AD_RING + AD_RING_WORDS * 2;
    const uint32_t rd = HW32(MUS_RD);        /* high word constant: no tear */
    const uint32_t bytes = (uint32_t)tickEnd * 2;
    uint32_t wr = ringWr, used, need;
    used = wr >= rd ? wr - rd : wr + (end - start) - rd;
    need = bytes;
    if (wr + bytes + 2 > end)                 /* $FF00 here, the tick from the start */
        need += end - wr;
    if (used + need + 2 > end - start)        /* wr must never catch rd up: that reads empty */
        return 0;
    if (wr + bytes + 2 > end) {
        HW16(wr) = 0xFF00;
        wr = start;
    }
    memcpy((void *)wr, tickBuf, bytes);
    wr += bytes;
    ringWr = wr;
    HW32(MUS_WR) = wr;                        /* last: the DSP may read the tick now */
    tickN -= tickEnd;
    if (tickN)
        memmove(tickBuf, tickBuf + tickEnd, (size_t)tickN * 2);
    tickEnd = 0;
    produced++;
    return 1;
}

/* the video interrupt, every frame (src/main.s CAudio) */
/* the driver's cost in the interrupt (the mask lowered: src/main.s ViHandler), half-lines,
 * since the last report: the worst frame and all of them */
static uint32_t drvWorst, drvSum, drvTicks;

/* The driver's profile (JMI_APROF=1, tools/memory_map.py), inside c_audio only: a stack of
 * the sections csrc/scumm/scumm.h names (AP_*), the time between two marks going to the
 * section on top.  The clock is VC alone, half-lines within the field (one 16-bit read: the
 * jag_time of session 3's first profile cost ~2.6 half-lines a mark); a section that runs
 * across a whole field loses that field.  Each push is counted too. */
static const char *const apName[AP_N] = { "imuse", "parser", "notes", "voices", "ring",
                                          "events", "faders", "deferred" };
static uint32_t apSum[AP_N], apCnt[AP_N];
static uint8_t apStack[8];
static int apDepth, apOn, apVc, apHl;

static void ap_account(void)
{
    int v = HW16(0xF00006UL) & 0x7FF, d = v - apVc;
    if (d < 0)
        d += apHl;
    apSum[apStack[apDepth - 1]] += (uint32_t)d;
    apVc = v;
}

void plat_apush(int section)
{
    if (!AUDIO_PROF || !apOn)
        return;
    ap_account();
    if (apDepth < 8)
        apStack[apDepth++] = (uint8_t)section;
    apCnt[section]++;
}

void plat_apop(void)
{
    if (!AUDIO_PROF || !apOn)
        return;
    ap_account();
    if (apDepth > 1)
        apDepth--;
}

#if PLAY
void jag_watch(void);                /* jag_main.c: the stopped main loop's watchdog */
#endif

void c_audio(void)
{
    uint32_t t0, dt;
#if PLAY
    jag_watch();
#endif
    if (mode != 2 || !isrGo || HW32(AD_LOCK))
        return;
    t0 = jag_time();
    if (AUDIO_PROF) {
        apHl = (int)jag_field_hl();
        apStack[0] = AP_RING;
        apDepth = 1;
        apVc = HW16(0xF00006UL) & 0x7FF;
        apOn = 1;
    }
    while ((int32_t)(produced - played()) < (int32_t)AD_LEAD) {
        if (!tickEnd) {
            sound_onTimer();
            drvTicks++;
            if (tickN < TICK_MAX)
                tickBuf[tickN++] = 0x0001;
            else
                tickLost++;
            tickEnd = tickN;
        }
        if (!ring_put()) {
            ringFull++;
            break;
        }
    }
    if (AUDIO_PROF) {
        ap_account();
        apOn = 0;
    }
    dt = jag_time() - t0;
    if ((int32_t)dt < 0)                      /* jag_time across the frame's own interrupt: */
        dt = 0;                               /* a few half-lines back, rarely (4294967277) */
    drvSum += dt;
    if (dt > drvWorst)
        drvWorst = dt;
}

/* the time phase's report: the counters since the report before (the DSP publishes its own
 * every 64 samples) */
/* JMI_APROF: what a mark's clock costs the 68000 here, once (the main loop, the GPU serving
 * its queue, the interrupts masked so that the driver does not run inside the measure): 256
 * reads of TOM's VC, of a DRAM cell, and an empty loop, in half-lines of VC (each < a field) */
static int vc_delta(int a, int b)
{
    int d = b - a;
    return d < 0 ? d + (int)jag_field_hl() : d;
}

static void ap_calibrate(void)
{
    volatile uint16_t *vc = (volatile uint16_t *)0xF00006UL;
    volatile uint32_t *dram = (volatile uint32_t *)IRQ_TICK;
    uint32_t x = 0;
    int v0, v1, v2, v3, i;
    uint16_t sr;
    __asm__ volatile("move.w %%sr,%0\n\tmove.w #0x2700,%%sr" : "=d"(sr));
    v0 = *vc & 0x7FF;
    for (i = 0; i < 256; i++)
        x += *vc;
    v1 = *vc & 0x7FF;
    for (i = 0; i < 256; i++)
        x += *dram;
    v2 = *vc & 0x7FF;
    for (i = 0; i < 256; i++)
        __asm__ volatile("" : "+d"(x));
    v3 = *vc & 0x7FF;
    __asm__ volatile("move.w %0,%%sr" : : "d"(sr));
    jag_logf("aprof calibration, 256 reads, masked: TOM's VC %d hl, DRAM %d hl, empty loop %d hl (%u)",
             vc_delta(v0, v1), vc_delta(v1, v2), vc_delta(v2, v3), (unsigned)(x & 1));
}

void audio_report(void)
{
    static uint32_t last[7];
    static int calibrated;
    uint32_t now[7];
    int i;
    if (mode != 2)
        return;
    if (AUDIO_PROF && !calibrated) {
        calibrated = 1;
        ap_calibrate();
    }
    now[0] = played();
    now[1] = HW32(MUS_STALL);
    now[2] = HW32(SND_STARVE);
    now[3] = HW32(SND_IRQ);
    now[4] = HW32(SND_DONE);
    now[5] = HW32(SND_SPIN);
    now[6] = HW32(AUDIO_SKIP);
    jag_logf("audio: ticks %u, stalls %u, starved %u, irq %u, samples made %u, spins %u "
             "(ring full %u, writes lost %u)",
             (unsigned)(now[0] - last[0]), (unsigned)(now[1] - last[1]),
             (unsigned)(now[2] - last[2]), (unsigned)(now[3] - last[3]),
             (unsigned)(now[4] - last[4]), (unsigned)(now[5] - last[5]),
             (unsigned)ringFull, (unsigned)tickLost);
    jag_logf("audio: the driver in the interrupt %u hl, worst frame %u hl, interrupts that "
             "found it running %u (%u.%u hl a tick)", (unsigned)drvSum, (unsigned)drvWorst,
             (unsigned)(now[6] - last[6]), (unsigned)(drvTicks ? drvSum / drvTicks : 0),
             (unsigned)(drvTicks ? drvSum * 10 / drvTicks % 10 : 0));
    if (AUDIO_PROF) {
        char buf[160], *o;
        int k;
        for (k = 0; k < 2; k++) {                 /* the time, then the entries, per tick x10 */
            o = buf;
            o += snprintf(o, sizeof(buf), "aprof %s x0.1/tick:", k ? "entries" : "hl");
            for (i = 0; i < AP_N; i++)
                o += snprintf(o, (size_t)(buf + sizeof(buf) - o), " %s %u", apName[i],
                              (unsigned)((k ? apCnt[i] : apSum[i]) * 10 /
                                         (drvTicks ? drvTicks : 1)));
            jag_logf("%s", buf);
        }
        for (i = 0; i < AP_N; i++)
            apSum[i] = apCnt[i] = 0;
    }
    drvSum = drvWorst = drvTicks = 0;
    for (i = 0; i < 7; i++)
        last[i] = now[i];
}

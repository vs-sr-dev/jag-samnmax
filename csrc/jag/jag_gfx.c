/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * jag_gfx.c - ScummVM's screens on the Jaguar: the picture half of the platform.
 *
 * The model is ScummVM's own (gfx.cpp, and csrc/ref/gfx_ref.c, the PC's transcription that
 * equals ScummVM's screen pixel for pixel): virtual screens (the main one with a back buffer,
 * the text and the verb screens), each with its dirty strips; drawDirtyScreenParts copies the
 * dirty parts into the system screen, which is what the player sees.  The bookkeeping (the
 * dirty strips, their merging, the clipping, the effects' order) is gfx_ref.c's, line for
 * line, so that the same rectangles move at the same moments; the pixels move differently:
 *
 *   - the strips: the GPU decodes them into BACKBUF (GQ_STRIP), the z-planes into MASKBUF
 *     (GQ_MASK);
 *   - every copy and fill between the screens (copy8Col, resetBackground, restoreBackground,
 *     drawBox, the screen update) is a Blitter blit the GPU programs (GQ_BLIT), queued in
 *     order with the strips: the 68000 never touches a pixel and never waits for one;
 *   - the system screen is double (SCREEN0/1): the OP shows one, the copies go into the other;
 *     the hand-over (plat_drawDirtyScreenParts) gives it to the video interrupt with the CLUT,
 *     and before the next copies the rectangles it showed are copied into the other one
 *     (screen to screen), so both hold what ScummVM's single screen holds.
 *
 * The OP shows the system screen, not the main virtual screen: the actors are restored and
 * redrawn in the front buffer during a round, and nothing half done may be on screen.  The
 * costumes (GQ_CEL) and the glyphs (GQ_CHAR) are the GPU's too; the text surface (the glyphs
 * over the room, CHARSET_MASK_TRANSPARENCY where there are none) is composited over every
 * rectangle copied into the system screen.  The cursor is an OP sprite over the screen.  The checks (the trace phase, CHECKS bits, tools/pal_crc.py): the palette, the back
 * buffer's window, the z-planes, the front buffer's window, the system screen.
 */
#include <string.h>
#include <stdio.h>
#include "jag.h"
#include "checkhash.h"
#include "arith.h"

#define NUM_STRIPS 40                       /* Gdi::_numStrips = screen width / 8 (v < 7) */
#define CHARSET_MASK_TRANSPARENCY 0xFD      /* the text surface: no text here */
enum { kMainVirtScreen = 0, kTextVirtScreen = 1, kVerbVirtScreen = 2, kBannerVirtScreen = 3 };

/* the Blitter: commands and flags taken verbatim from code verified on hardware (JaguarDocs
 * hw/05 rule 9): the copy is JagLBA's/KD's/JagGOT's, the fill JagLBA's B_CMD_FILL */
#define B_COPY    0x01800601UL              /* SRCEN | UPDA1 | UPDA2 | LFU source */
#define B_FILL    0x01810200UL              /* PATDSEL | UPDA1 | LFU replace */
#define F_PIXEL8  0x00000018UL
#define F_XADDPIX 0x00010000UL              /* pixel mode; 0 is phrase mode */
#define B_TEXT    0x09800609UL              /* the copy + DSTEN + DCOMPEN: B_PATD not written
                                               (JagGOT, phrase mode; KD, pixel mode) */

static inline uint32_t mul16(uint32_t a, uint32_t b)     /* a 68000 mulu.w, no libgcc call */
{
    return (uint32_t)(uint16_t)a * (uint16_t)b;
}

/* ---- the virtual screens ------------------------------------------------------------- */
typedef struct {
    int number, topline, w, h, pitch, hasTwoBuffers, scrollable;
    uint32_t pixels;                         /* its buffer in DRAM */
    int tdirty[NUM_STRIPS], bdirty[NUM_STRIPS];
} VirtScreen;

static VirtScreen virtscr[4];

/* the back buffer: the room's pitch, unwrapped (ScummVM's is the 320-pitch wrapped buffer;
 * the same pixel of the room either way) */
static uint32_t roomW, roomH, roomP, roomFlags;
static uint32_t maskItem, maskUsed;         /* the z-plane buffer: one plane, all in use */
static uint32_t flags320;                   /* WIDTH 320, from blit_pitch (gfx_start) */
static uint32_t pitch_flags(uint32_t pitch);
static volatile uint32_t *slot(void);       /* gq_slot, the screen list flushed first */

/* The narrowest width >= w the Blitter's WIDTH field describes, (4 + m) << (e - 2), and the
 * field (e << 2 | m) (TRM p.66, JaguarDocs hw/05; tools/memory_map.py blit_width, which sizes
 * the buffers by the same rule). */
static uint32_t blit_pitch(uint32_t w, uint32_t *field)
{
    uint32_t e, m, v;
    for (e = 2; e < 12; e++)
        for (m = 0; m < 4; m++) {
            v = (4 + m) << (e - 2);
            if (v >= w) {
                *field = (e << 2) | m;
                return v;
            }
        }
    return 0;
}

static uint32_t pitch_flags(uint32_t pitch)
{
    uint32_t field = 0;
    if (blit_pitch(pitch, &field) != pitch)
        plat_error("blit: a pitch the Blitter cannot describe");
    return F_PIXEL8 | (field << 9);
}

/* a / b, the quotient under 65536: one divu.w (gcc's own would call libgcc's __udivsi3) */
static inline uint32_t div16(uint32_t a, uint32_t b)
{
    __asm__("divu.w %1,%0" : "+d"(a) : "d"((uint16_t)b) : "cc");
    return a & 0xFFFF;
}

/* the blits of the time phase's report: fills, background copies, screen updates, syncs */
static uint32_t blitStat[5][2], nReset, nStrip;
static uint32_t nCel, celArea, celScaled;   /* the GPU's cels: count, source pixels, scaled */

/* the time phase starts: the counters of the report from zero (not the trace phase's) */
void gfx_stats_reset(void)
{
    nCel = celArea = celScaled = nStrip = nReset = 0;
    memset(blitStat, 0, sizeof(blitStat));
}

void gfx_report(uint32_t n)
{
    jag_logf("cels/round: %u x0.01, source %u px, %u x0.01 of them scaled",
             (unsigned)(nCel * 100 / n), (unsigned)(celArea / n), (unsigned)(celScaled * 100 / n));
    nCel = celArea = celScaled = 0;
    jag_logf("blits/round: fill %u (%u B), bg %u (%u B), update %u (%u B), sync %u (%u B), pixel mode %u",
             (unsigned)(blitStat[0][0] / n), (unsigned)(blitStat[0][1] / n),
             (unsigned)(blitStat[1][0] / n), (unsigned)(blitStat[1][1] / n),
             (unsigned)(blitStat[2][0] / n), (unsigned)(blitStat[2][1] / n),
             (unsigned)(blitStat[3][0] / n), (unsigned)(blitStat[3][1] / n),
             (unsigned)(blitStat[4][0] / n));
    jag_logf("x0.01/round: drawBitmap strips %u, resetBackground %u",
             (unsigned)(nStrip * 100 / n), (unsigned)(nReset * 100 / n));
    nStrip = nReset = 0;
    memset(blitStat, 0, sizeof(blitStat));
}

/* One rectangle copied (cmd B_COPY) or filled (B_FILL, colour), w x h pixels, each end at any
 * byte, between buffers of pitch 320 or the room's.  Phrase mode when both ends and the width
 * are whole phrases, pixel mode otherwise.  A long blit stops the 68000 for its whole length,
 * interrupts included (hw/05 rule 6b): split into bands of a fraction of a millisecond.  The
 * 68000 is slow here (every instruction counts: bus shared with the GPU and the Blitter), so no
 * libgcc call, no function call but the queue's. */
static void q_blit(uint32_t dst, uint32_t dpitch, uint32_t src, uint32_t spitch,
                   int w, int h, uint32_t cmd, int colour)
{
    uint32_t dflags, sflags, pat, limit, area;
    int rows;
    if (w <= 0 || h <= 0)
        return;
    dflags = dpitch == 320 ? flags320 : dpitch == roomP ? roomFlags : pitch_flags(dpitch);
    sflags = cmd == B_FILL ? dflags :
             spitch == 320 ? flags320 : spitch == roomP ? roomFlags : pitch_flags(spitch);
    if ((dst & 7) || (w & 7) || (cmd != B_FILL && (src & 7))) {
        dflags |= F_XADDPIX;
        sflags |= F_XADDPIX;
        limit = 1024;
        blitStat[4][0]++;
    } else
        limit = cmd == B_FILL ? 16384 : 4096;
    area = mul16((uint32_t)w, (uint32_t)h);
    rows = area <= limit ? h : (int)div16(limit, (uint32_t)w);
    if (rows < 1)
        rows = 1;
    pat = (uint8_t)colour;
    pat |= pat << 8;
    pat |= pat << 16;
    {
        const int k = cmd == B_FILL ? 0 : dst < SCREEN0 ? 1 : src < SCREEN0 ? 2 : 3;
        blitStat[k][0]++;
        blitStat[k][1] += area;
    }
    while (h > 0) {
        const int n = h < rows ? h : rows;
        volatile uint32_t *c = slot();
        c[0] = GQ_BLIT;
        c[1] = dst;
        c[2] = src;
        c[3] = dflags;
        c[4] = sflags;
        c[5] = ((uint32_t)n << 16) | (uint32_t)w;
        c[6] = cmd;
        c[7] = pat;
        gq_commit();
        dst += mul16((uint32_t)n, dpitch);
        src += mul16((uint32_t)n, spitch);
        h -= n;
    }
}

static int vs_xstart(const VirtScreen *vs)
{
    return vs->number == kMainVirtScreen ? g.mainXStart : 0;
}

static uint32_t getPixels(const VirtScreen *vs, int x, int y)
{
    return vs->pixels + mul16((uint32_t)y, (uint32_t)vs->pitch) + (uint32_t)(vs_xstart(vs) + x);
}

/* the main screen's back buffer at the same place (only the main screen has one) */
static uint32_t getBackPixels(const VirtScreen *vs, int x, int y)
{
    return BACKBUF + mul16((uint32_t)y, roomP) + (uint32_t)(vs_xstart(vs) + x);
}

static uint32_t getBasePtr(const VirtScreen *vs, int x, int y)
{
    return vs->pixels + mul16((uint32_t)y, (uint32_t)vs->pitch) + (uint32_t)x;
}

static void setDirtyRange(VirtScreen *vs, int top, int bottom)
{
    int i;
    for (i = 0; i < NUM_STRIPS; i++) {
        vs->tdirty[i] = top;
        vs->bdirty[i] = bottom;
    }
}

static int isLightOn(void)
{
    return (getCurrentLights() & LIGHTMODE_room_lights_on) != 0;
}

static void initVirtScreen(int slot, int top, int width, int height, int twobufs, int scrollable)
{
    static const uint32_t bufs[4] = { FRONTBUF, TEXTVS, VERBVS, BANNERVS };
    static const uint32_t sizes[4] = { FRONTBUF_SIZE, TEXTVS_SIZE, VERBVS_SIZE, BANNERVS_SIZE };
    VirtScreen *vs = &virtscr[slot];
    uint32_t size;

    vs->number = slot;
    vs->w = width;
    vs->topline = top;
    vs->h = height;
    vs->hasTwoBuffers = twobufs;
    vs->scrollable = scrollable;
    vs->pitch = width;
    size = mul16((uint32_t)vs->pitch, (uint32_t)vs->h);
    if (scrollable)
        size += mul16((uint32_t)vs->pitch, 4);
    if (width != 320 || size > sizes[slot])
        plat_error("initVirtScreen: too big");
    vs->pixels = bufs[slot];
    q_blit(vs->pixels, 320, 0, 0, 320, (int)(size / 320), B_FILL, 0);   /* reset background */
    if (twobufs)                             /* a new resource: zeroed */
        q_blit(BACKBUF, 1024, 0, 0, 1024, (int)(BACKBUF_SIZE / 1024), B_FILL, 0);
    if (slot != 3)
        setDirtyRange(vs, 0, height);
}

void plat_initScreens(int b, int h)
{
    initVirtScreen(kBannerVirtScreen, 80, 320, 12, 0, 0);
    initVirtScreen(kMainVirtScreen, b, 320, h - b, 1, 1);
    initVirtScreen(kTextVirtScreen, 0, 320, b, 0, 0);
    initVirtScreen(kVerbVirtScreen, h, 320, 200 - h, 0, 0);
}

static VirtScreen *findVirtScreen(int y)
{
    int i;
    for (i = 0; i < 3; i++)
        if (y >= virtscr[i].topline && y < virtscr[i].topline + virtscr[i].h)
            return &virtscr[i];
    return 0;
}

/* markRectAsDirty, the virtual screen's part (the logic has clipped top and bottom) */
void plat_markRectAsDirty(int virt, int left, int right, int top, int bottom)
{
    VirtScreen *vs = &virtscr[virt];
    int lp = left / 8, rp = right / 8;
    if (lp >= NUM_STRIPS || rp < 0)
        return;
    if (lp < 0)
        lp = 0;
    if (rp >= NUM_STRIPS)
        rp = NUM_STRIPS - 1;
    while (lp <= rp) {
        if (top < vs->tdirty[lp])
            vs->tdirty[lp] = top;
        if (bottom > vs->bdirty[lp])
            vs->bdirty[lp] = bottom;
        lp++;
    }
}

/* ---- the system screen ---------------------------------------------------------------- */

/* The screen the copies go into (scrHidden) and the one the last hand-over gave the OP
 * (scrShown, 0 before the first).  The copies into scrHidden are entries of a list in DRAM
 * (GQ_RECTS: the source's address, the destination's offset, B_COUNT), the GPU walks them:
 * on the 68000 every command costs (measured, session 8: ~8 half-lines a command in the bar),
 * an entry is 3 longs.  The list of the last hand-over (due) is replayed screen to screen
 * into scrHidden before anything else goes there.  A full list: the whole screen. */
static uint32_t curList = SCR_LIST0, dueList = SCR_LIST1;
static int curN, dueN, curAll, dueAll;
static int pendFrom;                        /* curList's entries not queued yet: from here */
static uint32_t scrHidden, scrShown;
static int scrSynced;                       /* scrHidden holds all the last hand-over showed */

static int handover_taken(void)
{
    return HW32(NEXT_SEQ) == HW32(VIEW_SEQ);
}

static int textClean;                       /* the text surface is all 0xFD */

static void q_rects(uint32_t list, int n, uint32_t dstBase, uint32_t srcBase)
{
    volatile uint32_t *c = gq_slot();
    c[0] = GQ_RECTS;
    c[1] = list;
    c[2] = (uint32_t)n;
    c[3] = dstBase;
    c[4] = srcBase;
    c[5] = srcBase || textClean ? 0 : TEXTSURF;   /* the update composites the text */
    gq_commit();
}

/* the text surface all CHARSET_MASK_TRANSPARENCY (ScummVM's clearTextSurface) */
static void text_clear(void)
{
    q_blit(TEXTSURF, 320, 0, 0, 320, 200, B_FILL, CHARSET_MASK_TRANSPARENCY);
    textClean = 1;
}

/* the entries written since the last flush, to the GPU: before any other command (the
 * queue's order is the picture's) and at the hand-over */
static void rects_flush(void)
{
    if (curN > pendFrom)
        q_rects(curList + (uint32_t)pendFrom * 12, curN - pendFrom, scrHidden, 0);
    pendFrom = curN;
}

static volatile uint32_t *slot(void)
{
    if (curN > pendFrom)
        rects_flush();
    return gq_slot();
}

/* Before the first copy into the hidden screen after a hand-over: that hand-over taken (until
 * then the hidden screen is still on screen), then what it showed copied across. */
static void scr_begin(void)
{
    if (scrSynced)
        return;
    scrSynced = 1;
    if (!scrShown)
        return;
    jag_wait_until(handover_taken, "hand-over: never taken");
    if (dueAll)
        q_blit(scrHidden, 320, scrShown, 320, 320, 200, B_COPY, 0);
    else if (dueN)
        q_rects(dueList, dueN, scrHidden, scrShown);
    dueN = dueAll = 0;
}

/* drawStripToScreen (v < 7, DOS VGA: no render mode post-processing): the rectangle of the
 * virtual screen into the system screen: entries of the list, at most 4 KB each (a long blit
 * stops the 68000, interrupts included).  The text surface's composite over it is the next
 * step (it holds nothing yet: plat_drawChar draws nothing). */
static void drawStripToScreen(VirtScreen *vs, int x, int width, int top, int bottom)
{
    int y, height, rows;
    uint32_t src, dst;

    if (bottom <= top || top >= vs->h)
        return;
    if (width > vs->w - x)
        width = vs->w - x;
    if (top < 0)
        top = 0;                                 /* _screenTop is 0 before v7 */
    if (bottom > 200)
        bottom = 200;
    y = vs->topline + top;
    height = bottom - top;
    if (width <= 0 || height <= 0)
        return;
    if ((x | width) & 7)
        plat_error("drawStripToScreen: not whole strips");

    scr_begin();
    src = getPixels(vs, x, top);
    dst = mul16((uint32_t)y, 320) + (uint32_t)x;
    rows = mul16((uint32_t)width, (uint32_t)height) <= 4096 ? height : (int)div16(4096, (uint32_t)width);
    while (height > 0) {
        const int n = height < rows ? height : rows;
        volatile uint32_t *e;
        if (curN == SCR_RECTS) {                 /* full: queued, the GPU done with it, and */
            rects_flush();                       /* the next sync copies the whole screen */
            gq_drain();
            curN = pendFrom = 0;
            curAll = 1;
        }
        e = (volatile uint32_t *)(curList + (uint32_t)curN * 12);
        e[0] = src;
        e[1] = dst;
        e[2] = ((uint32_t)n << 16) | (uint32_t)width;
        curN++;
        blitStat[2][0]++;
        blitStat[2][1] += mul16((uint32_t)width, (uint32_t)n);
        src += mul16((uint32_t)n, 320);
        dst += mul16((uint32_t)n, 320);
        height -= n;
    }
}

static void updateDirtyScreen(int slot)
{
    VirtScreen *vs = &virtscr[slot];
    int i, w = 8, start = 0;

    if (vs->h == 0)
        return;
    for (i = 0; i < NUM_STRIPS; i++) {
        if (vs->bdirty[i]) {
            const int top = vs->tdirty[i];
            const int bottom = vs->bdirty[i];
            vs->tdirty[i] = vs->h;
            vs->bdirty[i] = 0;
            if (i != (NUM_STRIPS - 1) && vs->bdirty[i + 1] == bottom && vs->tdirty[i + 1] == top) {
                w += 8;
                continue;
            }
            drawStripToScreen(vs, start * 8, w, top, bottom);
            w = 8;
        }
        start = i + 1;
    }
}

/* ---- the palette ---------------------------------------------------------------------- */
static uint16_t clutStage[256];             /* the CLUT as updatePalette left it, RGB16 */
static uint8_t palRGB[768];                 /* the same in 8-bit RGB: its CRC is logged */
static int palDirty;

/* the Jaguar's RGB16: R 5 bits, B 5, G 6 */
static uint16_t rgb16(const uint8_t *c)
{
    return (uint16_t)(((c[0] >> 3) << 11) | ((c[2] >> 3) << 6) | (c[1] >> 2));
}

void plat_setPalette(int first, int num, const uint8_t *rgb)
{
    int i;
    for (i = 0; i < num; i++) {
        clutStage[first + i] = rgb16(rgb + 3 * i);
        palRGB[3 * (first + i) + 0] = rgb[3 * i + 0];
        palRGB[3 * (first + i) + 1] = rgb[3 * i + 1];
        palRGB[3 * (first + i) + 2] = rgb[3 * i + 2];
    }
    palDirty = 1;
}

/* setShadowPalette's search on the GPU (GQ_SHADOW, src/gpu_room.s gq_shadow: ScummVM's linear
 * scan).  Session 13: Sam & Max's totem deliveries call it every round, 176 targets against
 * 240 candidates; the 68000's buckets (palette.c shadow_buckets) took 0.47 s a call.  The 68000
 * scales the targets and packs both sides as r << 20 | g << 10 | b; a target out of 0..1023
 * (a scale the game never uses) leaves the whole call to the 68000.  The table is written by
 * the GPU: the queue drained before the 68000 goes on.  CHECKS bit 64: the 68000's search
 * too, each call compared on COM8. */
static uint32_t shadowCand[256], shadowTgt[256];

int plat_shadowMatch(const uint8_t *basepal, const uint8_t *pal, uint8_t *table, int redScale,
                     int greenScale, int blueScale, int startColor, int endColor, int count)
{
#if GPU_V5
    volatile uint32_t *q;
    const uint8_t *c;
    uint32_t *o = shadowTgt;
    int j;
    if (count <= 0 || count > 256 || endColor < startColor)
        return 0;
    for (j = 0; j < count; j++, pal += 3) {
        const int32_t r = ar_muls(pal[0] >> 2, redScale) >> 8;
        const int32_t gr = ar_muls(pal[1] >> 2, greenScale) >> 8;
        const int32_t b = ar_muls(pal[2] >> 2, blueScale) >> 8;
        if ((r | gr | b) & ~0x3FFL)
            return 0;
        *o++ = (uint32_t)r << 20 | (uint32_t)gr << 10 | (uint32_t)b;
    }
    for (o = shadowCand, c = basepal + startColor * 3, j = startColor; j <= endColor; j++, c += 3)
        *o++ = (uint32_t)(c[0] >> 2) << 20 | (uint32_t)(c[1] >> 2) << 10 | (uint32_t)(c[2] >> 2);
    q = slot();
    q[0] = GQ_SHADOW;
    q[1] = (uint32_t)shadowCand;
    q[2] = (uint32_t)(endColor - startColor + 1);
    q[3] = (uint32_t)startColor;
    q[4] = (uint32_t)shadowTgt;
    q[5] = (uint32_t)count;
    q[6] = (uint32_t)table;
    gq_commit();
    gq_drain();
    if (CHECKS & 64) {
        static uint8_t mine[256];
        static uint32_t calls;
        int diff = 0;
        shadow_buckets(basepal, pal - 3 * count, mine, redScale, greenScale, blueScale,
                       startColor, endColor, count);
        for (j = 0; j < count; j++)
            diff += mine[j] != table[j];
        jag_logf("shadow %u: %d %d %d %d-%d x%d: %d differ", (unsigned)++calls, redScale,
                 greenScale, blueScale, startColor, endColor, count, diff);
    }
    return 1;
#else
    return 0;
#endif
}

/* ---- the hand-over: what ScummVM's screen shows after drawDirtyScreenParts, the Jaguar hands
 * to the video interrupt there, in one piece: the system screen the copies went into (if any
 * did) and the CLUT updatePalette changed (if it did), with the queue's count at that moment
 * (NEXT_FENCE).  The interrupt takes it once the GPU has done that many commands: loads the
 * CLUT and shows the screen in the same vertical blank (src/main.s SetView), so a new room
 * never shows a frame in the old room's colours, and a frame never shows a copy the GPU has
 * not finished.  The 68000 does not wait for the GPU here. ---- */
static int traceChecks;                     /* the trace phase: CHECKS */
static uint32_t presentRound;               /* drawDirtyScreenParts calls: the loop round */
static uint32_t lastBb, lastZ, lastFb, lastSc;

static int cursor_hand(int force);

static void hand_over(void)
{
    const int swap = curN || curAll;
    const int cur = cursor_hand(0);         /* the cursor changed (image, shown, place)? */
    if (!swap && !palDirty && !cur)
        return;
    rects_flush();
    jag_wait_until(handover_taken, "hand-over: never taken");
    cursor_hand(1);
    HW32(NEXT_BUF) = swap ? scrHidden : scrShown;
    if (palDirty) {                         /* the interrupt loads ROOM_CLUT when it takes it */
        volatile uint32_t *clut = (volatile uint32_t *)ROOM_CLUT;
        const uint32_t *from = (const uint32_t *)clutStage;
        int i;
        for (i = 0; i < 128; i++)
            clut[i] = from[i];
    }
    /* 0: the palette as it is (session 4: the interrupt copied the 512 bytes at every take, its
     * mask up, ~9 half-lines a field when the rounds come every frame) */
    HW32(NEXT_CLUT) = palDirty ? ROOM_CLUT : 0;
    HW32(NEXT_FENCE) = gq_head();
    HW32(NEXT_SEQ) = HW32(NEXT_SEQ) + 1;
    if (palDirty && (traceChecks & 1))
        jag_logf("pal %u crc %x", (unsigned)presentRound, (unsigned)jag_crc(palRGB, 768));
    palDirty = 0;
    if (swap) {
        const uint32_t t = dueList;
        dueList = curList;
        curList = t;
        dueN = curN;
        dueAll = curAll;
        curN = curAll = pendFrom = 0;
        scrShown = scrHidden;
        scrHidden = scrHidden == SCREEN0 ? SCREEN1 : SCREEN0;
        scrSynced = 0;
    }
}

/* The trace phase's checks, as scumm_pc prints them after the round (tools/pal_crc.py): each
 * buffer's CRC32 when it changed, once the GPU has done everything queued.  At the round's
 * end (gfx_round_end), as the PC: v6's blast objects are drawn before the screen's update and
 * taken away after it (gfx.c drawDirtyScreenParts), so the front buffer differs in between. */
#if DUMP_AT
/* JMI_DUMPAT: rows of 320 bytes as 8 lines of 40 in hex, "D<k> <row> <part> <hex>" */
static void dump_rows(char k, const uint8_t *p, uint32_t pitch, uint32_t rows)
{
    static const char hx[] = "0123456789abcdef";
    char line[100];
    uint32_t y, part, i;
    for (y = 0; y < rows; y++, p += pitch)
        for (part = 0; part < 8; part++) {
            const uint8_t *q = p + part * 40;
            char *o = line + sprintf(line, "D%c %u %u ", k, (unsigned)y, (unsigned)part);
            for (i = 0; i < 40; i++) {
                *o++ = hx[q[i] >> 4];
                *o++ = hx[q[i] & 15];
            }
            *o = 0;
            jag_logf("%s", line);
        }
}
#endif

static void checks(uint32_t round)
{
    uint32_t c, y;
    const int rows = scumm_mainScreenHeight();
    if (!(traceChecks & 30))
        return;
    gq_drain();
#if DUMP_AT
    if (round == DUMP_AT) {
        jag_logf("dump: round %u, rows %d, camera %d", (unsigned)round, rows, g.camera.cur_x);
        dump_rows('s', (const uint8_t *)(scrShown ? scrShown : scrHidden), 320, 200);
        if (g.currentRoom && g.roomImage)
            dump_rows('b', (const uint8_t *)BACKBUF + g.mainXStart, roomP, (uint32_t)rows);
    }
#endif
    if ((traceChecks & 2) && g.currentRoom && g.roomImage) {
        /* the back buffer's window: 320 x the main screen, at the camera (scumm_pc --bbcrc;
         * csrc/scumm/checkhash.h, the four buffers' checks) */
        c = CHK_SEED;
        for (y = 0; y < (uint32_t)rows; y++)
            c = chk_hash(c, (const uint8_t *)BACKBUF + mul16(y, roomP) + g.mainXStart, 320);
        if (c != lastBb)
            jag_logf("bb %u crc %x", (unsigned)round, (unsigned)c);
        lastBb = c;
    }
    if ((traceChecks & 4) && g.currentRoom && g.roomImage && maskUsed) {
        /* the z-plane buffer, all of it initBGBuffers sized (scumm_pc --zcrc) */
        c = chk_hash(CHK_SEED, (const uint8_t *)MASKBUF, maskUsed);
        if (c != lastZ)
            jag_logf("z %u crc %x", (unsigned)round, (unsigned)c);
        lastZ = c;
    }
    if (traceChecks & 8) {
        /* the front buffer's window: the main virtual screen's rows from getPixels(0, 0),
         * 320 wide (scumm_pc --fbcrc) */
        const VirtScreen *vs = &virtscr[kMainVirtScreen];
        c = chk_hash(CHK_SEED, (const uint8_t *)getPixels(vs, 0, 0), mul16((uint32_t)vs->h, 320));
        if (c != lastFb)
            jag_logf("fb %u crc %x", (unsigned)round, (unsigned)c);
        lastFb = c;
    }
    if (traceChecks & 16) {
        /* the system screen the last hand-over showed (scumm_pc --sccrc) */
        c = chk_hash(CHK_SEED, (const uint8_t *)(scrShown ? scrShown : scrHidden), 320 * 200);
        if (c != lastSc)
            jag_logf("sc %u crc %x", (unsigned)round, (unsigned)c);
        lastSc = c;
    }
}

static void shadow_sweep(void);

void plat_drawDirtyScreenPartsOnly(void)
{
    updateDirtyScreen(kVerbVirtScreen);
    updateDirtyScreen(kTextVirtScreen);
    if (g.camera.last_x != g.camera.cur_x) {
        VirtScreen *vs = &virtscr[kMainVirtScreen];
        drawStripToScreen(vs, 0, vs->w, 0, vs->h);
        setDirtyRange(vs, vs->h, 0);
    } else {
        updateDirtyScreen(kMainVirtScreen);
    }
}

static int checksDue;                       /* a screen update since the round's checks */

void plat_drawDirtyScreenParts(void)
{
    plat_drawDirtyScreenPartsOnly();
    hand_over();
    checksDue = 1;
    shadow_sweep();
    presentRound++;
}

void gfx_round_end(void)
{
    if (checksDue) {
        checksDue = 0;
        checks(presentRound - 1);
    }
}

/* the v6 blast objects' BOMP (gfx.c bomp_lines): the 68000 walks the lines (the y scale, the
 * clipping), the GPU draws each one into FRONTBUF (GQ_BOMP, src/gpu_room.s gq_bomp: the runs
 * decoded, the x scale, 255 transparent), in the queue's order.  Session 7: the 68000 drew
 * them itself, 0.8 s a round in the intro.  The x scale's bits go to the GPU in a ring of 8
 * (a slot reused once the GPU has passed the last line that read it).  A shadow (never seen
 * in Sam & Max's runs) stays the 68000's, once the queue is done. */
#define BOMP_RING 8
static uint8_t bompScale[BOMP_RING][64] __attribute__((aligned(4)));
static uint32_t bompMark[BOMP_RING];
static uint8_t bompBusy[BOMP_RING];
static uint32_t bompSlot;
static int bomp_slot_free(void)
{
    if (bompBusy[bompSlot] && gq_passed(bompMark[bompSlot]))
        bompBusy[bompSlot] = 0;
    return !bompBusy[bompSlot];
}

static void bomp_gpuLine(void *ctx, const uint8_t *runs, uint8_t *row, int srcw, int clipLeft,
                         int clipRight, const uint8_t *scalingX)
{
    volatile uint32_t *c = slot();
    (void)ctx;
    c[0] = GQ_BOMP;
    c[1] = (uint32_t)runs;
    c[2] = (uint32_t)row;
    c[3] = (uint32_t)srcw;
    c[4] = (uint32_t)clipLeft;
    c[5] = (uint32_t)clipRight;
    c[6] = (uint32_t)scalingX;
    gq_commit();
    if (scalingX) {
        bompMark[bompSlot] = gq_head();
        bompBusy[bompSlot] = 1;
    }
}

void plat_drawBomp(const uint8_t *src, int srcw, int srch, int x, int y, int scaleX, int scaleY,
                   int shadowMode)
{
    VirtScreen *vs = &virtscr[kMainVirtScreen];
    uint8_t *win = (uint8_t *)getPixels(vs, 0, 0);
    if (shadowMode) {
        gq_drain();
        bomp_draw(win, vs->pitch, vs->w, vs->h, src, srcw, srch, x, y, scaleX, scaleY,
                  shadowMode);
        return;
    }
    bompSlot = (bompSlot + 1) & (BOMP_RING - 1);
    jag_wait_until(bomp_slot_free, "BOMP: the GPU does not pass a scale table");
    bomp_lines(win, vs->pitch, vs->w, vs->h, src, srcw, srch, x, y, scaleX, scaleY,
               bompScale[bompSlot], bomp_gpuLine, 0);
}

/* o6_getPixel and kernelGetFunctions 113: a virtual screen's pixel (vs->getPixels: the main
 * screen's is FRONTBUF's, ScummVM's layout) once the GPU has done the queue */
int plat_virtPixel(int virt, int x, int y)
{
    gq_drain();
    return HW8(getPixels(&virtscr[virt], x, y));
}

/* clearCharsetMask (kernelSetFunctions 110): the z-plane buffer's first plane zeroed, by the
 * Blitter in the queue's order (the GPU's GQ_MASK writes before it stay before it) */
void plat_clearCharsetMask(void)
{
    if (maskItem)
        q_blit(MASKBUF, 40, 0, 0, 40, (int)(maskItem / 40), B_FILL, 0);
}

/* grabCursor: a rectangle of a virtual screen (vs->getBasePtr, no xstart), once the GPU has
 * done the queue */
void plat_readVirtScreen(int virt, int x, int y, int w, int h, uint8_t *dst)
{
    const VirtScreen *vs = &virtscr[virt];
    const uint8_t *src;
    gq_drain();
    src = (const uint8_t *)getBasePtr(vs, x, y);
    for (; h > 0; h--) {
        memcpy(dst, src, (size_t)w);
        dst += w;
        src += vs->pitch;
    }
}

static uint32_t curBuf;                     /* (the cursor's, below) */
static void gpuTables(void);
static inline int stripHeader(int codec);

/* useIm01Cursor: an object's strip image (not a BOMP) as the cursor.  ScummVM draws it into the
 * main screen's corner over a box of 0xFF (a transparent strip leaves it), grabs it and puts
 * the corner back; here the GPU decodes the strips (GQ_STRIP, no front copy) into the CURSORn
 * buffer neither shown nor handed over (40 x 32, pitch CUR_W), which the next hand-over
 * rewrites anyway (the Sam & Max golf course's cursor) */
void plat_useIm01Cursor(const uint8_t *im, int w, int h, uint8_t *dst)
{
    const uint32_t view = HW32(VIEW_CUR);
    const uint8_t *smap = findResource(MKTAG('S','M','A','P'), im), *src;
    uint32_t b = CURSOR0;
    int k, smapLen;
    if (!smap || w <= 0 || h <= 0 || w > (int)CUR_W || h > (int)CUR_H || (w & 7))
        plat_error("useIm01Cursor: no SMAP, or larger than the OP's cursor");
    if (b == view || b == curBuf)
        b = CURSOR1;
    if (b == view || b == curBuf)
        b = CURSOR2;
    q_blit(b, CUR_W, 0, 0, w, h, B_FILL, 0xFF);
    gpuTables();
    smapLen = (int)rd32be(smap + 4);
    for (k = 0; k < w / 8; k++) {
        volatile uint32_t *c;
        int offset = -1;
        if (k * 4 + 8 < smapLen)
            offset = (int)rd32(smap + k * 4 + 8);
        if (offset < 0 || offset > smapLen - 1)
            plat_error("useIm01Cursor: strip out of range");
        c = slot();
        c[0] = GQ_STRIP;
        c[1] = (uint32_t)(smap + offset + 1);
        c[2] = (uint32_t)stripHeader(smap[offset]);
        c[3] = b + (uint32_t)k * 8;
        c[4] = CUR_W;
        c[5] = (uint32_t)h;
        c[6] = 0;
        c[7] = 0;
        gq_commit();
    }
    gq_drain();
    src = (const uint8_t *)b;
    for (k = 0; k < h; k++) {
        memcpy(dst, src, (size_t)w);
        dst += w;
        src += CUR_W;
    }
}

/* a banner's waitForTimer: what drawDirtyScreenParts and updateDirtyScreen put in the system
 * screen, and the cursor, shown now (not a round: no checks) */
void gfx_present(void)
{
    hand_over();
    if (traceChecks & 16) {                 /* the screen shown (scumm_pc --sccrc: "banner") */
        gq_drain();
        jag_logf("banner %u crc %x", (unsigned)presentRound,
                 (unsigned)chk_hash(CHK_SEED, (const uint8_t *)(scrShown ? scrShown : scrHidden),
                                    320 * 200));
    }
}

/* ---- the message banner (gfx_gui.cpp saveSurfacesPreGUI / restoreSurfacesPostGUI, gfx.cpp
 * drawPixel), Blitter copies in the queue's order like every other.  The engine is paused
 * while a banner is up: drawPixel's few hundred pixels are the 68000's own, written once the
 * GPU has done everything queued before them (gq_drain). ---- */
static int guiTextClean;                    /* textClean when the surfaces were kept */
/* where they are kept: GUI_MAIN / GUI_VERB / GUI_TEXT on a cartridge; on the CD title (no DRAM
 * of their own) a block of the cache while the banner is up (heap_scratch, as a save's bytes:
 * the engine stands still meanwhile), freed once the GPU has copied them back (session 10:
 * the pause banner stopped the first play-through) */
#define GUI_SURF ((uint32_t)SCR_W * 200)
static uint32_t guiMain, guiVerb, guiText;

void plat_saveSurfacesPreGUI(void)
{
    VirtScreen *m = &virtscr[kMainVirtScreen], *v = &virtscr[kVerbVirtScreen];
    if (GUI_MAIN_SIZE) {
        guiMain = GUI_MAIN;
        guiVerb = GUI_VERB;
        guiText = GUI_TEXT;
    } else {
        uint8_t *p = heap_scratch(3 * GUI_SURF + 64);
        if (!p)
            plat_error("a banner: no room in the cache for its surfaces");
        guiMain = ((uint32_t)p + 63) & ~63UL;
        guiVerb = guiMain + GUI_SURF;
        guiText = guiVerb + GUI_SURF;
    }
    /* the main screen's rows from getBasePtr(xstart, y), 320 each: one run of the 320-pitch
     * buffer from xstart (a wide room wraps into the next row there, as ScummVM's does) */
    q_blit(guiMain, 320, getPixels(m, 0, 0), 320, m->w, m->h, B_COPY, 0);
    q_blit(guiVerb, 320, getBasePtr(v, 0, 0), 320, v->pitch, v->h, B_COPY, 0);
    q_blit(guiText, 320, TEXTSURF, 320, 320, 200, B_COPY, 0);
    guiTextClean = textClean;
    /* the text surface stamped on the main screen, where it is not CHARSET_MASK_TRANSPARENCY:
     * its row y onto the main screen's row y (x < pitch, y < h), at xstart + x wrapped */
    if (!textClean)
        q_blit(getPixels(m, 0, 0), 320, TEXTSURF, 320, 320, m->h, B_TEXT,
               CHARSET_MASK_TRANSPARENCY);
}

void plat_restoreSurfacesPostGUI(void)
{
    VirtScreen *m = &virtscr[kMainVirtScreen], *v = &virtscr[kVerbVirtScreen];
    q_blit(TEXTSURF, 320, guiText, 320, 320, 200, B_COPY, 0);
    textClean = guiTextClean;
    q_blit(getPixels(m, 0, 0), 320, guiMain, 320, m->w, m->h, B_COPY, 0);
    setDirtyRange(m, 0, m->h);
    q_blit(getBasePtr(v, 0, 0), 320, guiVerb, 320, v->pitch, v->h, B_COPY, 0);
    setDirtyRange(v, 0, v->h);
    if (!GUI_MAIN_SIZE) {
        gq_drain();                         /* the copies done before the cache has it back */
        heap_scratchFree();
    }
}

void plat_fillVirtScreen(int virt, int color)
{
    VirtScreen *vs = &virtscr[virt];
    q_blit(getBasePtr(vs, 0, 0), 320, 0, 0, vs->w, vs->h, B_FILL, color);
}

void plat_drawPixel(int virt, int x, int y, int color)
{
    gq_drain();
    HW8(getPixels(&virtscr[virt], x, y)) = (uint8_t)color;
}

void plat_setDirtyRange(int virt, int top, int bottom)
{
    setDirtyRange(&virtscr[virt], top, bottom);
}

void plat_updateDirtyScreen(int virt)
{
    updateDirtyScreen(virt);
}

/* ---- the room and object images (Gdi) -------------------------------------------------- */
static uint32_t tabGen;                     /* the roomPaletteGen the GPU's tables hold */
static int tabValid;

/* initBGBuffers: a new room.  Its back buffer in ScummVM's layout, as FRONTBUF and MASKBUF:
 * pitch 320 (the screen's), room pixel (X, Y) at Y * 320 + X, so a wide room wraps into the
 * next row (session 8: until then the room's own pitch; a transparent pixel of a room strip,
 * codecs 124-128 in Sam & Max's Escher room 37, keeps what an earlier strip wrote 320 pixels
 * to the left one row down, and only this layout has the same byte there).  Cleared only by
 * initVirtScreen, as ScummVM's.  The z-plane buffer cleared as ScummVM's initBGBuffers does,
 * once the GPU has done the old room's commands. */
void plat_initBGBuffers(int height)
{
    uint32_t field = 0, rows;
    (void)height;
    roomW = (uint32_t)g.roomWidth;
    roomH = (uint32_t)g.roomHeight;
    roomP = blit_pitch(320, &field);
    rows = roomH > 200 ? roomH : 200;
    if (roomP != 320 || (rows + 4) * 320 > BACKBUF_SIZE || roomW > 320 * 5 || (roomW & 7))
        plat_error("initBGBuffers: the room does not fit the back buffer");
    roomFlags = F_PIXEL8 | (field << 9);
    maskItem = (roomH + 4) * 40;
    maskUsed = (uint32_t)g.numZBuffer * maskItem;
    if (g.numZBuffer < 1 || maskUsed > MASKBUF_SIZE)
        plat_error("initBGBuffers: the z-planes do not fit MASKBUF");
    gq_drain();
    {
        volatile uint32_t *m = (volatile uint32_t *)MASKBUF;
        uint32_t n = (maskUsed + 3) / 4;
        while (n--)
            *m++ = 0;
    }
}

/* writeRoomColor's _roomPalette: the GPU's tables, rewritten (once the GPU is done with
 * them) when it changed (g.roomPaletteGen: a 256-byte memcmp per call cost the 68000 ~18
 * half-lines) */
static void gpuTables(void)
{
#if GPU_V5
    /* v5: _roomPalette is the identity (src/gpu_room.s GPU_V5): the GPU is told the room's
     * _transparentColor (TRNS) instead */
    if (!tabValid || tabGen != (uint32_t)g.transparentColor) {
        volatile uint32_t *c = slot();
        tabGen = (uint32_t)g.transparentColor;
        tabValid = 1;
        c[0] = GQ_TABLES;
        c[1] = tabGen;
        gq_commit();
    }
#else
    if (!tabValid || tabGen != g.roomPaletteGen) {
        int i;
        volatile uint32_t *tab = (volatile uint32_t *)GQ_COLTAB;   /* longs: the GPU reads its local RAM 32 bits at a time */
        volatile uint32_t *c;
        gq_drain();
        for (i = 0; i < 256; i++)
            tab[i] = g.roomPalette[i];
        tab[255] |= 0x100;                      /* _transparentColor: not written by a
                                                   transparent strip */
        tabGen = g.roomPaletteGen;
        tabValid = 1;
        c = slot();
        c[0] = GQ_TABLES;
        c[1] = GQ_COLTAB;
        gq_commit();
    }
#endif
}

/* GQ_STRIP's header for a strip's codec byte: bits 0-7 codec % 10 (no division: libgcc's
 * would cost the 68000 a call), bit 8 vertical, bit 9 transparent */
static inline int stripHeader(int codec)
{
    if (codec >= 14 && codec <= 18)
        return (codec - 10) | 0x100;
    if (codec >= 24 && codec <= 28)
        return codec - 20;
    if (codec >= 34 && codec <= 38)
        return (codec - 30) | 0x100 | 0x200;
    if (codec >= 44 && codec <= 48)
        return (codec - 40) | 0x200;
#if GPU_V5
    /* bit 10 MAJMIN (drawStripComplex), bit 11 RAW256 (8 bits a pixel) */
    if (codec >= 64 && codec <= 68)
        return (codec - 60) | 0x400;
    if (codec >= 104 && codec <= 108)
        return (codec - 100) | 0x400;
    if (codec >= 84 && codec <= 88)
        return (codec - 80) | 0x400 | 0x200;
    if (codec >= 124 && codec <= 128)
        return (codec - 120) | 0x400 | 0x200;
    if (codec == 1)
        return 8 | 0x800;
#endif
    plat_error("drawBitmap: a codec the GPU does not decode");
    return 0;
}

/* Gdi::drawBitmap on the main virtual screen: the same strips ScummVM draws (its clipping to
 * the visible ones), each decoded into the back buffer (GQ_STRIP), copied into the front
 * buffer (or cleared there, the lights off), its z-planes into the mask buffer (GQ_MASK) */
void plat_drawBitmap(const uint8_t *ptr, int x, int y, int width, int height,
                     int stripnr, int numstrip, int flag)
{
    VirtScreen *vs = &virtscr[kMainVirtScreen];
    int sx, limit, k, i;
    const int xstart = g.mainXStart;
    const int numzbuf = g.numZBuffer;
    const int lightsOn = isLightOn();
    const uint8_t *zplane[4];
    const uint8_t *zoffs[4];                    /* each plane's LE16 offset of this strip */
    uint32_t zrow[4];                           /* each plane's row y in the mask buffer */
    uint32_t backRow, frontRow;                 /* row y of the back and front buffers */
    int smapLen;
    const uint32_t backFlags = roomFlags | (lightsOn ? 0 : 1);   /* GQ_STRIP +28 */
    const int v5 = !(g.game->features & GF_SMALL_HEADER);
    (void)width;

    if (!ptr || height <= 0)
        plat_error("drawBitmap: no image");
    if ((flag & DB_DRAW_MASK_ON_ALL) && !v5)
        plat_error("decodeMask: dbDrawMaskOnAll in a v4 game");
    /* getZPlanes: GF_SMALL_HEADER, plane 1 at the LE32 after the image, the next ones chained
     * by their LE16 sizes; v5, the SMAP and the ZP01.. blocks inside the IMnn block.  world.c
     * counts at most 4 */
    if (numzbuf < 1 || numzbuf > 4)
        plat_error("drawBitmap: numZBuffer");
    if (v5) {
        zplane[0] = findResource(MKTAG('S','M','A','P'), ptr);
        if (!zplane[0])
            plat_error("drawBitmap: no SMAP");
        for (i = 1; i < numzbuf; i++)
            zplane[i] = findResource(MKTAG('Z','P','0','0' + i), ptr);
    } else {
        zplane[0] = ptr;
        if (numzbuf > 1) {
            zplane[1] = ptr + rd32(ptr);
            for (i = 2; i < numzbuf; i++)
                zplane[i] = zplane[i - 1] + rd16(zplane[i - 1]);
        }
    }
    if ((uint32_t)(y + height) > ((roomH > 200 ? roomH : 200)) || y + height > vs->h + 4)
        plat_error("drawBitmap: below the buffer");
    sx = x - xstart / 8;
    if (sx < 0) {
        numstrip -= -sx;
        x += -sx;
        stripnr += -sx;
        sx = 0;
    }
    limit = ((int)roomW > vs->w ? (int)roomW : vs->w) / 8 - x;
    if (limit > numstrip)
        limit = numstrip;
    if (limit > NUM_STRIPS - sx)
        limit = NUM_STRIPS - sx;
    if (limit <= 0)
        return;

    gpuTables();
    if ((flag & DB_DRAW_MASK_ON_ALL) && (numzbuf < 2 || !zplane[1]))
        plat_error("decodeMask: dbDrawMaskOnAll without a z-plane");
    zrow[0] = MASKBUF + (uint32_t)y * 40;       /* plane 0: dbDrawMaskOnAll's only */
    for (i = 1; i < numzbuf; i++) {
        /* the strip's LE16 offset: after the plane's LE16 size (v4), its block header (v5) */
        zoffs[i] = zplane[i] ? zplane[i] + (v5 ? 8 : 2) + stripnr * 2 : 0;
        zrow[i] = MASKBUF + (uint32_t)i * maskItem + (uint32_t)y * 40;
    }

    /* v4: the LE32 length, one LE32 offset per strip from the image; v5, the SMAP block's
     * header, then the offsets (from the block's start) */
    if (v5) {
        ptr = zplane[0];
        smapLen = (int)rd32be(ptr + 4);
    } else {
        smapLen = (int)rd32(ptr);
    }
    backRow = BACKBUF + mul16((uint32_t)y, roomP);
    frontRow = getBasePtr(vs, 0, y);
    for (k = 0; k < limit; ++k, ++stripnr, ++sx, ++x) {
        int offset = -1, hdr;
        const uint8_t *st;
        volatile uint32_t *c;
        nStrip++;
        if (y < vs->tdirty[sx])
            vs->tdirty[sx] = y;
        if (y + height > vs->bdirty[sx])
            vs->bdirty[sx] = y + height;
        if (v5) {
            if (stripnr * 4 + 8 < smapLen)
                offset = (int)rd32(ptr + stripnr * 4 + 8);
        } else if (stripnr * 4 + 4 < smapLen) {
            offset = (int)rd32(ptr + stripnr * 4 + 4);
        }
        if (offset < 0 || offset > smapLen - 1) {
            jag_logf("drawStrip: room %d (%u wide), %s %d, state %d, strip %d of %d (smapLen %d), x %d y %d "
                     "h %d, numstrip %d, camera %d, xstart %d",
                     g.currentRoom, (unsigned)roomW, (flag & DB_OBJECT_MODE) ? "object" : "the room",
                     g.drawingObject, g.drawingObject ? getState(g.drawingObject) : 0,
                     stripnr, (int)((rd32(ptr + 4) - 4) / 4), smapLen, x, y, height, numstrip,
                     g.camera.cur_x, xstart);
            plat_error("drawStrip: screen strip out of range");
        }
        st = ptr + offset;
        hdr = stripHeader(st[0]);
        /* the strip into the back buffer, then (the GPU, once decoded) into the front
         * buffer at getBasePtr(x * 8, y): copy8Col, or clear8Col with the lights off */
        c = slot();
        c[0] = GQ_STRIP;
        c[1] = (uint32_t)(st + 1);
        c[2] = (uint32_t)hdr;
        c[3] = backRow + (uint32_t)x * 8;
        c[4] = roomP;
        c[5] = (uint32_t)height;
        c[6] = frontRow + (uint32_t)x * 8;
        c[7] = backFlags;
        gq_commit();
        blitStat[1][0]++;
        blitStat[1][1] += (uint32_t)height * 8;
        /* decodeMask: each z-plane's strip into the mask buffer (the GPU keeps the order).
         * A transparent strip of an image drawn with DB_ALLOW_MASK_OR is ORed over what is
         * there, and an empty one leaves it; otherwise copied, an empty strip as zeros. */
        /* dbDrawMaskOnAll (Sam & Max: the inventory box, the talk icons): the object's one mask
         * (ZP01) on every plane, 0 included, so that it masks every actor; ScummVM reads its
         * strip offset even when it is 0 */
        for (i = (flag & DB_DRAW_MASK_ON_ALL) ? 0 : 1; i < numzbuf; i++) {
            const int orMode = (hdr & 0x200) && (flag & DB_ALLOW_MASK_OR);
            unsigned offs;
            const uint32_t dst = zrow[i] + (uint32_t)x;
            if (flag & DB_DRAW_MASK_ON_ALL) {
                offs = zoffs[1][0] | (zoffs[1][1] << 8);
                if (i == numzbuf - 1)
                    zoffs[1] += 2;
                c = slot();
                c[0] = GQ_MASK;
                c[1] = (uint32_t)(zplane[1] + offs);
                if (orMode) {
                    c[2] = dst & ~3UL;
                    c[3] = 0xFF000000UL >> ((dst & 3) * 8);
                } else {
                    c[2] = dst;
                    c[3] = 0;
                }
                c[4] = (uint32_t)height;
                gq_commit();
                continue;
            }
            if (!zoffs[i])                      /* v5: a plane the image lacks */
                continue;
            offs = zoffs[i][0] | (zoffs[i][1] << 8);
            zoffs[i] += 2;
            if (!offs && orMode)
                continue;
            c = slot();
            c[0] = GQ_MASK;
            c[1] = offs ? (uint32_t)(zplane[i] + offs) : 0;
            if (orMode) {                       /* the long that holds the byte, its lane */
                c[2] = dst & ~3UL;
                c[3] = 0xFF000000UL >> ((dst & 3) * 8);
            } else {
                c[2] = dst;
                c[3] = 0;
            }
            c[4] = (uint32_t)height;
            gq_commit();
        }
    }
}

/* drawVerbBitmap's Gdi::drawBitmap: the z-buffer disabled (no z-planes), the screen with one
 * buffer (each strip decoded straight into its pixels, GQ_STRIP's +24 0: no front copy).  The
 * verb, text and front buffers all hold 200 rows: ScummVM only warns below the screen. */
void plat_drawBitmapVirt(int virt, const uint8_t *ptr, int x, int y, int width, int height,
                         int stripnr, int numstrip, int flag)
{
    VirtScreen *vs = &virtscr[virt];
    const uint8_t *smap;
    int sx, limit, k, smapLen;
    uint32_t row;
    (void)width; (void)flag;

    if (!ptr || height <= 0)
        plat_error("drawBitmap: no image");
    if (g.game->features & GF_SMALL_HEADER)
        smap = ptr;
    else if (!(smap = findResource(MKTAG('S','M','A','P'), ptr)))
        plat_error("drawBitmap: no SMAP");
    if (y < 0 || y + height > 200)
        plat_error("drawBitmapVirt: below the buffer");
    sx = x - vs_xstart(vs) / 8;
    if (sx < 0) {
        numstrip -= -sx;
        x += -sx;
        stripnr += -sx;
        sx = 0;
    }
    limit = (g.roomWidth > vs->w ? g.roomWidth : vs->w) / 8 - x;
    if (limit > numstrip)
        limit = numstrip;
    if (limit > NUM_STRIPS - sx)
        limit = NUM_STRIPS - sx;
    if (limit <= 0)
        return;
    gpuTables();
    if (g.game->features & GF_SMALL_HEADER)
        smapLen = (int)rd32(smap);
    else
        smapLen = (int)rd32be(smap + 4);
    row = getPixels(vs, 0, y);
    for (k = 0; k < limit; ++k, ++stripnr, ++sx, ++x) {
        int offset = -1;
        const uint8_t *st;
        volatile uint32_t *c;
        if (y < vs->tdirty[sx])
            vs->tdirty[sx] = y;
        if (y + height > vs->bdirty[sx])
            vs->bdirty[sx] = y + height;
        if (!(g.game->features & GF_SMALL_HEADER)) {
            if (stripnr * 4 + 8 < smapLen)
                offset = (int)rd32(smap + stripnr * 4 + 8);
        } else if (stripnr * 4 + 4 < smapLen) {
            offset = (int)rd32(smap + stripnr * 4 + 4);
        }
        if (offset < 0 || offset > smapLen - 1)
            plat_error("drawStrip: screen strip out of range");
        st = smap + offset;
        c = slot();
        c[0] = GQ_STRIP;
        c[1] = (uint32_t)(st + 1);
        c[2] = (uint32_t)stripHeader(st[0]);
        c[3] = row + (uint32_t)x * 8;
        c[4] = (uint32_t)vs->pitch;
        c[5] = (uint32_t)height;
        c[6] = 0;
        c[7] = 0;
        gq_commit();
    }
}

/* Gdi::resetBackground: an actor's strips back from the background, nstrips side by side in
 * one blit (each strip's dirty rows as ScummVM's) */
void plat_resetBackground(int top, int bottom, int strip, int nstrips)
{
    VirtScreen *vs = &virtscr[kMainVirtScreen];
    uint32_t x;
    int numLinesToProcess, k;

    nReset++;
    if (top < 0)
        top = 0;
    if (bottom > vs->h)
        bottom = vs->h;
    if (top >= bottom)
        return;
    if (strip < 0 || nstrips < 1 || strip + nstrips > NUM_STRIPS)
        plat_error("resetBackground: strip");
    for (k = strip; k < strip + nstrips; k++) {
        if (top < vs->tdirty[k])
            vs->tdirty[k] = top;
        if (bottom > vs->bdirty[k])
            vs->bdirty[k] = bottom;
    }

    x = (uint32_t)(strip + vs_xstart(vs) / 8) * 8;
    numLinesToProcess = bottom - top;
    if (isLightOn())
        q_blit(getBasePtr(vs, (int)x, top), 320, BACKBUF + mul16((uint32_t)top, roomP) + x, roomP,
               8 * nstrips, numLinesToProcess, B_COPY, 0);
    else
        q_blit(getBasePtr(vs, (int)x, top), 320, 0, 0, 8 * nstrips, numLinesToProcess, B_FILL, 0);
}

/* restoreBackground, the pixels: the logic has found the virtual screen, clipped the
 * rectangle to it (its own coordinates, right and bottom exclusive) and marked it.  The text
 * surface's part (cleared where the main screen is restored) comes with the text. */
void plat_restoreBackground(int virt, int left, int top, int right, int bottom, int backColor)
{
    VirtScreen *vs = &virtscr[virt];
    const int width = right - left, height = bottom - top;

    if (width <= 0 || height <= 0)
        return;
    if (vs->hasTwoBuffers && g.currentRoom != 0 && isLightOn()) {
        q_blit(getPixels(vs, left, top), (uint32_t)vs->pitch, getBackPixels(vs, left, top), roomP,
               width, height, B_COPY, 0);
        if (vs->number == kMainVirtScreen && text_hasMask())   /* (the screen's own y: ScummVM's) */
            q_blit(TEXTSURF + mul16((uint32_t)top, 320) + (uint32_t)left, 320, 0, 0,
                   width, height, B_FILL, CHARSET_MASK_TRANSPARENCY);
    } else
        q_blit(getPixels(vs, left, top), (uint32_t)vs->pitch, 0, 0, width, height, B_FILL, backColor);
}

/* restoreCharsetBg, the pixels: over the room nothing (the screen is redrawn from the buffers
 * the logic marked); a screen without a background is cleared; the text surface cleared. */
void plat_restoreCharsetBg(int virt)
{
    VirtScreen *vs = &virtscr[virt];
    if (vs->hasTwoBuffers && g.currentRoom != 0 && isLightOn()) {
        if (vs->number != kMainVirtScreen)
            plat_error("restoreCharsetBg: two buffers on a screen other than the main one");
    } else {
        q_blit(getPixels(vs, 0, 0), (uint32_t)vs->pitch, 0, 0, vs->pitch, vs->h, B_FILL, 0);
    }
    if (vs->hasTwoBuffers)
        text_clear();
}

/* drawBox: the fill (o5_drawBox) */
void plat_drawBox(int x, int y, int x2, int y2, int color)
{
    VirtScreen *vs;
    int width, height, t;

    if ((vs = findVirtScreen(y)) == 0)
        return;
    if (x > x2) { t = x; x = x2; x2 = t; }
    if (y > y2) { t = y; y = y2; y2 = t; }
    x2++;
    y2++;
    y -= vs->topline;
    y2 -= vs->topline;
    if (x < 0)
        x = 0;
    else if (x >= vs->w)
        return;
    if (x2 < 0)
        return;
    else if (x2 > vs->w)
        x2 = vs->w;
    if (y < 0)
        y = 0;
    else if (y > vs->h)
        return;
    if (y2 < 0)
        return;
    else if (y2 > vs->h)
        y2 = vs->h;
    width = x2 - x;
    height = y2 - y;
    if (width <= 0 || height <= 0)
        return;

    markRectAsDirty(vs->number, x, x2, y, y2, 0);
    if (color == -1) {
        if (vs->number != kMainVirtScreen)
            plat_error("can only copy bg to main window");
        q_blit(getPixels(vs, x, y), (uint32_t)vs->pitch, getBackPixels(vs, x, y), roomP,
               width, height, B_COPY, 0);
        if (text_hasMask())
            q_blit(TEXTSURF + mul16((uint32_t)y, 320) + (uint32_t)x, 320, 0, 0,
                   width, height, B_FILL, CHARSET_MASK_TRANSPARENCY);
    } else {
        q_blit(getPixels(vs, x, y), (uint32_t)vs->pitch, 0, 0, width, height, B_FILL, color);
    }
}

/* ---- effects --------------------------------------------------------------------------- */
typedef struct {
    uint8_t numOfIterations;
    int8_t deltaTable[16];
    uint8_t stripTable[16];
} TransitionEffect;

static const TransitionEffect transitionEffects[6] = {
    { 13, { 1, 1, -1, 1,  -1, 1, -1, -1,  1, -1, -1, -1,  1, 1, 1, -1 },
          { 0, 0, 39, 0,  39, 0, 39, 24,  0, 24, 39, 24,  0, 0, 0, 24 } },
    { 25, { 0, 1, 2, 1,  2, 0, 2, 1,  2, 0, 2, 1,  0, 0, 0, 0 },
          { 0, 0, 0, 0,  0, 0, 0, 0,  1, 0, 1, 0,  255, 0, 0, 0 } },
    { 25, { -2, -1, 0, -1,  -2, -1, -2, 0,  -2, -1, -2, 0,  0, 0, 0, 0 },
          { 39, 24, 39, 24,  39, 24, 39, 24,  38, 24, 38, 24,  255, 0, 0, 0 } },
    { 25, { 0, -1, -2, -1,  -2, 0, -2, -1,  -2, 0, -2, -1,  0, 0, 0, 0 },
          { 0, 24, 39, 24,  39, 0, 39, 24,  38, 0, 38, 24,  255, 0, 0, 0 } },
    { 9,  { -1, -1, 1, -1,  -1, 1, 1, 1,  -1, -1, -1, 1,  1, -1, 1, 1 },
          { 7, 7, 32, 7,  7, 8, 32, 8,  7, 8, 7, 8,  32, 7, 32, 8 } },
    { 16, { 2, 0, 2, 0,  2, 0, 2, 0,  0, 0, 0, 0,  0, 0, 0, 0 },
          { 0, 0, 0, 15,  1, 0, 1, 15,  255, 0, 0, 0,  255, 0, 0, 0 } },
};

/* transitionEffect: 8x8 blocks of the main screen copied in the effect's order.  ScummVM
 * shows the screen at the end of each iteration (waitForTimer): not yet here (the effects'
 * step), so the effect's last picture is shown at the round's hand-over. */
static void transitionEffect(int a)
{
    int delta[16], tab_2[16];
    int i, j, bottom, l, t, r, b;
    const int height = virtscr[kMainVirtScreen].h < 200 ? virtscr[kMainVirtScreen].h : 200;
    const int numOfIterations = transitionEffects[a].numOfIterations;
    VirtScreen *vs = &virtscr[kMainVirtScreen];

    for (i = 0; i < 16; i++) {
        delta[i] = transitionEffects[a].deltaTable[i];
        j = transitionEffects[a].stripTable[i];
        if (j == 24)
            j = height / 8 - 1;
        tab_2[i] = j;
    }
    bottom = height / 8;
    for (j = 0; j < numOfIterations; j++) {
        for (i = 0; i < 4; i++) {
            l = tab_2[i * 4];
            t = tab_2[i * 4 + 1];
            r = tab_2[i * 4 + 2];
            b = tab_2[i * 4 + 3];
            if (t == b) {
                while (l <= r) {
                    if (l >= 0 && l < NUM_STRIPS && t < bottom) {
                        vs->tdirty[l] = t * 8;
                        vs->bdirty[l] = (b + 1) * 8;
                    }
                    l++;
                }
            } else {
                if (l < 0 || l >= NUM_STRIPS || b <= t)
                    continue;
                if (b > bottom)
                    b = bottom;
                if (t < 0)
                    t = 0;
                vs->tdirty[l] = t * 8;
                vs->bdirty[l] = (b + 1) * 8;
            }
            updateDirtyScreen(kMainVirtScreen);
        }
        for (i = 0; i < 16; i++)
            tab_2[i] += delta[i];
    }
}

void plat_fadeIn(int effect)
{
    switch (effect) {
    case 0:
    case 129:
        break;
    case 1: case 2: case 3: case 4: case 5: case 6:
        setDirtyRange(&virtscr[kMainVirtScreen], 0, 0);
        transitionEffect(effect - 1);
        break;
    case 128: case 134: case 135:            /* dissolveEffect: the logic's order, plat_dissolve */
        break;
    case 130: case 131: case 132: case 133:
        /* scrollEffect (v5, v6; FOA's balloon, session 5): as transitionEffect here, its steps
         * are not shown yet; the main screen stays dirty and the round's hand-over shows the
         * new picture, the one the PC's screen has after the round */
        break;
    default:
        plat_error("fadeIn: effect not done yet");
    }
}

void plat_fadeOut(int effect, int run)
{
    VirtScreen *vs = &virtscr[kMainVirtScreen];
    setDirtyRange(vs, 0, 0);
    if (!run)
        return;
    q_blit(getPixels(vs, 0, 0), 320, 0, 0, 320, vs->h, B_FILL, 0);
    switch (effect) {
    case 1: case 2: case 3: case 4: case 5: case 6:
        transitionEffect(effect - 1);
        break;
    case 129:
        setDirtyRange(vs, 0, vs->h);
        updateDirtyScreen(kMainVirtScreen);
        break;
    case 128: case 134: case 135:            /* dissolveEffect: plat_dissolve */
        break;
    default:
        plat_error("fadeOut: effect not done yet");
    }
}

/* ---- dissolveEffect: the logic draws the order from the game's random source (DISSOLVE, in
 * DRAM: up to 320 x 200 entries); here, as the other effects so far, its last picture only:
 * every block copied once, so the whole main screen through drawStripToScreen (a width that
 * is a multiple of 4: the text composited), or straight to the screen (copyRectToScreen: no
 * text) for 1 x 1 and 1 x h.  Showing it block by block is the effects' step. ---- */
uint16_t *plat_dissolveBuffer(int n)
{
    if ((uint32_t)n * 2 > DISSOLVE_SIZE)
        plat_error("dissolveEffect: too many blocks");
    return (uint16_t *)DISSOLVE;
}

void plat_dissolve(int width, int height, const uint16_t *offsets, int n)
{
    VirtScreen *vs = &virtscr[kMainVirtScreen];
    const int rows = vs->topline + vs->h > 200 ? 200 - vs->topline : vs->h;
    (void)offsets;
    (void)n;
    (void)height;
    if ((width & 3) == 0) {
        drawStripToScreen(vs, 0, vs->w, 0, vs->h);
        return;
    }
    scr_begin();
    q_blit(scrHidden + mul16((uint32_t)vs->topline, 320), 320, getPixels(vs, 0, 0), 320,
           320, rows, B_COPY, 0);
    curAll = 1;                              /* the next sync: the whole screen */
}

/* ---- the costumes ---------------------------------------------------------------------
 * A cel (skipCelLines + byleRLEDecode) is the GPU's (src/gpu_room.s gq_cel): the 68000 fills a
 * block of CELBUF with what the renderer needs, the addresses worked out (compData.destPtr:
 * _out.getBasePtr(x, y) of the main screen; getMaskBuffer(0, y, zbuf)), and queues GQ_CEL.  A
 * block is reused once the GPU has done the command that read it (celMark). */
static uint32_t celNext, celMark[CEL_RING];       /* gq_head() after the block's GQ_CEL */

static inline int32_t ms16(int32_t a, int32_t b)          /* a 68000 muls.w */
{
    return (int32_t)(int16_t)a * (int16_t)b;
}

static uint32_t cel_block;
static uint8_t celIdent[256];               /* the row table of a cel not scaled in y */
static int celIdentOk;
static int cel_block_free(void)
{
    return gq_passed(celMark[cel_block]);
}

/* v5's shadow table (CEL_SHADOW): the GPU reads it when it draws the cel, and the 68000 may
 * change _shadowPalette before that (cycles, SO_ROOM_SHADOW), so the GPU is given a copy, made
 * only when the table changed, in a ring of four, a copy reused once the GPU has passed the
 * last cel that read it.  Only for a cel whose palette has the shadow colour (13). */
#define SHADOW_RING 4
static uint8_t shadowCopy[SHADOW_RING][256] __attribute__((aligned(4)));
static uint32_t shadowMark[SHADOW_RING];
/* a copy is busy from its last cel until the GPU has passed it.  The queue's counts are 16
 * bits: a mark left alone for 32 768 commands would look ahead of the GPU again (s5b stopped
 * there), so a busy copy is freed every round once passed (shadow_sweep) and a free one never
 * looks at its mark */
static uint8_t shadowBusy[SHADOW_RING];
static int shadowCur = -1;
static uint32_t shadow_slot;
static int shadow_slot_free(void)
{
    if (shadowBusy[shadow_slot] && gq_passed(shadowMark[shadow_slot]))
        shadowBusy[shadow_slot] = 0;
    return !shadowBusy[shadow_slot];
}

static void shadow_sweep(void)
{
    int i;
    for (i = 0; i < SHADOW_RING; i++)
        if (shadowBusy[i] && gq_passed(shadowMark[i]))
            shadowBusy[i] = 0;
}

/* 256 bytes equal?  By longs (the 68000 reads a long at any even address) */
static int shadow_same(const uint8_t *a, const uint8_t *b)
{
    const uint32_t *p = (const uint32_t *)a, *q = (const uint32_t *)b;
    int n = 64;
    if ((uintptr_t)b & 1)
        return !memcmp(a, b, 256);
    while (n--)
        if (*p++ != *q++)
            return 0;
    return 1;
}

/* The table is compared with the last copy once a pass (CelDraw.pass: processActors' call,
 * which changes no shadow table), not once a cel: session 7, in the golf the compare and the
 * search for colour 13 (now once an actor, palShadow) took half of plat_drawCel. */
static unsigned shadowPass;

/* _shadowMode & 0x20 (Sam & Max: the Escher room, 37): every coloured pixel of the cel
 * becomes _shadowTable[*dst].  The GPU's v5 shadow does exactly that for palette value 13
 * (gq_cel), so the cel goes with a palette of 13s and the table: no new GPU code. */
static const uint32_t celAll13[8] = {
    0x0D0D0D0DUL, 0x0D0D0D0DUL, 0x0D0D0D0DUL, 0x0D0D0D0DUL,
    0x0D0D0D0DUL, 0x0D0D0D0DUL, 0x0D0D0D0DUL, 0x0D0D0D0DUL
};

static uint32_t celShadow(const CelDraw *c)
{
    if (!c->shadowTable)                     /* none (v4) */
        return 0;
    if (!c->palShadow && !c->shadowAll)      /* the colour is not in the palette */
        return 0;
    if (shadowCur >= 0 && c->pass == shadowPass)
        return (uint32_t)shadowCopy[shadowCur];
    shadowPass = c->pass;
    if (shadowCur < 0 || !shadow_same(shadowCopy[shadowCur], c->shadowTable)) {
        shadow_slot = (uint32_t)(shadowCur + 1) & (SHADOW_RING - 1);
        jag_wait_until(shadow_slot_free, "costume: the GPU does not pass a shadow table");
        memcpy(shadowCopy[shadow_slot], c->shadowTable, 256);
        shadowCur = (int)shadow_slot;
    }
    return (uint32_t)shadowCopy[shadowCur];
}

void plat_drawCel(const CelDraw *c)
{
    volatile uint32_t *b, *cmd;
    const uint32_t *pal = c->shadowAll ? celAll13 : (const uint32_t *)c->palette;
    const int xstart = g.mainXStart;
    const int z = c->zbuf < g.numZBuffer ? c->zbuf : g.numZBuffer - 1;   /* imgBufOffs */
    int i;

    nCel++;
    celArea += mul16((uint32_t)c->width, (uint32_t)c->height);
    if (c->scaleX != 255 || c->scaleY != 255)
        celScaled++;
    cel_block = celNext;
    if (!gq_passed(celMark[cel_block]))
        jag_wait_until(cel_block_free, "costume: the GPU does not take the cel blocks");
    b = (volatile uint32_t *)(CELBUF + cel_block * (CEL_LONGS * 4));
    b[CEL_SRC] = (uint32_t)c->src;
    b[CEL_SKIPN] = c->skipLines ? mul16((uint32_t)c->skipLines, (uint32_t)c->height) : 0;
    b[CEL_DEST] = (uint32_t)((int32_t)FRONTBUF + xstart + ms16(c->y, 320) + c->x);
    b[CEL_MROW] = (uint32_t)((int32_t)MASKBUF + (int32_t)mul16((uint32_t)z, maskItem) +
                             xstart / 8 + ms16(c->y, 40));
    b[CEL_X] = (uint32_t)c->x;
    b[CEL_Y] = (uint32_t)c->y;
    b[CEL_H] = (uint32_t)c->height;
    b[CEL_SKIPW] = (uint32_t)c->skipWidth;
    b[CEL_SCALEX] = c->scaleX == 255 ? 0xFFFFFFFFUL : (uint32_t)c->scaleX;
    b[CEL_SCALEY] = c->scaleY == 255 ? 0xFFFFFFFFUL : (uint32_t)c->scaleY;
    b[CEL_SXI] = (uint32_t)c->scaleXIndex;
    b[CEL_SYI] = (uint32_t)c->scaleYIndex;
    b[CEL_STEP] = (uint32_t)c->scaleXStep;
    b[CEL_CMASK] = (uint32_t)c->colorMask;
    b[CEL_CSHR] = (uint32_t)c->colorShr;
    b[CEL_BR] = (uint32_t)c->boundsRight;
    b[CEL_BB] = (uint32_t)c->boundsBottom;
    /* 8 stores, not a loop (session 7: the indexed loop was ~16 % of plat_drawCel) */
    b[CEL_PAL + 0] = pal[0];
    b[CEL_PAL + 1] = pal[1];
    b[CEL_PAL + 2] = pal[2];
    b[CEL_PAL + 3] = pal[3];
    b[CEL_PAL + 4] = pal[4];
    b[CEL_PAL + 5] = pal[5];
    b[CEL_PAL + 6] = pal[6];
    b[CEL_PAL + 7] = pal[7];
    b[CEL_TABLE] = (uint32_t)smallCostumeScaleTable;
    b[CEL_XIS] = (uint32_t)c->scaleXIndexStep;
    /* the row table (src/gpu_room.s gq_cel): P[r], the rows of a column kept before row r,
     * r = 0..height (the column's rows restart at scaleYIndex: it holds for every column).
     * Not scaled in y, P[r] = r: this one; scaled, the GPU builds it (bytes: 255 rows at most) */
    if (c->height > (int)(CEL_PTAB_SIZE - 1))
        plat_error("costume: a cel taller than the row table");
    if (!celIdentOk) {
        for (i = 0; i < 256; i++)
            celIdent[i] = (uint8_t)i;
        celIdentOk = 1;
    }
    b[CEL_PTAB] = (uint32_t)celIdent;
    b[CEL_SHADOW] = celShadow(c);
    cmd = slot();
    cmd[0] = GQ_CEL;
    cmd[1] = (uint32_t)b;
    gq_commit();
    celMark[cel_block] = gq_head();
    if (b[CEL_SHADOW]) {
        shadowMark[shadowCur] = celMark[cel_block];
        shadowBusy[shadowCur] = 1;
    }
    celNext = (celNext + 1) & (CEL_RING - 1);
}


/* printCharIntern + CharsetRendererClassic::drawBitsN: one glyph, the GPU's (GQ_CHAR).  No
 * clipping in x (printChar has refused a glyph past either side); in y the rows are clipped
 * here as drawBitsN does: rows while yy + drawTop < the surface's height, written from
 * yy + drawTop >= 0.  The colour map travels in the command (it changes between strings). */
void plat_drawChar(int virt, int toText, int x, int y, int drawTop, const uint8_t *glyph,
                   int bpp, int width, int height, const uint8_t *cmap)
{
    VirtScreen *vs = &virtscr[virt];
    volatile uint32_t *c;
    uint32_t dst;
    int sh, rows, skip;

    if (bpp != 1 && bpp != 2 && bpp != 4 && bpp != 8)
        plat_error("drawBitsN: bpp");
    if (width <= 0 || width > 255 || height <= 0)
        return;
    if (toText) {
        dst = TEXTSURF + (uint32_t)(ms16(y, 320) + x);
        sh = 200;
    } else {
        dst = getPixels(vs, x, 0) + (uint32_t)ms16(y, 320);
        sh = vs->h;
    }
    rows = sh - drawTop < height ? sh - drawTop : height;
    if (rows <= 0)
        return;
    skip = drawTop < 0 ? -drawTop : 0;
    if (skip > rows)
        skip = rows;
    c = slot();
    c[0] = GQ_CHAR;
    c[1] = (uint32_t)glyph;
    c[2] = dst;
    c[3] = (uint32_t)width | ((uint32_t)rows << 8) | ((uint32_t)skip << 16) | ((uint32_t)bpp << 24);
    c[4] = rd32be(cmap);
    c[5] = rd32be(cmap + 4);
    c[6] = rd32be(cmap + 8);
    c[7] = rd32be(cmap + 12);
    gq_commit();
    if (toText)
        textClean = 0;
}

/* ---- the cursor: an OP sprite over the screen (src/main.s SetView), as ScummVM's backend
 * draws it over the system screen: the image plat_setCursor gave (0xFF transparent), when
 * plat_showMouse says so, where the mouse is (MOUSE_X/Y, every frame: the ISR places it at
 * the mouse minus the hotspot handed over with the image).  At the hand-over the image goes
 * into a CURSORn buffer the OP does not show, as the OP wants it: 0 transparent, so the
 * image's 0xFF becomes 0 and its own 0 (black: the v6 cursors from images, Sam & Max's
 * outlines) another index of the CLUT with the same colour (cur_black).  The 68000 copies it
 * (40 x 32 at most), only when the image changed or, if it has a 0, the palette did: at the
 * other hand-overs the buffer shown stays.  Right of the screen the EDGE object covers it. */
static const uint8_t *curSrc;               /* the image plat_setCursor was given */
static int curW, curH, curHotX, curHotY, curShown;
static int curNew;                          /* a new image (or shown) since the hand-over */
static int curHasBlack;                     /* the buffer handed over has cur_black's index */
static uint32_t curCrc;                     /* the trace phase: image, size, hotspot */
static uint32_t curBuf;                     /* the CURSORn the last hand-over gave */

/* the index the cursor's 0 becomes: another with index 0's colour in the CLUT (86 of Sam &
 * Max's 87 palettes have one), else the nearest */
static uint8_t cur_black(void)
{
    const uint16_t c0 = clutStage[0];
    uint32_t bestD = 0xFFFFFFFFu;
    int k, best = 1;
    for (k = 1; k < 256; k++) {
        const uint16_t c = clutStage[k];
        int dr, db, dg;
        uint32_t d;
        if (c == c0)
            return (uint8_t)k;
        dr = (int)(c >> 11) - (int)(c0 >> 11);
        db = (int)((c >> 6) & 31) - (int)((c0 >> 6) & 31);
        dg = ((int)(c & 63) - (int)(c0 & 63)) / 2;
        d = (uint32_t)(dr * dr + db * db + dg * dg);
        if (d < bestD) {
            bestD = d;
            best = k;
        }
    }
    return (uint8_t)best;
}

/* force 0: whether the cursor must be handed over; 1: hand it over (NEXT_CUR*) */
static int cursor_hand(int force)
{
    if (!force)
        return curNew;
    if (!curShown || !curSrc)
        HW32(NEXT_CUR) = 0;
    else if (curNew || !curBuf || (palDirty && curHasBlack)) {
        const uint32_t view = HW32(VIEW_CUR);
        const uint8_t black = cur_black();
        uint32_t b = CURSOR0;
        uint8_t *d;
        const uint8_t *s = curSrc;
        int x, y;
        if (b == view || b == curBuf)
            b = CURSOR1;
        if (b == view || b == curBuf)
            b = CURSOR2;
        d = (uint8_t *)b;
        curHasBlack = 0;
        for (y = 0; y < (int)CUR_H; y++, d += CUR_W) {
            if (y >= curH) {
                memset(d, 0, CUR_W);
                continue;
            }
            for (x = 0; x < curW; x++) {
                const uint8_t c = s[x];
                if (c == 0xFF)
                    d[x] = 0;
                else if (c)
                    d[x] = c;
                else {
                    d[x] = black;
                    curHasBlack = 1;
                }
            }
            for (; x < (int)CUR_W; x++)
                d[x] = 0;
            s += curW;
        }
        curBuf = b;
        HW32(NEXT_CUR) = b;
    } else {
        HW32(NEXT_CUR) = curBuf;
    }
    HW32(NEXT_CURHX) = (uint32_t)curHotX;
    HW32(NEXT_CURHY) = (uint32_t)curHotY;
    curNew = 0;
    return 1;
}

void plat_setCursor(const uint8_t *img, int w, int h, int hotX, int hotY)
{
    if (w <= 0 || h <= 0 || w > (int)CUR_W || h > (int)CUR_H)
        plat_error("setCursor: larger than the OP's cursor (CUR_W x CUR_H)");
    curSrc = img;
    curW = w;
    curH = h;
    curHotX = hotX;
    curHotY = hotY;
    curNew = 1;
    if (traceChecks & 32) {
        uint8_t t[4];
        t[0] = (uint8_t)w; t[1] = (uint8_t)h; t[2] = (uint8_t)hotX; t[3] = (uint8_t)hotY;
        curCrc = jag_crc_more(jag_crc_more(0xFFFFFFFFUL, img, mul16((uint32_t)w, (uint32_t)h)), t, 4);
    }
}

/* The trace phase's checks from now on (CHECK_FROM): the cursor's CRC as plat_setCursor makes
 * it, from the image it was last given; the palette handed over again at the next hand-over
 * (a "pal" line); the buffers' last values cleared (a line each at their next check) */
void gfx_checks_on(void)
{
    traceChecks = (int)CHECKS;
    palDirty = 1;
    lastBb = lastZ = lastFb = lastSc = 0;
    if (curSrc && (traceChecks & 32)) {
        uint8_t t[4];
        t[0] = (uint8_t)curW; t[1] = (uint8_t)curH; t[2] = (uint8_t)curHotX; t[3] = (uint8_t)curHotY;
        curCrc = jag_crc_more(jag_crc_more(0xFFFFFFFFUL, curSrc, mul16((uint32_t)curW, (uint32_t)curH)),
                              t, 4);
    }
}

/* CursorMan.showMouse, the last thing of a loop round: the trace phase logs "cur ROUND crc"
 * (the image, its size and hotspot, shown, the mouse) when it changed, as scumm_pc --curcrc */
void plat_showMouse(int show)
{
    static uint32_t last;
    if (show != curShown)
        curNew = 1;
    curShown = show;
    if (traceChecks & 32) {
        uint8_t t[5];
        int mx, my;
        uint32_t c;
        scumm_mousePos(&mx, &my);
        t[0] = (uint8_t)(show != 0);
        t[1] = (uint8_t)(mx >> 8); t[2] = (uint8_t)mx;
        t[3] = (uint8_t)(my >> 8); t[4] = (uint8_t)my;
        c = ~jag_crc_more(curCrc, t, 5);
        if (c != last)
            jag_logf("cur %u crc %x", (unsigned)(presentRound - 1), (unsigned)c);
        last = c;
    }
}

void plat_room(void)
{
}

/* ---- a start: the trace phase, then the time phase, each from scumm_init ------------------ */
void gfx_start(int trace)
{
    int i;
    traceChecks = trace && !CHECK_FROM ? (int)CHECKS : 0;     /* CHECK_FROM: gfx_checks_on */
    flags320 = pitch_flags(320);             /* $21 << 9: (4 + 1) << (8 - 2) */
    presentRound = 0;
    palDirty = 0;
    tabValid = 0;                            /* scumm_init starts roomPaletteGen again */
    lastBb = lastZ = lastFb = lastSc = 0;
    roomW = roomH = roomP = roomFlags = maskUsed = 0;
    roomP = 1;                               /* no room: matches no pitch */
    /* the palette and both system screens black, as ScummVM's start; nothing shown yet */
    memset(clutStage, 0, sizeof(clutStage));
    memset(palRGB, 0, sizeof(palRGB));
    gq_drain();
    jag_wait_until(handover_taken, "hand-over: never taken");
    {
        volatile uint16_t *clut = (volatile uint16_t *)ROOM_CLUT;
        for (i = 0; i < 256; i++)
            clut[i] = 0;
    }
    HW32(NEXT_CLUT) = ROOM_CLUT;
    HW32(NEXT_BUF) = 0;
    HW32(NEXT_CUR) = 0;
    HW32(NEXT_FENCE) = gq_head();
    HW32(NEXT_SEQ) = HW32(NEXT_SEQ) + 1;
    jag_wait_until(handover_taken, "hand-over: never taken");
    curN = dueN = curAll = dueAll = pendFrom = 0;
    q_blit(SCREEN0, 320, 0, 0, 320, 200, B_FILL, 0);
    q_blit(SCREEN1, 320, 0, 0, 320, 200, B_FILL, 0);
    scrHidden = SCREEN0;
    scrShown = 0;
    scrSynced = 1;
    text_clear();
    curSrc = 0;
    curShown = curNew = 0;
    curBuf = 0;
    curCrc = 0xFFFFFFFFUL;
    gq_drain();
    for (i = 0; i < (int)CEL_RING; i++)      /* every cel block free */
        celMark[i] = gq_head();
    celNext = 0;
    for (i = 0; i < SHADOW_RING; i++)        /* every shadow copy free, none current */
        shadowBusy[i] = 0;
    shadowCur = -1;
    memset(blitStat, 0, sizeof(blitStat));
}

/* clearTextSurface (a load) */
void plat_clearTextSurface(void)
{
    text_clear();
}

/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * palette.c - the palette as the game state holds it, and its effects.
 *
 * ScummVM palette.cpp: resetPalette (DOS VGA boot), setPaletteFromTable, setPaletteFromPtr,
 * setPalColor, setDirtyColors, setCurrentPalette, getPalettePtr, initCycl, stopCycle,
 * cyclePalette (the GF_SMALL_HEADER path), moveMemInPalRes, palManipulateInit (v5, from three
 * strings), palManipulate, setShadowPalette (the 7-argument form of SO_ROOM_SHADOW),
 * darkenPalette, updatePalette.
 *
 * The scripts never read a colour back, but the palette is the game's, not the platform's:
 * the room's colours, the cycles, the fades and the shadow remap are state, saved with the
 * game.  The platform only receives the result: updatePalette hands it the changed range
 * through plat_setPalette (on the PC the reference renderer, on the Jaguar the CLUT).
 *
 * The v4 paths as ScummVM takes them for MI1 DOS VGA (GF_SMALL_HEADER, _shadowPalRemap: the
 * shadow palette remaps the screen), and the v5 ones (no remap; the cycles rotate the palette
 * itself; colours with all components >= 252 are kept out of a room's CLUT).
 */
#include <string.h>
#include "scumm.h"
#include "arith.h"

/* resetPalette: the EGA colours, what mode 13h offers a VGA game at boot (ScummVM #15869) */
static const uint8_t tableEGAPalette[16 * 3] = {
    0x00, 0x00, 0x00,  0x00, 0x00, 0xAA,  0x00, 0xAA, 0x00,  0x00, 0xAA, 0xAA,
    0xAA, 0x00, 0x00,  0xAA, 0x00, 0xAA,  0xAA, 0x55, 0x00,  0xAA, 0xAA, 0xAA,
    0x55, 0x55, 0x55,  0x55, 0x55, 0xFF,  0x55, 0xFF, 0x55,  0x55, 0xFF, 0xFF,
    0xFF, 0x55, 0x55,  0xFF, 0x55, 0xFF,  0xFF, 0xFF, 0x55,  0xFF, 0xFF, 0xFF
};

static int abs_i(int v) { return v < 0 ? -v : v; }

void setDirtyColors(int min, int max)
{
    if (g.palDirtyMin > min)
        g.palDirtyMin = min;
    if (g.palDirtyMax < max)
        g.palDirtyMax = max;
}

/* Sam & Max's film noir, as the original does it (kEnhMinorBugFixes off: ScummVM's
 * docs/scummvm_samnmax.md section 3): VAR(77) == 1 turns every colour set from then on grey */
static int noirOn(void)
{
    return g.game->id == GID_SAMNMAX && VAR(77) == 1;
}

void applyGrayscaleToPaletteRange(int min, int max)
{
    int i;
    if (min < 0 || min > 256 || max < 0 || max > 256)
        plat_error("applyGrayscaleToPaletteRange: range");
    for (i = min; i <= max && i < 256; i++) {
        uint8_t *e = &g.currentPalette[3 * i];
        uint8_t average = (uint8_t)((e[0] + e[1] + e[2]) / 3);
        e[0] = e[1] = e[2] = average;
    }
}

void setPalColor(int idx, int r, int gr, int b)
{
    g.currentPalette[idx * 3 + 0] = (uint8_t)r;
    g.currentPalette[idx * 3 + 1] = (uint8_t)gr;
    g.currentPalette[idx * 3 + 2] = (uint8_t)b;
    setDirtyColors(idx, idx);
    if (noirOn())
        applyGrayscaleToPaletteRange(idx, idx);
}

/* o6_kernelSetFunctions 120 */
void swapPalColors(int a, int b)
{
    int k;
    if ((unsigned)a >= 256 || (unsigned)b >= 256) {
        plat_error("swapPalColors: invalid values");
        return;
    }
    for (k = 0; k < 3; k++) {
        uint8_t t = g.currentPalette[a * 3 + k];
        g.currentPalette[a * 3 + k] = g.currentPalette[b * 3 + k];
        g.currentPalette[b * 3 + k] = t;
    }
    setDirtyColors(a, a);
    setDirtyColors(b, b);
}

/* o6_kernelSetFunctions 123 */
void copyPalColor(int dst, int src)
{
    if ((unsigned)dst >= 256 || (unsigned)src >= 256) {
        plat_error("copyPalColor: invalid values");
        return;
    }
    memcpy(&g.currentPalette[dst * 3], &g.currentPalette[src * 3], 3);
    setDirtyColors(dst, dst);
    if (noirOn())
        applyGrayscaleToPaletteRange(src, src);  /* src, as ScummVM */
}

/* remapPaletteColor: the colour nearest to (r, g, b) by 3r^2 + 6g^2 + 2b^2, from 1 to 254
 * (o6_kernelGetFunctions 206, threshold -1: never a new colour) */
int remapPaletteColor(int r, int gr, int b, int threshold)
{
    const uint8_t *pal = g.currentPalette + 3;
    unsigned sum, bestsum = 0x7FFFFFFF, bestitem = 0;
    int i;
    if (r > 255) r = 255;
    if (gr > 255) gr = 255;
    if (b > 255) b = 255;
    r &= ~3;
    gr &= ~3;
    b &= ~3;
    for (i = 1; i < 255; i++, pal += 3) {
        int ar = pal[0] & ~3, ag = pal[1] & ~3, ab = pal[2] & ~3;
        if (ar == r && ag == gr && ab == b)
            return i;
        sum = (unsigned)(3 * (ar - r) * (ar - r) + 6 * (ag - gr) * (ag - gr) + 2 * (ab - b) * (ab - b));
        if (sum < bestsum) {
            bestsum = sum;
            bestitem = (unsigned)i;
        }
    }
    if (threshold != -1)
        plat_error("remapPaletteColor: a threshold (not in Sam & Max)");
    return (int)bestitem;
}

/* resetPalette(isBootUp = true), DOS VGA v4: the EGA colours, the shadow palette the
 * identity (GID_MONKEY_VGA), then updatePalette */
void resetPalette(void)
{
    int i;
    g.palDirtyMin = 256;
    g.palDirtyMax = -1;
    for (i = 0; i < 16; i++)                     /* setPaletteFromTable */
        setPalColor(i, tableEGAPalette[i * 3], tableEGAPalette[i * 3 + 1], tableEGAPalette[i * 3 + 2]);
    if (g.game->id == GID_MONKEY_VGA)
        for (i = 0; i < 256; i++)
            g.shadowPalette[i] = (uint8_t)i;
    setDirtyColors(0, 255);
    updatePalette();
}

/* setPaletteFromPtr(ptr, -1): GF_SMALL_HEADER, an LE16 byte count, then RGB 8-bit; v5, the
 * CLUT block's data, RGB.  v5/v6 keep the entries with all components >= 252 out (but colours
 * 0-15); v4 copies every colour. */
static void setPaletteFromPtr(const uint8_t *ptr)
{
    int numcolor, i;
    if (g.game->features & GF_SMALL_HEADER) {
        numcolor = rd16(ptr) / 3;
        ptr += 2;
    } else {
        numcolor = (int)(res_blockSize(ptr - 8) - 8) / 3;     /* getResourceDataSize */
    }
    if (numcolor < 0 || numcolor > 256)
        plat_error("setPaletteFromPtr: numcolor");
    for (i = 0; i < numcolor; i++) {
        uint8_t r = *ptr++, gr = *ptr++, b = *ptr++;
        if (g.game->version >= 5 && !(i < 15 || i == 15 || r < 252 || gr < 252 || b < 252))
            continue;
        g.currentPalette[i * 3 + 0] = r;
        g.currentPalette[i * 3 + 1] = gr;
        g.currentPalette[i * 3 + 2] = b;
    }
    setDirtyColors(0, numcolor - 1);
    if (g.game->id == GID_SAMNMAX)               /* the original's noir: off with a new palette */
        VAR(77) = 0;
}

/* findPalInPals: v6 keeps a room's palettes in PALS > WRAP > OFFS (LE32 offsets from OFFS's
 * data, one per palette) and the APAL blocks they point into */
static const uint8_t *findPalInPals(const uint8_t *pal, int idx)
{
    const uint8_t *offs;
    uint32_t size;
    pal = findResource(MKTAG('W','R','A','P'), pal);
    if (!pal)
        return 0;
    offs = findResourceData(MKTAG('O','F','F','S'), pal);
    if (!offs)
        return 0;
    size = (res_blockSize(offs - 8) - 8) / 4;   /* getResourceDataSize */
    if ((uint32_t)idx >= size)
        return 0;
    return offs + rd32(offs + idx * 4);
}

/* getPalettePtr(_curPalIndex, _roomResource): the room's CLUT ("PA"), from its count field
 * (v5 the same); v6, palette _curPalIndex of its PALS */
static const uint8_t *getPalettePtr(void)
{
    const uint8_t *p;
    if (!g.roomPtr)
        plat_error("getPalettePtr: no room");
    p = findResourceData(MKTAG('C','L','U','T'), g.roomPtr);
    if (p || g.game->version < 6)
        return p;
    p = findResource(MKTAG('P','A','L','S'), g.roomPtr);
    return p ? findPalInPals(p, g.curPalIndex) : 0;
}

/* setCurrentPalette */
void setCurrentPalette(int palindex)
{
    const uint8_t *pals;
    g.curPalIndex = palindex;
    pals = getPalettePtr();
    if (!pals)
        plat_error("setCurrentPalette: the room has no palette");
    setPaletteFromPtr(pals);
}

/* initCycl: GF_SMALL_HEADER, 16 entries of BE16 delay, start, end; v5, entries numbered
 * 1-16 until a 0: 2 bytes skipped, BE16 rate (delay = 16384 / rate), BE16 flags, start, end */
void initCycl(const uint8_t *ptr)
{
    int j;
    memset(g.colorCycle, 0, sizeof(g.colorCycle));
    if (!(g.game->features & GF_SMALL_HEADER)) {
        memset(g.colorUsedByCycle, 0, sizeof(g.colorUsedByCycle));
        while ((j = *ptr++) != 0) {
            ColorCycle *cycl;
            int k;
            if (j < 1 || j > 16)
                plat_error("Invalid color cycle index");
            cycl = &g.colorCycle[j - 1];
            ptr += 2;
            cycl->counter = 0;
            cycl->delay = (uint16_t)(16384 / ((ptr[0] << 8) | ptr[1]));
            ptr += 2;
            cycl->flags = (uint16_t)((ptr[0] << 8) | ptr[1]);
            ptr += 2;
            cycl->start = *ptr++;
            cycl->end = *ptr++;
            for (k = cycl->start; k <= cycl->end; ++k)
                g.colorUsedByCycle[k] = 1;
        }
        return;
    }
    for (j = 0; j < 16; ++j) {
        ColorCycle *cycl = &g.colorCycle[j];
        cycl->delay = (uint16_t)((ptr[0] << 8) | ptr[1]);
        ptr += 2;
        cycl->counter = 0;
        cycl->start = *ptr++;
        cycl->end = *ptr++;
        if (cycl->delay && cycl->delay != 0x0AAA)
            cycl->counter = cycl->start;
    }
}

/* resetRoomSubBlocks, the palette part: the CLUT (setCurrentPalette(0)) and the cycles */
void palette_resetRoom(void)
{
    const uint8_t *ptr;
    if (findResourceData(MKTAG('C','L','U','T'), g.roomPtr) ||
        (g.game->version >= 6 && findResource(MKTAG('P','A','L','S'), g.roomPtr)))
        setCurrentPalette(0);
    ptr = findResourceData(MKTAG('C','Y','C','L'), g.roomPtr);
    if (ptr)
        initCycl(ptr);
}

void stopCycle(int i)
{
    if (i < 0 || i > 16)
        plat_error("stopCycle: cycle");
    if (i != 0) {
        g.colorCycle[i - 1].delay = 0;
        return;
    }
    for (i = 0; i < 16; i++)
        g.colorCycle[i].delay = 0;
}

/* doCyclePalette: one step of [cycleStart, cycleEnd], entries of `size` bytes */
static void doCyclePalette(uint8_t *palette, int cycleStart, int cycleEnd, int size, int forward)
{
    uint8_t *start = palette + cycleStart * size;
    uint8_t *end = palette + cycleEnd * size;
    int num = cycleEnd - cycleStart;
    uint8_t tmp[6];

    if (forward) {
        memmove(tmp, end, size);
        memmove(start + size, start, num * size);
        memmove(start, tmp, size);
    } else {
        memmove(tmp, start, size);
        memmove(start, start + size, num * size);
        memmove(end, tmp, size);
    }
}

/* moveMemInPalRes: the cycles carried into a running palManipulate */
static void moveMemInPalRes(int start, int end, int direction)
{
    if (!g.palManipCounter)
        return;
    doCyclePalette(g.palManipPalette, start, end, 3, !direction);
    doCyclePalette((uint8_t *)g.palManipIntermediatePal, start, end, 6, !direction);
}

/* doCycleIndirectPalette: a palette of indices, the entries pointing into the cycle moved too */
static void doCycleIndirectPalette(uint8_t *palette, int cycleStart, int cycleEnd, int forward)
{
    int num = cycleEnd - cycleStart + 1, i;
    int offset = forward ? 1 : num - 1;
    /* (palette[i] - cycleStart) is 0..num-1 and offset 1 or num-1: the sum is under 2 num, so
     * ScummVM's "% num" is one subtraction (a 32-bit modulo is libgcc's on the 68000) */
    for (i = 0; i < 256; i++)
        if (cycleStart <= palette[i] && palette[i] <= cycleEnd) {
            int v = palette[i] - cycleStart + offset;
            if (v >= num)
                v -= num;
            palette[i] = (uint8_t)(v + cycleStart);
        }
    doCyclePalette(palette, cycleStart, cycleEnd, 1, forward);
}

/* cyclePalette.  GF_SMALL_HEADER ("verified from LOOM CD and MI1 VGA disasms"): every frame,
 * each cycle with a counter rotates the shadow palette over its range; the delay is not used.
 * v5: each cycle counts the elapsed jiffies against its delay and rotates the palette itself
 * (and the shadow palette's entries into it). */
void cyclePalette(void)
{
    int i, j;
    if (!(g.game->features & GF_SMALL_HEADER)) {
        int valueToAdd = VAR(VAR_TIMER);
        if (valueToAdd < VAR(VAR_TIMER_NEXT))
            valueToAdd = VAR(VAR_TIMER_NEXT);
        for (i = 0; i < 16; i++) {
            ColorCycle *cycl = &g.colorCycle[i];
            if (!cycl->delay || cycl->start > cycl->end)
                continue;
            cycl->counter = (uint16_t)(cycl->counter + valueToAdd);
            if (cycl->counter >= cycl->delay) {
                cycl->counter %= cycl->delay;
                setDirtyColors(cycl->start, cycl->end);
                moveMemInPalRes(cycl->start, cycl->end, cycl->flags & 2);
                doCyclePalette(g.currentPalette, cycl->start, cycl->end, 3, !(cycl->flags & 2));
                doCycleIndirectPalette(g.shadowPalette, cycl->start, cycl->end, !(cycl->flags & 2));
            }
        }
        return;
    }
    for (i = 0; i < 16; i++) {
        ColorCycle *c = &g.colorCycle[i];
        if (c->counter) {
            uint8_t start, end;
            c->counter++;
            if (c->counter > c->end)
                c->counter = c->start;
            start = c->start;
            end = c->end;
            if (start <= end) {
                uint8_t cycleVal = (uint8_t)c->counter;
                for (j = start; j <= end; j++) {
                    g.shadowPalette[j] = cycleVal--;
                    if (cycleVal < start)
                        cycleVal = end;
                }
            }
            setDirtyColors(c->start, c->end);
            moveMemInPalRes(c->start, c->end, 0);
        }
    }
}

/* palManipulateInit (ScummEngine, v5: the target colours from three string resources) */
void palManipulateInit(int resID, int start, int end, int time)
{
    const uint8_t *string1, *string2, *string3, *pal;
    uint8_t *target;
    uint16_t *between;
    int i;

    if (resID < 0 || resID + 2 >= NUM_STRINGS)
        plat_error("palManipulateInit: string resources out of range");
    string1 = g.strings[resID] + start;
    string2 = g.strings[resID + 1] + start;
    string3 = g.strings[resID + 2] + start;

    g.palManipStart = start;
    g.palManipEnd = end;
    g.palManipCounter = 0;

    pal = g.currentPalette + start * 3;
    target = g.palManipPalette + start * 3;
    between = g.palManipIntermediatePal + start * 3;
    for (i = start; i < end; ++i) {
        *target++ = *string1++;
        *target++ = *string2++;
        *target++ = *string3++;
        *between++ = (uint16_t)(*pal++ << 8);
        *between++ = (uint16_t)(*pal++ << 8);
        *between++ = (uint16_t)(*pal++ << 8);
    }
    g.palManipCounter = time;
}

void palManipulate(void)
{
    const uint8_t *target;
    uint8_t *pal;
    uint16_t *between;
    int i, k;

    if (!g.palManipCounter)
        return;
    target = g.palManipPalette + g.palManipStart * 3;
    pal = g.currentPalette + g.palManipStart * 3;
    between = g.palManipIntermediatePal + g.palManipStart * 3;
    for (i = g.palManipStart; i < g.palManipEnd; ++i) {
        for (k = 0; k < 3; k++) {
            int j = (*between = (uint16_t)(*between + (((*target++ << 8) - *between) / g.palManipCounter)));
            *pal++ = (uint8_t)(j >> 8);
            between++;
        }
    }
    setDirtyColors(g.palManipStart, g.palManipEnd);
    g.palManipCounter--;
}

/* setShadowPalette's search, the same result faster (session 9: the Escher room's entry, two
 * calls, 76 000 comparisons, were 2.4 s of the 68000).  The candidates [startColor, endColor]
 * in buckets by their 6-bit red, each bucket in increasing index; a target looks at the red
 * distances d = 0, 1, 2 ... while d <= the best sum so far (a candidate at red distance d has
 * a sum >= d: past the best it can neither win nor tie).  Among equal sums the lowest index
 * wins, as the linear scan's strict "<" does; no candidate under 32000: 0, as there.
 * (The Jaguar gives the search to its GPU, plat_shadowMatch; this one is the PC's, and the
 * Jaguar's check of its GPU.) */
void shadow_buckets(const uint8_t *basepal, const uint8_t *pal, uint8_t *table,
                    int redScale, int greenScale, int blueScale, int startColor,
                    int endColor, int count)
{
    uint16_t first[65];                          /* bucket k: [first[k], first[k + 1]) */
    uint8_t cj[256], cg[256], cb[256];
    uint16_t fill[64];
    int j, k, n = 0;

    memset(fill, 0, sizeof(fill));
    for (j = startColor; j <= endColor; j++)
        fill[basepal[j * 3] >> 2]++;
    for (k = 0; k < 64; k++) {
        first[k] = (uint16_t)n;
        n += fill[k];
        fill[k] = first[k];
    }
    first[64] = (uint16_t)n;
    for (j = startColor; j <= endColor; j++) {
        const uint8_t *c = basepal + j * 3;
        const int at = fill[c[0] >> 2]++;
        cj[at] = (uint8_t)j;
        cg[at] = (uint8_t)(c[1] >> 2);
        cb[at] = (uint8_t)(c[2] >> 2);
    }
    for (; count > 0; count--, pal += 3) {
        const int r = ((pal[0] >> 2) * redScale) >> 8;
        const int gr = ((pal[1] >> 2) * greenScale) >> 8;
        const int b = ((pal[2] >> 2) * blueScale) >> 8;
        int best = 32000, bestj = -1, d;
        for (d = 0; d <= best; d++) {
            const int lo = r - d, hi = r + d;
            int pass;
            if (lo < 0 && hi > 63)
                break;
            for (pass = 0; pass < 2; pass++) {
                const int bk = pass ? hi : lo;
                int e;
                if (bk < 0 || bk > 63 || (pass && !d))
                    continue;
                for (e = first[bk]; e < first[bk + 1]; e++) {
                    const int sum = d + abs_i(cg[e] - gr) + abs_i(cb[e] - b);
                    if (sum < best || (sum == best && cj[e] < bestj)) {
                        best = sum;
                        bestj = cj[e];
                    }
                }
            }
        }
        *table++ = (uint8_t)(bestj < 0 ? 0 : bestj);
    }
}

#ifdef SHADOW_CHECK
unsigned long shadowChecked;                     /* the calls the PC checked (pc_main.c) */
#endif

/* setShadowPalette(redScale, greenScale, blueScale, startColor, endColor, start, end):
 * SO_ROOM_SHADOW.  Each colour of [start, end) scaled, matched to the nearest of the room's
 * [startColor, endColor] in 6-bit space. */
void setShadowPalette(int redScale, int greenScale, int blueScale, int startColor, int endColor,
                      int start, int end)
{
    const uint8_t *basepal = getPalettePtr();
    const uint8_t *pal = basepal + start * 3, *compareptr;
    uint8_t *table = g.shadowPalette + start;
    int i, j;

    /* ScummVM indexes getPalettePtr() directly here, from the CLUT's count field: kept as the
     * oracle has it (see darkenPalette). */
    if (g.game->id == GID_SAMNMAX)               /* Sam & Max: the table back to identity first */
        for (i = 0; i < 256; i++)
            g.shadowPalette[i] = (uint8_t)i;
    if (startColor >= 0 && endColor <= 255) {
        if (!plat_shadowMatch(basepal, pal, table, redScale, greenScale, blueScale, startColor,
                              endColor, end - start))
            shadow_buckets(basepal, pal, table, redScale, greenScale, blueScale, startColor,
                           endColor, end - start);
#ifndef SHADOW_CHECK
        return;
#else                                            /* the PC's check: the linear scan's table */
        {
            static uint8_t fast[256];
            memcpy(fast, table, (size_t)(end - start));
            for (i = start; i < end; i++) {
                int r = ((pal[0] >> 2) * redScale) >> 8;
                int gr = ((pal[1] >> 2) * greenScale) >> 8;
                int b = ((pal[2] >> 2) * blueScale) >> 8;
                uint8_t bestitem = 0;
                unsigned bestsum = 32000;
                pal += 3;
                compareptr = basepal + startColor * 3;
                for (j = startColor; j <= endColor; j++, compareptr += 3) {
                    int ar = compareptr[0] >> 2, ag = compareptr[1] >> 2, ab = compareptr[2] >> 2;
                    unsigned sum = (unsigned)(abs_i(ar - r) + abs_i(ag - gr) + abs_i(ab - b));
                    if (sum < bestsum) {
                        bestsum = sum;
                        bestitem = (uint8_t)j;
                    }
                }
                if (fast[i - start] != bestitem)
                    plat_error("setShadowPalette: the buckets differ from the linear scan");
            }
            shadowChecked++;
            return;
        }
#endif
    }
    for (i = start; i < end; i++) {
        int r = ((pal[0] >> 2) * redScale) >> 8;
        int gr = ((pal[1] >> 2) * greenScale) >> 8;
        int b = ((pal[2] >> 2) * blueScale) >> 8;
        uint8_t bestitem = 0;
        unsigned bestsum = 32000;
        pal += 3;
        compareptr = basepal + startColor * 3;
        for (j = startColor; j <= endColor; j++, compareptr += 3) {
            int ar = compareptr[0] >> 2, ag = compareptr[1] >> 2, ab = compareptr[2] >> 2;
            unsigned sum = (unsigned)(abs_i(ar - r) + abs_i(ag - gr) + abs_i(ab - b));
            if (sum < bestsum) {
                bestsum = sum;
                bestitem = (uint8_t)j;
            }
        }
        *table++ = bestitem;
    }
}

/* darkenPalette (v4: max 255; v5/v6 clamp at 252).
 * Note: ScummVM reads the colours from getPalettePtr(), which for GF_SMALL_HEADER points at the
 * CLUT's LE16 count, while setPaletteFromPtr skips those two bytes.  Transcribed as the oracle
 * has it; whether the original interpreter reads them the same way is checked when a room is
 * seen using SO_ROOM_INTENSITY with a scale other than 0 (docs/todo.md). */
/* c * scale / 0xFF for a colour byte: mulu.w and divu.w when the scale fits 16 bits unsigned
 * (the quotient then fits 16 bits), C's signed division otherwise */
static inline int scale255(int c, int scale)
{
    if ((unsigned)scale <= 0xFFFFu)
        return (int)ar_divu(ar_mulu((uint32_t)c, (uint32_t)scale), 0xFF);
    return c * scale / 0xFF;
}

void darkenPalette(int redScale, int greenScale, int blueScale, int startColor, int endColor)
{
    const int max = g.game->version >= 5 ? 252 : 255;
    if (startColor <= endColor) {
        const uint8_t *palptr = getPalettePtr(), *cptr;
        int color, j;
        for (j = startColor; j <= endColor; j++) {
            cptr = palptr + j * 3;
            color = scale255(*cptr++, redScale);
            if (color > max) color = max;
            g.currentPalette[j * 3 + 0] = (uint8_t)color;
            color = scale255(*cptr++, greenScale);
            if (color > max) color = max;
            g.currentPalette[j * 3 + 1] = (uint8_t)color;
            color = scale255(*cptr++, blueScale);
            if (color > max) color = max;
            g.currentPalette[j * 3 + 2] = (uint8_t)color;
        }
        setDirtyColors(startColor, endColor);
        if (noirOn())
            applyGrayscaleToPaletteRange(startColor, endColor);
    }
}

/* updatePalette: the changed range, through the shadow palette where _shadowPalRemap (v4:
 * MI1 DOS VGA has it; v5 not), to the platform */
void updatePalette(void)
{
    uint8_t colors[3 * 256], *p = colors;
    int first, num, i;

    if (g.palDirtyMax == -1)
        return;
    first = g.palDirtyMin;
    num = g.palDirtyMax - first + 1;
    for (i = g.palDirtyMin; i <= g.palDirtyMax; i++) {
        const uint8_t *data = g.currentPalette +
            ((g.game->features & GF_SMALL_HEADER) ? g.shadowPalette[i] : i) * 3;
        *p++ = data[0];
        *p++ = data[1];
        *p++ = data[2];
    }
    g.palDirtyMax = -1;
    g.palDirtyMin = 256;
    plat_setPalette(first, num, colors);
}

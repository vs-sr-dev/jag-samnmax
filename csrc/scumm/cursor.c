/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * cursor.c - the mouse cursor: its shape, its hotspot, its colour animation.
 *
 * ScummVM cursor.cpp: ScummEngine_v5::resetCursors, setBuiltinCursor (VGA, 1x),
 * animateCursor; the end of scummLoop (CursorMan.showMouse).  v4 games use the v5 engine's
 * cursor: four built-in 16x16 one-bit shapes, drawn in one colour that cycles 15, 15, 7, 8,
 * one step every two loop rounds.  The image goes to the platform (plat_setCursor), which
 * draws it at the mouse; showing it depends on _cursor.state.
 */
#include <stddef.h>
#include <string.h>
#include "scumm.h"

static const uint16_t default_cursor_images[4][16] = {
    /* cross-hair */
    { 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0000, 0x7e3f,
      0x0000, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0000 },
    /* hourglass */
    { 0x0000, 0x7ffe, 0x6006, 0x300c, 0x1818, 0x0c30, 0x0660, 0x03c0,
      0x0660, 0x0c30, 0x1998, 0x33cc, 0x67e6, 0x7ffe, 0x0000, 0x0000 },
    /* arrow */
    { 0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7c00, 0x7e00, 0x7f00,
      0x7f80, 0x78c0, 0x7c00, 0x4600, 0x0600, 0x0300, 0x0300, 0x0180 },
    /* hand */
    { 0x1e00, 0x1200, 0x1200, 0x1200, 0x1200, 0x13ff, 0x1249, 0x1249,
      0xf249, 0x9001, 0x9001, 0x9001, 0x8001, 0x8001, 0x8001, 0xffff },
};

static const uint8_t default_cursor_hotspots[8] = { 8, 7,  8, 7,  1, 1,  5, 0 };
static const uint8_t default_cursor_colors[4] = { 15, 15, 7, 8 };

/* resetCursors (the v5 engine's constructor) */
void resetCursors(void)
{
    memcpy(g.cursorImages, default_cursor_images, sizeof(g.cursorImages));
    memcpy(g.cursorHotspots, default_cursor_hotspots, sizeof(g.cursorHotspots));
}

/* setBuiltinCursor: the current shape in colour idx, transparent 0xFF, to the platform */
/* The port's: four pixels of a row at a time, from a table of the 16 nibbles in each of the
 * four colours (built once), bytes in memory order: no byte order assumed */
typedef uint32_t __attribute__((may_alias)) u32_alias;
static u32_alias nibblePixels[4][16];
static int nibblePixelsOk;

void setBuiltinCursor(int idx)
{
    const uint16_t *src = g.cursorImages[g.currentCursor];
    const u32_alias *pt;
    u32_alias *d = (u32_alias *)g.grabbedCursor;
    int i;
    typedef char grabbed_is_16x16[sizeof(g.grabbedCursor) >= 256 ? 1 : -1];
    typedef char grabbed_is_even[(offsetof(Scumm, grabbedCursor) & 1) ? -1 : 1];  /* 68000 */
    (void)sizeof(grabbed_is_16x16);
    (void)sizeof(grabbed_is_even);

    /* ScummVM fills the buffer with 0xFF, then sets bit j of row i at column 15 - j; the
     * buffer is the 16 x 16 image, so each byte is written once here, bit 15 leftmost (the
     * 68000 paid ~2 % of room 4 for a test per pixel, every other round: session 4) */
    if (!nibblePixelsOk) {
        int c, n, k;
        for (c = 0; c < 4; c++)
            for (n = 0; n < 16; n++) {
                uint8_t *p = (uint8_t *)&nibblePixels[c][n];
                for (k = 0; k < 4; k++)
                    p[k] = (n & (8 >> k)) ? default_cursor_colors[c] : 0xFF;
            }
        nibblePixelsOk = 1;
    }
    pt = nibblePixels[idx & 3];
    g.cursor.hotspotX = g.cursorHotspots[2 * g.currentCursor];
    g.cursor.hotspotY = g.cursorHotspots[2 * g.currentCursor + 1];
    g.cursor.width = 16;
    g.cursor.height = 16;
    for (i = 0; i < 16; i++, d += 4) {
        const unsigned bits = src[i];
        d[0] = pt[bits >> 12];
        d[1] = pt[(bits >> 8) & 15];
        d[2] = pt[(bits >> 4) & 15];
        d[3] = pt[bits & 15];
    }
    /* updateCursor: transparent colour 255 */
    plat_setCursor(g.grabbedCursor, g.cursor.width, g.cursor.height, g.cursor.hotspotX,
                   g.cursor.hotspotY);
}

/* ScummEngine_v5::animateCursor: every other round the next colour */
void animateCursor(void)
{
    if (g.cursor.animate) {
        if (!(g.cursor.animateIndex & 1))
            setBuiltinCursor((g.cursor.animateIndex >> 1) & 3);
        g.cursor.animateIndex++;
    }
}

/* updateCursor: the image as it is, to the platform (a load) */
void updateCursor(void)
{
    plat_setCursor(g.grabbedCursor, g.cursor.width, g.cursor.height, g.cursor.hotspotX,
                   g.cursor.hotspotY);
}

/* --- v6 (cursor.cpp ScummEngine_v6: setCursorHotspot, setCursorTransparency, grabCursor,
 * setCursorFromBuffer, setCursorFromImg, useIm01Cursor, useBompCursor).  No default cursor
 * at the start (ScummVM sets it only from its GUI) and no colour animation: the scripts give
 * the cursor an object's picture, from the current room or another (Sam & Max: room 93's
 * verbs, BOMP; room 94's inventory icons, SMAP strips).  The image is at most 1 KB here
 * (ScummVM's buffer: 8 KB); Sam & Max's cursor objects are 32 x 32 or 40 x 24 at most. */
/* bomp.cpp bompDecodeLine, setZero: runs of one colour or literal bytes, 255 written too */
void bompDecodeLine(uint8_t *dst, const uint8_t *src, int len)
{
    int num;
    uint8_t code;
    while (len > 0) {
        code = *src++;
        num = (code >> 1) + 1;
        if (num > len)
            num = len;
        len -= num;
        if (code & 1) {
            memset(dst, *src++, (size_t)num);
        } else {
            memcpy(dst, src, (size_t)num);
            src += num;
        }
        dst += num;
    }
}

void setCursorHotspot(int x, int y)
{
    g.cursor.hotspotX = x;
    g.cursor.hotspotY = y;
}

void setCursorTransparency(int a)
{
    int i, size = g.cursor.width * g.cursor.height;
    for (i = 0; i < size; i++)
        if (g.grabbedCursor[i] == (uint8_t)a)
            g.grabbedCursor[i] = 0xFF;
    updateCursor();
}

static int cursorSize(int w, int h)
{
    if (w * h > (int)sizeof(g.grabbedCursor)) {
        plat_error("setCursorFromImg: the cursor is too large");
        return 0;
    }
    g.cursor.width = w;
    g.cursor.height = h;
    g.cursor.animate = 0;
    return 1;
}

/* grabCursor: a rectangle of a virtual screen's pixels (screen coordinates; no xstart, as
 * vs->getBasePtr) */
void grabCursor(int x, int y, int w, int h)
{
    int virt = scumm_findVirtScreen(y);
    if (virt < 0)
        return;                             /* "grabCursor: invalid Y" */
    if (!cursorSize(w, h))
        return;
    plat_readVirtScreen(virt, x, y - scumm_virtscrTop(virt), w, h, g.grabbedCursor);
    updateCursor();
}

void setCursorFromImg(int img, int room, int imgindex)
{
    const uint8_t *obim, *cdhd, *imhd, *dataptr, *bomp, *flob;
    int w, h, idx = getObjectIndex(img);

    /* findObjectInRoom(foCodeHeader | foImageHeader | foCheckAlreadyLoaded, img, room) */
    if (idx != -1) {
        cdhd = findResourceData(MKTAG('C','D','H','D'), getOBCDFromObject(img));
        obim = getOBIMFromObjectData(&g.objs[idx]);
    } else if (room != g.roomResource && (flob = flob_peek(img, room)) != 0) {
        cdhd = findResourceData(MKTAG('C','D','H','D'), flob + 8);   /* a CD title: the disc's */
        obim = flob + 8 + rd32be(flob + 12);                          /* copy, not the room */
    } else {
        cdhd = findResourceData(MKTAG('C','D','H','D'), findObjectCodeInRoom(img, room));
        obim = findObjectImageInRoom(img, room);
    }
    if (!cdhd || !obim) {
        plat_error("setCursorFromImg: no such object");
        return;
    }
    imhd = findResourceData(MKTAG('I','M','H','D'), obim);
    setCursorHotspot((int16_t)rd16(imhd + 18), (int16_t)rd16(imhd + 20));   /* hotspot[0] */
    w = rd16(cdhd + 6) / 8;                 /* cdhd->v6.w, h */
    h = rd16(cdhd + 8) / 8;
    {
        static const char hex[] = "0123456789ABCDEF";
        dataptr = findResource(MKTAG('I','M', hex[(imgindex >> 4) & 15], hex[imgindex & 15]),
                               obim);
    }
    if (!dataptr) {
        plat_error("setCursorFromImg: no image");
        return;
    }
    if (rd32be(dataptr + 4) > 8192)
        plat_error("setCursorFromImg: Cursor image too large");
    bomp = findResource(MKTAG('B','O','M','P'), dataptr);
    w *= 8;
    h *= 8;
    if (!cursorSize(w, h))
        return;
    if (bomp) {
        /* useBompCursor: the block header and the BOMP's own skipped, w x h decoded */
        const uint8_t *src = bomp + 18;
        uint8_t *dst = g.grabbedCursor;
        int y;
        for (y = 0; y < h; y++) {
            bompDecodeLine(dst, src + 2, w);
            src += rd16(src) + 2;
            dst += w;
        }
    } else {
        /* useIm01Cursor: drawn into the main screen's corner, grabbed, the corner put back */
        plat_useIm01Cursor(dataptr, w, h, g.grabbedCursor);
    }
    updateCursor();
}

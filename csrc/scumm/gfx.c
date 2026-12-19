/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * gfx.c - the drawing bookkeeping the game logic can see: which strips of the screen each
 * actor covers and which strips were redrawn this frame (the gfx usage bits), and the redraw
 * flags they set.
 *
 * ScummVM usage_bits.cpp (set/clear/test), gfx.cpp markRectAsDirty (the bits), redrawBGAreas
 * and redrawBGStrip (v4: which strips; the pixels are the platform's), object.cpp
 * drawRoomObjects, drawRoomObject, drawObject (the strip loop), processDrawQue,
 * addObjectToDrawQue, clearDrawObjectQueue, markObjectRectAsDirty; actor.cpp
 * setActorRedrawFlags, resetActorBgs, processActors (the sort and the draw order).
 *
 * Why the logic needs it: an actor that shares a strip with another actor or with a redrawn
 * strip is redrawn, a redraw recomputes its scale (and so its speed) from its box, and
 * o5_actorFromPos finds actors by the strips they were drawn on.
 *
 * The pixels go to the platform at the points where ScummVM touches them, with ScummVM's own
 * arguments: Gdi::drawBitmap (redrawBGStrip, drawObject), Gdi::resetBackground
 * (resetActorBgs), markRectAsDirty's virtual-screen part, fadeIn and fadeOut.  On the PC the
 * reference renderer (csrc/ref/) is ScummVM's; on the Jaguar the GPU, Blitter and OP.
 */
#include <string.h>
#include "scumm.h"

#define NUM_STRIP_BITS 410                  /* gfxUsageBits[410 * 3] */

static uint32_t gfxUsageBits[NUM_STRIP_BITS * 3];
/* the actors' bits all sit in a strip's first word (setActorRedrawFlags, resetActorBgs) */
typedef char actor_bits_fit_one_word[(NUM_ACTORS - 1 <= 32) ? 1 : -1];
static uint8_t drawObjectQue[200];
static int drawObjectQueNr;
static int bgNeedsRedraw;

void gfx_clearUsageBits(void)
{
    memset(gfxUsageBits, 0, sizeof(gfxUsageBits));
}

void gfx_reset(void)
{
    memset(gfxUsageBits, 0, sizeof(gfxUsageBits));
    drawObjectQueNr = 0;
    bgNeedsRedraw = 0;
}

static void setGfxUsageBit(int strip, int bit)
{
    if (strip < 0 || strip >= NUM_STRIP_BITS || bit < 1 || bit > 96)
        plat_error("setGfxUsageBit: out of range");
    bit--;
    gfxUsageBits[3 * strip + bit / 32] |= (1u << (bit % 32));
}

int gfx_testUsageBit(int strip, int bit)
{
    if (strip < 0 || strip >= NUM_STRIP_BITS || bit < 1 || bit > 96)
        plat_error("testGfxUsageBit: out of range");
    bit--;
    return (gfxUsageBits[3 * strip + bit / 32] & (1u << (bit % 32))) != 0;
}

/* testGfxAnyUsageBits: any actor bit (DIRTY and RESTORED excluded) */
int gfx_testAnyUsageBits(int strip)
{
    static const uint32_t bitmask[3] = { 0xFFFFFFFF, 0xFFFFFFFF, 0x3FFFFFFF };
    int i;
    if (strip < 0 || strip >= NUM_STRIP_BITS)
        plat_error("testGfxAnyUsageBits: out of range");
    for (i = 0; i < 3; i++)
        if (gfxUsageBits[3 * strip + i] & bitmask[i])
            return 1;
    return 0;
}

/* markRectAsDirty: the usage bits (main screen, an actor's bit), then the virtual screen's
 * dirty strips, which are the platform's (the part ScummVM once called setVirtscreenDirty) */
void markRectAsDirty(int virt, int left, int right, int top, int bottom, int dirtybit)
{
    int lp, rp, h = scumm_virtscrHeight(virt);

    if (left > right || top > bottom)
        return;
    if (top > h || bottom < 0)
        return;
    if (top < 0)
        top = 0;
    if (bottom > h)
        bottom = h;
    if (virt == 0 && dirtybit) {
        lp = left / 8 + g.screenStartStrip;
        if (lp < 0)
            lp = 0;
        rp = (right + g.mainXStart) / 8;
        if (rp >= 200)
            rp = 200;
        /* setGfxUsageBit(lp..rp, dirtybit), its checks once (session 7: a call a strip was
         * ~5 % of the golf's 68000) */
        if (lp <= rp) {
            uint32_t *w, m;
            int b = dirtybit - 1;
            if (rp >= NUM_STRIP_BITS || dirtybit < 1 || dirtybit > 96)
                plat_error("setGfxUsageBit: out of range");
            w = &gfxUsageBits[3 * lp + b / 32];
            m = 1u << (b % 32);
            for (; lp <= rp; lp++, w += 3)
                *w |= m;
        }
    }
    plat_markRectAsDirty(virt, left, right, top, bottom);
}

/* restoreBackground: the rectangle (screen coordinates, right and bottom exclusive) gets
 * the background back, or the colour where there is none.  The virtual screen is found and
 * the rectangle clipped and marked here (USAGE_BIT_RESTORED on the main screen's strips);
 * the pixels are the platform's. */
void restoreBackground(int left, int top, int right, int bottom, int backColor)
{
    int virt, vtop;

    if (top < 0)
        top = 0;
    if (left >= right || top >= bottom)
        return;
    if ((virt = scumm_findVirtScreen(top)) < 0)
        return;
    if (left > g.screenWidth)
        return;
    vtop = scumm_virtscrTop(virt);
    top -= vtop;
    bottom -= vtop;
    /* Common::Rect::clip(vs->w, vs->h) */
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > g.screenWidth) right = g.screenWidth;
    if (bottom > scumm_virtscrHeight(virt)) bottom = scumm_virtscrHeight(virt);
    if (right < left) right = left;
    if (bottom < top) bottom = top;

    markRectAsDirty(virt, left, right, top, bottom, USAGE_BIT_RESTORED);
    if (bottom - top == 0)
        return;
    plat_restoreBackground(virt, left, top, right, bottom, backColor);
}

/* drawPixel (gfx.cpp): wScale 1 (no text surface multiplier), not the back buffer */
static void drawPixel(int virt, int x, int y, int color)
{
    if (x >= 0 && y >= 0 && g.screenWidth + 8 > x && g.screenHeight > y) {
        const int vy = y - scumm_virtscrTop(virt);         /* + _screenTop, 0 before v7 */
        plat_drawPixel(virt, x, vy, color);
        markRectAsDirty(virt, x, x + 1, vy, vy + 1, 0);
    }
}

/* drawLine (gfx.cpp), DOS: a colour given (the banner's); -1 alternates white and black, from
 * the current palette (getPaletteColorFromRGB: not used by MI1, so not transcribed) */
void drawLine(int x1, int y1, int x2, int y2, int color)
{
    int effX1, effY1, width, height, widthAccumulator, heightAccumulator, horizontalStrips;
    int originalHeight, canDrawPixel, virt;

    if ((virt = scumm_findVirtScreen(y1)) < 0)
        return;
    if (color == -1) {
        plat_error("drawLine: no colour (getPaletteColorFromRGB)");
        return;
    }
    effX1 = x1;
    effY1 = y1;
    width = x2 - x1 < 0 ? x1 - x2 : x2 - x1;
    height = y2 - y1 < 0 ? y1 - y2 : y2 - y1;
    originalHeight = height;
    if (height <= width)
        height = width;
    widthAccumulator = 0;
    heightAccumulator = 0;
    drawPixel(virt, x1, y1, color);
    if (height >= 0) {
        horizontalStrips = height + 1;
        do {
            widthAccumulator += width;
            canDrawPixel = 0;
            heightAccumulator += originalHeight;
            if (widthAccumulator > height) {
                canDrawPixel = 1;
                widthAccumulator -= height;
                effX1 += x2 - x1 < 0 ? -1 : 1;
            }
            if (heightAccumulator > height) {
                canDrawPixel = 1;
                heightAccumulator -= height;
                effY1 += y2 - y1 < 0 ? -1 : 1;
            }
            if (canDrawPixel)
                drawPixel(virt, effX1, effY1, color);
            horizontalStrips--;
        } while (horizontalStrips);
    }
}

void gfx_markActorRect(int left, int right, int top, int bottom, int dirtybit)
{
    markRectAsDirty(0, left, right, top, bottom, dirtybit);
}

/* redrawBGStrip: the strips are marked, and the room image drawn into them */
static void redrawBGStrip(int start, int num)
{
    int i, s = g.screenStartStrip + start;
    for (i = 0; i < num; i++)
        setGfxUsageBit(s + i, USAGE_BIT_DIRTY);
    if (g.roomImage)                         /* rooms 88 and 94 have none (world.c) */
        plat_drawBitmap(g.roomImage, s, 0, g.roomWidth, scumm_mainScreenHeight(), s, num, 0);
}

/* drawObject: the strips it touches, then its image into them.  ScummVM masks the height
 * (v < 7) on every draw. */
static void drawObject(int obj, int scrollType)
{
    ObjectData *od = &g.objs[obj];
    const uint8_t *img;
    int xpos, ypos, width, height, a, tmp, x, numstrip;

    if (bgNeedsRedraw)
        scrollType = 0;
    if (od->obj_nr == 0)
        return;

    xpos = od->x_pos / 8;
    ypos = od->y_pos;
    od->height &= 0xFFF8;
    width = od->width / 8;
    height = od->height;
    if (width == 0 || xpos > g.screenEndStrip || xpos + width < g.screenStartStrip)
        return;
    /* getObjectImage(getOBIMFromObjectData(od), state): GF_SMALL_HEADER, the OBIM + 8, one
     * image whatever the state (flobjects: not yet) */
    if (!od->OBIMoffset)
        plat_error("drawObject: an object with width and no image");
    if (!(g.game->features & GF_SMALL_HEADER)) {
        /* getObjectImage, v5: the IMnn block of the object's state (n in hex) */
        static const char hex[] = "0123456789ABCDEF";
        int st = getState(od->obj_nr);
        img = findResource(MKTAG('I','M', hex[(st >> 4) & 15], hex[st & 15]), getOBIMFromObjectData(od));
        if (!img)
            return;
    } else {
        img = g.roomImgPtr + od->OBIMoffset + 8;
    }
    /* An OI block of 8 bytes holds no image (MI1: 333 objects, exits and hotspots, drawn
     * only in a state other than 0; the church's exits 819 / 820 among them).  ScummVM points 8 bytes in, at the next block, and its drawStrip's
     * assertRange("screen strip") stops there; the original drew nothing, as the port does.
     * Reached in part 4: High Street's script 200 lets a ghost through the church door
     * (scripts 25 / 26 open and close 447 and its twin 819); the player who walks in while
     * it is open enters the church with 819 in state 1 (scumm_pc --bootparam 8989
     * --state-of 819:1 shows it).  Found in the first play-through on hardware.  ScummVM
     * knows the crash as bug #1191 and puts 819 back to 0 after loading a save only
     * (saveload.cpp: "for unknown reasons ... in old save games"); the cause is the race
     * above, in play. */
    if ((g.game->features & GF_SMALL_HEADER) && rd32(g.roomImgPtr + od->OBIMoffset) <= 8)
        return;

    x = 0xFFFF;
    for (a = numstrip = 0; a < width; a++) {
        tmp = xpos + a;
        if (tmp < g.screenStartStrip || g.screenEndStrip < tmp)
            continue;
        if (scrollType > 0 && g.screenStartStrip + scrollType <= tmp)
            continue;
        if (scrollType < 0 && tmp <= g.screenEndStrip + scrollType)
            continue;
        setGfxUsageBit(tmp, USAGE_BIT_DIRTY);
        if (tmp < x)
            x = tmp;
        numstrip++;
    }
    if (numstrip != 0) {
        int flags = od->flags | DB_OBJECT_MODE;
        /* "Sam & Max needs this to fix object-layering problems with the inventory and
         * conversation icons": their one mask masks every z-plane */
        if (g.game->id == GID_SAMNMAX && getClass(od->obj_nr, 22))   /* kObjectClassIgnoreBoxes */
            flags |= DB_DRAW_MASK_ON_ALL;
        g.drawingObject = od->obj_nr;        /* for a FATAL's message only */
        plat_drawBitmap(img, x, ypos, width * 8, height, x - xpos, numstrip, flags);
        g.drawingObject = 0;
    }
}

/* drawRoomObject: an object is drawn when its parents' states allow it */
static void drawRoomObject(int i, int arg)
{
    ObjectData *od = &g.objs[i];
    uint8_t a;

    if (i < 1 || od->obj_nr < 1 || !od->state)
        return;
    do {
        a = od->parentstate;
        if (!od->parent) {
            drawObject(i, arg);
            break;
        }
        od = &g.objs[od->parent];
    } while ((od->state & 0xF) == a);
}

static void drawRoomObjects(int arg)
{
    int i;
    if (g.game->id == GID_SAMNMAX) {
        /* "In Sam & Max, objects are drawn in reverse order": 1 up, and the state is
         * drawRoomObject's test only */
        for (i = 1; i < world_objsTop(); i++)
            if (g.objs[i].obj_nr > 0)
                drawRoomObject(i, arg);
        return;
    }
    for (i = world_objsTop() - 1; i > 0; i--)
        if (g.objs[i].obj_nr > 0 && (g.objs[i].state & 0xF))
            drawRoomObject(i, arg);
}

/* redrawBGAreas (v4).  stopTalk on a scroll stays in loop.c, where it was. */
static void redrawBGAreas(void)
{
    int i, diff, val = 0;

    if (!g.fullRedraw && bgNeedsRedraw) {
        for (i = 0; i != 40; i++)
            if (gfx_testUsageBit(g.screenStartStrip + i, USAGE_BIT_DIRTY))
                redrawBGStrip(i, 1);
    }

    diff = g.camera.cur_x - g.camera.last_x;
    if (!g.fullRedraw && diff == 8) {
        val = -1;
        redrawBGStrip(40 - 1, 1);            /* scrollLeft */
    } else if (!g.fullRedraw && diff == -8) {
        val = +1;
        redrawBGStrip(0, 1);                 /* scrollRight */
    } else if (g.fullRedraw || diff != 0) {
        /* clearFlashlight: the flashlight is not used by this game */
        bgNeedsRedraw = 0;
        redrawBGStrip(0, 40);
    }

    drawRoomObjects(val);
    bgNeedsRedraw = 0;
}

/* scummLoop_handleDrawing */
void gfx_handleDrawing(void)
{
    int i;
    if (g.camera.cur_x != g.camera.last_x || bgNeedsRedraw || g.fullRedraw)
        redrawBGAreas();
    for (i = 0; i < drawObjectQueNr; i++)    /* processDrawQue */
        if (drawObjectQue[i])
            drawObject(drawObjectQue[i], 0);
    drawObjectQueNr = 0;
}

void addObjectToDrawQue(int object)
{
    if (drawObjectQueNr >= (int)sizeof(drawObjectQue))
        plat_error("Draw Object Que overflow");
    drawObjectQue[drawObjectQueNr++] = (uint8_t)object;
}

void clearDrawObjectQueue(void)
{
    drawObjectQueNr = 0;
}

int gfx_bgNeedsRedraw(void)
{
    return bgNeedsRedraw;
}

/* markObjectRectAsDirty: an object removed or changed: its strips are redrawn */
void markObjectRectAsDirty(int obj)
{
    int i, strip;
    const int top = (uint16_t)obj ? world_objsTop() : NUM_LOCAL_OBJECTS;   /* 0: free slots */
    for (i = 1; i < top; i++) {
        if (g.objs[i].obj_nr == (uint16_t)obj) {
            if (g.objs[i].width != 0) {
                int minStrip = g.objs[i].x_pos / 8, maxStrip = g.objs[i].x_pos / 8 + g.objs[i].width / 8;
                if (minStrip < g.screenStartStrip)
                    minStrip = g.screenStartStrip;
                if (maxStrip > g.screenEndStrip + 1)
                    maxStrip = g.screenEndStrip + 1;
                for (strip = minStrip; strip < maxStrip; strip++)
                    setGfxUsageBit(strip, USAGE_BIT_DIRTY);
            }
            bgNeedsRedraw = 1;
            return;
        }
    }
}

/* --- the actors' side ------------------------------------------------------------------- */

/* setActorRedrawFlags: everyone on a full redraw, else an actor sharing a strip */
static void setActorRedrawFlags(void)
{
    int i, j;
    if (g.fullRedraw) {
        for (j = 1; j < NUM_ACTORS; j++)
            g.actors[j].needRedraw = 1;
    } else {
        /* Word by word: the actors' bits (1..12) are bits 0..11 of a strip's first word,
         * DIRTY and RESTORED the top two of its third.  For each actor bit set: is any
         * other bit of the strip set?  (testGfxAnyUsageBits, testGfxUsageBit,
         * testGfxOtherUsageBits, folded; the 68000 pays dearly for the calls.) */
        /* An actor bit set "with any other bit of the strip set" is: the strip's words hold
         * a second bit besides it, in w0 (w0 & (w0 - 1)) or in the other two.  So every
         * actor of such a strip is flagged, none of a strip holding one bit alone: one mask
         * over the strips, then the actors (session 4: two loops of 40 x 12 were 3 % of
         * room 4). */
        const uint32_t *w;
        uint32_t flag = 0;
        if (g.screenStartStrip < 0 || g.screenStartStrip + 40 > NUM_STRIP_BITS)
            plat_error("setActorRedrawFlags: strips out of range");
        w = &gfxUsageBits[3 * g.screenStartStrip];
        for (i = 0; i < 40; i++, w += 3) {
            const uint32_t w0 = w[0];
            if (w0 && ((w0 & (w0 - 1)) || w[1] || w[2]))
                flag |= w0;
        }
        for (j = 1; flag && j < NUM_ACTORS; j++, flag >>= 1)
            if (flag & 1)
                g.actors[j].needRedraw = 1;
    }
}

/* resetActorBgs: the strips of an actor about to be redrawn (or hidden) are freed */
static void resetActorBgs(void)
{
    int i, j;
    uint32_t freed = 0;
    /* Whether an actor's strips are freed does not depend on the strip: one mask, then two
     * ANDs per strip (DIRTY = bit 31, RESTORED = bit 30 of the third word). */
    for (j = 1; j < NUM_ACTORS; j++) {
        const Actor *a = &g.actors[j];
        if ((a->top != 0x7FFFFFFF && a->needRedraw) || a->needBgReset)
            freed |= 1u << (j - 1);
    }
    if (g.screenStartStrip < 0 || g.screenStartStrip + 40 > NUM_STRIP_BITS)
        plat_error("resetActorBgs: strips out of range");
    {
        /* The port's: ScummVM resets strip by strip, each strip's actors in turn; here the
         * strips first (the bits), then each actor's runs of strips side by side, one call a
         * run (session 4: one blit instead of one per 8-pixel strip).  Every reset copies the
         * same back buffer's pixels into the front buffer, so the order does not show. */
        uint32_t *w = &gfxUsageBits[3 * g.screenStartStrip], resetBits[40], all = 0;
        for (i = 0; i < 40; i++, w += 3) {
            const uint32_t w0 = w[0], w2 = w[2];
            const uint32_t reset = w0 & freed;
            if (w2 & 0xC0000000u)
                w[2] = w2 & ~0xC0000000u;    /* DIRTY, RESTORED */
            resetBits[i] = reset;
            if (!reset)
                continue;                    /* w[0] & ~freed is w[0] */
            all |= reset;
            w[0] = w0 & ~freed;
        }
        for (j = 1; all; j++, all >>= 1) {
            const Actor *a = &g.actors[j];
            const uint32_t bit = 1u << (j - 1);
            if (!(all & 1) || a->bottom - a->top < 0)
                continue;
            {
                const uint32_t *p = resetBits, *const end = resetBits + 40;
                while (p < end) {
                    const uint32_t *q;
                    if (!(*p & bit)) {
                        p++;
                        continue;
                    }
                    for (q = p + 1; q < end && (*q & bit); q++)
                        ;
                    plat_resetBackground(a->top, a->bottom, (int)(p - resetBits), (int)(q - p));
                    p = q;
                }
            }
        }
    }
    for (i = 1; i < NUM_ACTORS; i++)
        g.actors[i].needBgReset = 0;
}

/* processActors: sorted by y (a bubble of swaps, as ScummVM), drawn, animated */
static void processActors(void)
{
    Actor *sorted[NUM_ACTORS];
    int n = 0, i, j;

    for (i = 1; i < NUM_ACTORS; i++)
        if (actor_inCurrentRoom(&g.actors[i]))
            sorted[n++] = &g.actors[i];
    if (!n)
        return;
    costume_beginPass();

    /* ScummVM's double loop (for j, for i: swap when key j < key i) sorts by y, ascending.
     * Sam & Max: "uses a stable sorting method" (bug #2064), at the same y the actor's number
     * counts: the keys (y, number) are then all different, and any sort gives the order the
     * double loop gives; here an insertion sort (session 7: n^2 compares were ~2.5 % of the
     * golf).  The other games keep the double loop (equal y: its own order). */
    if (g.game->id == GID_SAMNMAX) {
        for (j = 1; j < n; j++) {
            Actor *t = sorted[j];
            for (i = j; i > 0 && (sorted[i - 1]->y > t->y ||
                                  (sorted[i - 1]->y == t->y && sorted[i - 1]->number > t->number)); i--)
                sorted[i] = sorted[i - 1];
            sorted[i] = t;
        }
    } else {
        for (j = 0; j < n; ++j) {
            for (i = 0; i < n; ++i) {
                int sc1 = sorted[j]->y, sc2 = sorted[i]->y;     /* _layer is 0 before v7 */
                if (sc1 < sc2) {
                    Actor *t = sorted[i];
                    sorted[i] = sorted[j];
                    sorted[j] = t;
                }
            }
        }
    }
    for (i = 0; i < n; i++) {
        Actor *a = sorted[i];
        if (a->costume) {
            PROF(14);
            actor_drawCostume(a);
            PROF(15);
            actor_animateCostume(a);
            PROF(13);
        }
    }
}

/* ScummEngine_v5::scummLoop_handleActors (the flashlight is not used by this game) */
void gfx_handleActors(void)
{
    setActorRedrawFlags();
    PROF(12);
    resetActorBgs();
    PROF(13);
    processActors();
}

/* --- save and load ---------------------------------------------------------------------- */
void gfx_saveLoad(Ser *s)
{
    SER_ARR(s, gfxUsageBits);
    SER(s, bgNeedsRedraw);
}

/* a ScummVM save's gfx usage bits and _bgNeedsRedraw (csrc/pc/svm_import.c) */
void gfx_import(const uint32_t *bits, int bgRedraw)
{
    memcpy(gfxUsageBits, bits, sizeof(gfxUsageBits));
    bgNeedsRedraw = bgRedraw;
}

void gfx_afterLoad(void)
{
    drawObjectQueNr = 0;
}

void gfx_drawObject(int idx, int scrollType)
{
    drawObject(idx, scrollType);
}

/* o6_kernelSetFunctions 6: the whole room drawn again, the actors with it, before a fadeIn */
void gfx_kernelRedraw(void)
{
    g.fullRedraw = 1;
    redrawBGAreas();
    setActorRedrawFlags();
    processActors();
}

/* --- BOMP (bomp.cpp: bompScaleFuncX, bompApplyShadow0/1/3, setupBompScale, drawBomp; no
 * mask, no actor palette, no mirror: the blast objects' call), onto a window laid out as
 * ScummVM's main screen: dst its pixel (0, 0) (getPixels(vs, 0, 0)), pitch, w x h.  Both
 * platforms draw with it: the PC's reference renderer into its front buffer, the Jaguar's
 * 68000 into FRONTBUF (the same layout) once the GPU has done the queue. ------------------- */
static void bompScaleFuncX(uint8_t *line, const uint8_t *scaling, uint8_t skip, int size)
{
    uint8_t *p1 = line, *p2 = line, tmp = *scaling++;
    while (size--) {
        if ((skip & tmp) == 0)
            *p1++ = *p2;
        p2++;
        skip >>= 1;
        if (skip == 0) {
            skip = 128;
            tmp = *scaling++;
        }
    }
}

static int setupBompScale(uint8_t *scaling, int size, uint8_t scale)
{
    static const int offsets[8] = { 3, 2, 1, 0, 7, 6, 5, 4 };
    const uint8_t *scaleTable;
    int count, bitsCount = 0, i;

    count = 256 - size / 2;
    if (count < 0 || count >= 768)
        plat_error("setupBompScale: size");
    scaleTable = bigCostumeScaleTable + count;
    count = (size + 7) / 8;
    while (count--) {
        uint8_t scaleMask = 0;
        for (i = 0; i < 8; i++) {
            scaleMask <<= 1;
            if (scale < scaleTable[offsets[i]])
                scaleMask |= 1;
            else
                bitsCount++;
        }
        scaleTable += 8;
        *scaling++ = scaleMask;
    }
    size &= 7;
    if (size != 0) {
        --scaling;
        if ((*scaling & (0x80 >> size)) == 0) {
            *scaling |= (uint8_t)(0x80 >> size);
            bitsCount--;
        }
    }
    return bitsCount;
}

/* drawBomp's walk down the lines (bomp.cpp drawBomp: setupBompScale, the clipping, the rows
 * scaled away and above the window skipped): line(ctx, runs, row, srcw, clipLeft, clipRight,
 * scalingX) for each line drawn, runs its RLE (after the line's 2-byte length), row the
 * address of its output pixel 0 (win + the row's offset + x), scalingX the x scale's bits
 * (setupBompScale into the caller's 64 bytes) or 0.  The line's pixels are decoded (srcw),
 * compacted by scalingX, and those from clipLeft to clipRight - 1 drawn (session 7: the
 * Jaguar's GPU draws each line, GQ_BOMP; the PC and the shadows, bomp_drawLine). */
void bomp_lines(uint8_t *win, int pitch, int vw, int vh, const uint8_t *src, int srcw, int srch,
                int x, int y, int scaleX, int scaleY, uint8_t *scalingX, BompLineFn line,
                void *ctx)
{
    uint8_t scalingY[64], *dst;
    const uint8_t *scalingYPtr = 0;
    uint8_t skipYBits = 0x80, skipYNew = 0, tmp;
    int clipLeft, clipTop, clipRight, clipBottom, posY = 0;

    if (srcw > 1024 || (scaleX != 255 && srcw > 512) || (scaleY != 255 && srch > 512))
        plat_error("drawBomp: too big");
    clipLeft = x < 0 ? -x : 0;
    clipTop = y < 0 ? -y : 0;
    clipRight = srcw;
    if (clipRight > vw - x)
        clipRight = vw - x;
    clipBottom = srch;
    if (clipBottom > vh - y)
        clipBottom = vh - y;
    /* bd.dst.getBasePtr(x + clip.left, y): the visible window's (vs->getPixels(0, 0)); here
     * the line's pixel 0, x */
    dst = win + (long)y * pitch + x;
    if (scaleY != 255) {
        int scaleBottom = setupBompScale(scalingY, srch, (uint8_t)scaleY);
        scalingYPtr = scalingY;
        skipYNew = *scalingYPtr++;
        skipYBits = 0x80;
        if (clipBottom > scaleBottom)
            clipBottom = scaleBottom;
    }
    if (scaleX != 255) {
        int scaleRight = setupBompScale(scalingX, srcw, (uint8_t)scaleX);
        if (clipRight > scaleRight)
            clipRight = scaleRight;
    } else {
        scalingX = 0;
    }
    if (clipRight - clipLeft <= 0)
        return;
    while (posY < clipBottom) {
        const uint8_t *runs = src + 2;
        src += rd16(src) + 2;
        if (scaleY != 255) {
            tmp = skipYNew & skipYBits;
            skipYBits /= 2;
            if (skipYBits == 0) {
                skipYBits = 0x80;
                skipYNew = *scalingYPtr++;
            }
            if (tmp != 0)
                continue;
        }
        if (clipTop > 0)
            clipTop--;
        else
            line(ctx, runs, dst, srcw, clipLeft, clipRight, scalingX);
        posY++;
        dst += pitch;
    }
}

/* one line as bomp.cpp draws it: bompDecodeLine, bompScaleFuncX, then the pixels from
 * clipLeft to clipRight - 1 (255 transparent, the shadow modes); ctx: the shadow mode */
void bomp_drawLine(void *ctx, const uint8_t *runs, uint8_t *row, int srcw, int clipLeft,
                   int clipRight, const uint8_t *scalingX)
{
    uint8_t lineBuffer[1024];
    const int shadowMode = *(const int *)ctx;
    const uint8_t *lb = lineBuffer + clipLeft;
    uint8_t *d = row + clipLeft;
    int i;
    bompDecodeLine(lineBuffer, runs, srcw);
    if (scalingX)
        bompScaleFuncX(lineBuffer, scalingX, 0x80, srcw);
    for (i = clipLeft; i < clipRight; i++, lb++, d++) {
        uint8_t c = *lb;
        if (c == 255)
            continue;
        if (shadowMode == 1) {
            if (c == 13)
                c = g.shadowPalette[*d];
        } else if (shadowMode == 3) {
            if (c < 8)
                plat_error("drawBomp: shadow mode 3 (a 256 x 8 shadow table)");
        } else if (shadowMode != 0) {
            plat_error("drawBomp: unknown shadow mode");
        }
        *d = c;
    }
}

void bomp_draw(uint8_t *win, int pitch, int vw, int vh, const uint8_t *src, int srcw, int srch,
               int x, int y, int scaleX, int scaleY, int shadowMode)
{
    uint8_t scalingX[64];
    bomp_lines(win, pitch, vw, vh, src, srcw, srch, x, y, scaleX, scaleY, scalingX,
               bomp_drawLine, &shadowMode);
}

/* --- v6 blast objects (object.cpp enqueueObject, drawBlastObjects, drawBlastObject,
 * removeBlastObjects, restoreBlastObjectRect; gfx.cpp ScummEngine_v6::drawDirtyScreenParts).
 * An object's BOMP image drawn onto the main screen for one frame only: queued by the
 * scripts, drawn just before the screen is updated, then the background put back under it
 * (its strips reset, marked dirty), so the next frame shows it only if queued again.  Not in
 * the save (ScummVM's queue is empty whenever it saves: drawn and removed in one go). */
typedef struct {
    int number, left, top, right, bottom, scaleX, scaleY, image, mode;
} BlastObject;
static BlastObject blastQueue[200];         /* ScummEngine_v6::_blastObjectQueue[200] */
static int blastQueuePos;

void enqueueObject(int number, int x, int y, int w, int h, int scaleX, int scaleY, int image,
                   int mode)
{
    BlastObject *eo;
    int idx;

    if (blastQueuePos >= (int)(sizeof(blastQueue) / sizeof(blastQueue[0]))) {
        plat_error("enqueueObject: overflow");
        return;
    }
    idx = getObjectIndex(number);
    if (idx < 0) {
        plat_error("enqueueObject: no such object");
        return;
    }
    eo = &blastQueue[blastQueuePos++];
    eo->number = number;
    eo->left = x;
    eo->top = y;                            /* + _screenTop: 0 before v7 */
    eo->right = eo->left + (w ? w : g.objs[idx].width);
    eo->bottom = eo->top + (h ? h : g.objs[idx].height);
    eo->scaleX = scaleX;
    eo->scaleY = scaleY;
    eo->image = image;
    eo->mode = mode;
}

/* getObjectImage (v5, v6): the IMnn block of that image number (n in hex) */
static const uint8_t *getObjectImage(const uint8_t *obim, int n)
{
    static const char hex[] = "0123456789ABCDEF";
    return findResource(MKTAG('I','M', hex[(n >> 4) & 15], hex[n & 15]), obim);
}

static void drawBlastObject(const BlastObject *eo)
{
    const uint8_t *ptr, *img, *bomp;
    int objnum = getObjectIndex(eo->number), w, h, shadow;

    if (objnum == -1 || eo->number < 30) {
        plat_error("drawBlastObject: not a blast object");
        return;
    }
    ptr = getOBIMFromObjectData(&g.objs[objnum]);
    if (!ptr) {
        plat_error("BlastObject: object image not found");
        return;
    }
    img = getObjectImage(ptr, eo->image);
    if (!img)
        img = getObjectImage(ptr, 1);       /* "Backward compatibility with samnmax blast objects" */
    bomp = img ? findResourceData(MKTAG('B','O','M','P'), img) : 0;
    if (!bomp) {
        plat_error("drawBlastObject: not a blast object (no BOMP)");
        return;
    }
    w = rd16(bomp + 2);
    h = rd16(bomp + 4);
    /* a scaled one has no shadow */
    shadow = (eo->scaleX != 255 || eo->scaleY != 255) ? 0 : eo->mode;
    plat_drawBomp(bomp + 10, w, h, eo->left, eo->top, eo->scaleX & 0xFF, eo->scaleY & 0xFF,
                  shadow);
    markRectAsDirty(0, eo->left, eo->left + w, eo->top, eo->top + h, 0);
}

static void restoreBlastObjectRect(const BlastObject *eo)
{
    int left = eo->left, top = eo->top, right = eo->right, bottom = eo->bottom;
    int vh = scumm_virtscrHeight(0), leftStrip, rightStrip;

    /* Common::Rect::clip(vs->w, vs->h) */
    if (left < 0) left = 0;
    if (top < 0) top = 0;
    if (right > g.screenWidth) right = g.screenWidth;
    if (bottom > vh) bottom = vh;
    if (right - left <= 0 || bottom - top <= 0)
        return;
    leftStrip = left / 8;
    rightStrip = (right + (g.mainXStart % 8)) / 8;
    if (rightStrip > g.screenWidth / 8 - 1)
        rightStrip = g.screenWidth / 8 - 1;
    plat_resetBackground(top, bottom, leftStrip, rightStrip - leftStrip + 1);
    markRectAsDirty(0, left, right, top, bottom, USAGE_BIT_RESTORED);
}

/* ScummEngine_v6::drawDirtyScreenParts (v6: no blast texts): the blast objects drawn, the
 * screen updated, the blast objects taken away again */
void drawDirtyScreenParts(void)
{
    int i;
    for (i = 0; i < blastQueuePos; i++)
        drawBlastObject(&blastQueue[i]);
    plat_drawDirtyScreenParts();
    for (i = 0; i < blastQueuePos; i++)
        restoreBlastObjectRect(&blastQueue[i]);
    blastQueuePos = 0;
}

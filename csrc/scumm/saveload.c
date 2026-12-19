/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * saveload.c - the game's state saved and loaded (ScummVM saveload.cpp, saveLoadWithSerializer
 * and loadState: what a v4 game needs of them).
 *
 * One function serializes both ways (a Ser loading or saving), as ScummVM's Serializer does;
 * the fields are little-endian of their C width (int is 32 bits on the PC and the Jaguar), so
 * one save serves both.  Pointers into the game image become (disk, offset); pointers the
 * room or the charset give are made again after a load.  Not ScummVM's file format: its
 * header, its resource lists and its versions are not needed here.
 *
 * Taken at scummLoop's handleSaveLoad (loop.c), between the music timer and runAllScripts:
 * no script runs then, so the VM's state is its slots, their offsets and their locals.
 * A load rebuilds what ScummVM's loadState rebuilds: the room's static data, the screens,
 * the buffers, a complete redraw, the palette, the music started again at its position.
 */
#include <stddef.h>
#include <string.h>
#include "scumm.h"
#include "imuse.h"

#define SAVE_MAGIC   0x4A4D4953UL            /* "JMIS" */
#define SAVE_VERSION 7                       /* 7: the header's state size 0 (the packed
                                                stream's own header has it: one pass); 6: the copies of the cache (inventory, flobjects, verbs, names) in the heap part; 5: the v6 arrays (the heap); 4: 30 actors, 8 sounds and the animation
                                                variables each (jag-samnmax: older saves are
                                                not read); 3: the flobjects' rooms; 2: strings of STRING_MAX
                                                (320); 1: of 256 */

/* --- the serializer ---------------------------------------------------------------------- */
/* The bytes in and out.  Three ways: a plain buffer (buf); the packed stream (pk: "JMIZ"'s
 * runs of zeros as 0, n, made or undone byte by byte, so no buffer holds the whole state:
 * Sam & Max's is ~147 KB unpacked, ~40-60 KB packed); neither, only counted (a save's first
 * pass: the state's size, which its header carries, and the packed size). */
static void pk_put(Ser *s, uint8_t b)
{
    if (s->pk && s->pkPos >= s->pkMax) {
        s->err = 1;
        return;
    }
    if (s->pk)
        s->pk[s->pkPos] = b;
    s->pkPos++;
}

static void pk_flush(Ser *s)
{
    if (s->zrun) {
        pk_put(s, 0);
        pk_put(s, (uint8_t)s->zrun);
        s->zrun = 0;
    }
}

/* The packed stream's loops run on locals: on the Jaguar's 68000 a save of Sam & Max is ~140 KB
 * through here (the first version, a field access per byte, took 3.4 s to load one).  Two
 * tight loops (session 12: a pass took ~4 s): a run of zeros counted a long at a time where
 * aligned (~85 KB of a save are zeros), then emitted as its 0, 255 pairs and the rest kept in
 * zrun, exactly as counting them one by one; a run of other bytes copied as they are. */
typedef uint32_t __attribute__((may_alias)) u32_alias;
#define HAS_ZERO(x) (((x) - 0x01010101u) & ~(x) & 0x80808080u)   /* a byte of x is 0 */

static void put(Ser *s, const uint8_t *p, uint32_t n)
{
    if (s->pos + n > s->max) {
        s->err = 1;
        return;
    }
    s->pos += n;
    if (s->buf) {
        memcpy(s->buf + s->pos - n, p, n);
    } else {
        uint8_t *const out = s->pk;
        uint32_t o = s->pkPos, z = s->zrun;
        const uint32_t omax = out ? s->pkMax : 0xFFFFFFFFu;
        const uint8_t *const end = p + n;
        while (p < end) {
            const uint8_t *q = p, *lim;
            if (!*p) {
                for (;;) {
                    if (!((uintptr_t)q & 3))
                        while (end - q >= 4 && !*(const u32_alias *)q)
                            q += 4;
                    if (q >= end || *q)
                        break;
                    q++;
                }
                z += (uint32_t)(q - p);
                p = q;
                while (z >= 255) {
                    if (o + 2 > omax)
                        goto full;
                    if (out) {
                        out[o] = 0;
                        out[o + 1] = 255;
                    }
                    o += 2;
                    z -= 255;
                }
                continue;
            }
            if (z) {
                if (o + 2 > omax)
                    goto full;
                if (out) {
                    out[o] = 0;
                    out[o + 1] = (uint8_t)z;
                }
                o += 2;
                z = 0;
            }
            lim = omax - o < (uint32_t)(end - p) ? p + (omax - o) : end;
            if (out) {
                uint8_t *w = out + o;
                while (q < lim && *q)
                    *w++ = *q++;
            } else {
                while (q < lim && *q)
                    q++;
            }
            o += (uint32_t)(q - p);
            p = q;
            if (p == lim && p < end && *p)
                goto full;                       /* no room for the next byte */
        }
        s->pkPos = o;
        s->zrun = z;
        return;
full:
        s->pkPos = o;
        s->zrun = z;
        s->err = 1;
    }
}

static void get(Ser *s, uint8_t *p, uint32_t n)
{
    const uint8_t *q, *end;
    uint32_t z;
    if (s->pos + n > s->max) {
        s->err = 1;
        return;
    }
    s->pos += n;
    if (s->buf) {
        memcpy(p, s->buf + s->pos - n, n);
        return;
    }
    q = s->pk + s->pkPos;
    end = s->pk + s->pkMax;
    z = s->zrun;
    while (n) {
        uint32_t m;
        if (z) {                                 /* a run of zeros */
            m = z < n ? z : n;
            memset(p, 0, m);
            p += m;
            n -= m;
            z -= m;
            continue;
        }
        m = (uint32_t)(end - q);                 /* the bytes as they are, up to a 0 */
        if (m > n)
            m = n;
        if (m >= 16) {                           /* a long stretch (strings, the heap's
                                                    blocks): its end found a long at a time,
                                                    then copied in one go */
            const uint8_t *e = q, *const lim = q + m;
            uint32_t k;
            while (e < lim && *e && ((uintptr_t)e & 3))
                e++;
            if (e < lim && *e) {
                while (lim - e >= 4 && !HAS_ZERO(*(const u32_alias *)e))
                    e += 4;
                while (e < lim && *e)
                    e++;
            }
            k = (uint32_t)(e - q);
            memcpy(p, q, k);
            p += k;
            q += k;
            n -= k;
            m = 0;
        }
        while (m && *q) {
            *p++ = *q++;
            m--;
            n--;
        }
        if (!n)
            break;
        if (q + 2 > end || q[1] == 0) {          /* 0, n (1..255) */
            s->err = 1;
            return;
        }
        z = q[1];
        q += 2;
    }
    s->pkPos = (uint32_t)(q - s->pk);
    s->zrun = z;
}

/* A field.  The packed stream's two common cases without a call: loading, a field inside a run
 * of zeros (most of a save) or made of bytes as they are; saving, a 0 that lengthens the run.
 * A save of Sam & Max has tens of thousands of fields: three calls each cost the Jaguar's
 * 68000 most of a 5 s load. */
void ser_int(Ser *s, void *p, int size, int isSigned)
{
    const uint32_t n = (uint32_t)size;
    uint8_t b[4];
    uint32_t v = 0;
    int i;
    if (s->err)
        return;
    if (s->loading) {
        if (!s->buf && s->pos + n <= s->max) {
            if (s->zrun >= n) {                  /* inside a run of zeros */
                s->zrun -= n;
                s->pos += n;
                goto store;
            }
            if (!s->zrun && s->pkPos + n <= s->pkMax) {
                const uint8_t *q = s->pk + s->pkPos;
                if (q[0] && (n < 2 || (q[1] && (n < 3 || (q[2] && q[3]))))) {
                    for (i = size - 1; i >= 0; i--)
                        v = v << 8 | q[i];
                    s->pkPos += n;
                    s->pos += n;
                    goto sign;
                }
            }
        }
        get(s, b, n);
        if (s->err)
            return;
        for (i = 0; i < size; i++)
            v |= (uint32_t)b[i] << (8 * i);
sign:
        if (isSigned && size < 4 && (v & (1UL << (8 * size - 1))))
            v |= ~0UL << (8 * size);             /* sign-extended */
store:
        if (size == 1)
            *(uint8_t *)p = (uint8_t)v;
        else if (size == 2)
            *(uint16_t *)p = (uint16_t)v;
        else
            *(uint32_t *)p = v;
    } else {
        if (size == 1)
            v = *(uint8_t *)p;
        else if (size == 2)
            v = *(uint16_t *)p;
        else
            v = *(uint32_t *)p;
        if (!v && !s->buf && s->zrun + n < 255 && s->pos + n <= s->max) {
            s->zrun += n;                        /* the run of zeros goes on */
            s->pos += n;
            return;
        }
        for (i = 0; i < size; i++)
            b[i] = (uint8_t)(v >> (8 * i));
        put(s, b, n);
    }
}

/* a field of a struct table (below, ser_fields): its offset, its width (1, 2, 4), signed,
 * how many (an array) */
struct SerField_ {
    uint32_t off;
    uint8_t size, sgn;
    uint16_t count;
};

/* SER_ARR: an array of fields.  Loading packed, the elements inside a run of zeros go at once
 * (most of the 800 variables, the class data ...); the others one by one. */
static void fields_load(Ser *s, uint8_t *b, const struct SerField_ *f, uint32_t nf);
static void fields_save(Ser *s, const uint8_t *b, const struct SerField_ *f, uint32_t nf);

void ser_arr(Ser *s, void *a, int size, uint32_t count, int isSigned)
{
    uint8_t *p = (uint8_t *)a;
    const uint32_t n = (uint32_t)size;
    if (s->err)
        return;
    if (!s->buf && count <= 0xFFFFu && s->pos + n * count <= s->max) {
        const struct SerField_ f = { 0, (uint8_t)size, (uint8_t)isSigned, (uint16_t)count };
        s->pos += n * count;                     /* the struct tables' loop (session 13) */
        if (s->loading)
            fields_load(s, p, &f, 1);
        else
            fields_save(s, p, &f, 1);
        return;
    }
    while (count) {
        if (s->err)
            return;
        if (s->loading && !s->buf && s->zrun >= n) {
            uint32_t k = s->zrun / n;
            if (k > count)
                k = count;
            k *= n;
            if (s->pos + k > s->max) {
                s->err = 1;
                return;
            }
            memset(p, 0, k);
            p += k;
            count -= k / n;
            s->zrun -= k;
            s->pos += k;
            continue;
        }
        ser_int(s, p, size, isSigned);
        p += n;
        count--;
    }
}

void ser_bytes(Ser *s, void *p, uint32_t n)
{
    if (s->err)
        return;
    if (s->loading)
        get(s, (uint8_t *)p, n);
    else
        put(s, (const uint8_t *)p, n);
}

/* a pointer into the game image's files: (file 1-4, offset), file 0 = none */
void ser_imgptr(Ser *s, const uint8_t **p)
{
    uint8_t disk = 0;
    uint32_t offs = 0;
    int d;
    if (!s->loading && *p) {
        for (d = 1; d <= 4; d++)
            if (g.img->file[d] && *p >= g.img->file[d] && *p < g.img->file[d] + g.img->file_size[d]) {
                disk = (uint8_t)d;
                offs = (uint32_t)(*p - g.img->file[d]);
                break;
            }
        if (!disk)
            plat_error("save: a pointer outside the game image");
    }
    SER(s, disk);
    SER(s, offs);
    if (s->loading)
        *p = disk ? g.img->file[disk] + offs : 0;
}

/* --- the fields of a struct by a table (session 13) ---------------------------------------
 * A load of Sam & Max's state on the Jaguar was 4.3 s, ~80% of it the serializer: ~11 000
 * fields, one call each (~1350 cycles of the 68000 a field).  The structs the state is mostly
 * made of (actors, objects, verbs, script slots) go through one loop instead, the stream's
 * position, its run of zeros and the state's position in locals; the bytes are exactly
 * those of ser_int / ser_arr / ser_bytes field by field (each field little-endian of its C
 * width, a byte array as it is), so the saves are the same.  A field: its offset, its width
 * (1, 2, 4), signed, how many (an array). */
typedef struct SerField_ SerField;
#define SF_SGN(x) (((__typeof__(x))-1) < 0)
#define SF(T, m) { offsetof(T, m), sizeof(((T *)0)->m), SF_SGN(((T *)0)->m), 1 }
#define SFA(T, m) { offsetof(T, m), sizeof(((T *)0)->m[0]), SF_SGN(((T *)0)->m[0]),            \
                    sizeof(((T *)0)->m) / sizeof(((T *)0)->m[0]) }
#define SFN(f) (sizeof(f) / sizeof((f)[0]))

/* the generic way: field by field (a plain buffer, or a stream cut short) */
static void fields_slow(Ser *s, uint8_t *b, const SerField *f, uint32_t nf)
{
    for (; nf; nf--, f++) {
        if (f->count == 1)
            ser_int(s, b + f->off, f->size, f->sgn);
        else
            ser_arr(s, b + f->off, f->size, f->count, f->sgn);
    }
}

static void fields_load(Ser *s, uint8_t *b, const SerField *f, uint32_t nf)
{
    const uint8_t *q = s->pk + s->pkPos;
    const uint8_t *const end = s->pk + s->pkMax;
    uint32_t z = s->zrun;
    for (; nf; nf--, f++) {
        uint8_t *d = b + f->off;
        const uint32_t sz = f->size;
        uint32_t k = f->count;
        while (k) {
            uint32_t v = 0, i;
            if (z >= sz) {                       /* inside a run of zeros: as many as it holds */
                uint32_t m = sz == 1 ? z : sz == 2 ? z >> 1 : z >> 2;
                if (m > k)
                    m = k;
                if (m == 1) {
                    if (sz == 1)
                        *d = 0;
                    else if (sz == 2)
                        *(uint16_t *)d = 0;
                    else
                        *(uint32_t *)d = 0;
                } else {
                    memset(d, 0, sz == 1 ? m : sz == 2 ? m << 1 : m << 2);
                }
                m = sz == 1 ? m : sz == 2 ? m << 1 : m << 2;
                d += m;
                z -= m;
                k -= sz == 1 ? m : sz == 2 ? m >> 1 : m >> 2;
                continue;
            }
            for (i = 0; i < sz; i++) {           /* a byte: a literal, or a zero of a run */
                if (!z) {
                    if (q >= end)
                        goto cut;
                    if (*q) {
                        v |= (uint32_t)*q++ << (i << 3);
                        continue;
                    }
                    if (q + 2 > end || !q[1])
                        goto cut;
                    z = q[1];
                    q += 2;
                }
                z--;
            }
            if (sz == 1) {
                *d = (uint8_t)v;
            } else if (sz == 2) {
                if (f->sgn && (v & 0x8000u))
                    v |= 0xFFFF0000u;
                *(uint16_t *)d = (uint16_t)v;
            } else {
                *(uint32_t *)d = v;
            }
            d += sz;
            k--;
        }
    }
    s->pkPos = (uint32_t)(q - s->pk);
    s->zrun = z;
    return;
cut:
    s->err = 1;
}

/* a byte out (the stream's 0, n pairs and literals); 0 when the buffer is full */
#define PK_OUT(x)                                                                              \
    do {                                                                                       \
        if (o >= omax)                                                                         \
            goto full;                                                                         \
        if (out)                                                                               \
            out[o] = (uint8_t)(x);                                                             \
        o++;                                                                                   \
    } while (0)

static void fields_save(Ser *s, const uint8_t *b, const SerField *f, uint32_t nf)
{
    uint8_t *const out = s->pk;
    const uint32_t omax = out ? s->pkMax : 0xFFFFFFFFu;
    uint32_t o = s->pkPos, z = s->zrun;
    for (; nf; nf--, f++) {
        const uint8_t *d = b + f->off;
        const uint32_t sz = f->size;
        uint32_t k = f->count;
        for (; k; k--, d += sz) {
            uint32_t v, i;
            if (sz == 1)
                v = *d;
            else if (sz == 2)
                v = *(const uint16_t *)d;
            else
                v = *(const uint32_t *)d;
            if (!v) {                            /* the run of zeros goes on */
                z += sz;
                if (z >= 255) {
                    PK_OUT(0);
                    PK_OUT(255);
                    z -= 255;
                }
                continue;
            }
            for (i = 0; i < sz; i++, v >>= 8) {
                if (!(v & 0xFF)) {
                    if (++z == 255) {
                        PK_OUT(0);
                        PK_OUT(255);
                        z = 0;
                    }
                    continue;
                }
                if (z) {
                    PK_OUT(0);
                    PK_OUT(z);
                    z = 0;
                }
                PK_OUT(v);
            }
        }
    }
    s->pkPos = o;
    s->zrun = z;
    return;
full:
    s->pkPos = o;
    s->zrun = z;
    s->err = 1;
}

/* the table's fields of the struct at base, n structs of stride bytes */
static void ser_fields(Ser *s, void *base, uint32_t stride, uint32_t n, const SerField *f,
                       uint32_t nf)
{
    uint8_t *b = (uint8_t *)base;
    uint32_t bytes = 0, i;
    if (s->err)
        return;
    for (i = 0; i < nf; i++)
        bytes += (uint32_t)f[i].size * f[i].count;
    for (; n; n--, b += stride) {
        if (s->err)
            return;
        if (s->buf || s->pos + bytes > s->max) {
            fields_slow(s, b, f, nf);
            continue;
        }
        s->pos += bytes;
        if (s->loading)
            fields_load(s, b, f, nf);
        else
            fields_save(s, b, f, nf);
    }
}

/* --- the interpreter's struct (saveLoadWithSerializer's ScummEngine part) ------------------ */
static const SerField actorFields[] = {
    SF(Actor, x), SF(Actor, y), SF(Actor, room), SF(Actor, costume), SF(Actor, elevation),
    SF(Actor, facing), SF(Actor, targetFacing), SF(Actor, number),
    SF(Actor, visible), SF(Actor, moving), SF(Actor, ignoreBoxes), SF(Actor, forceClip),
    SF(Actor, shadowMode), SF(Actor, ignoreTurns),
    SF(Actor, costumeNeedsInit), SF(Actor, needRedraw), SF(Actor, needBgReset),
    SF(Actor, initFrame), SF(Actor, walkFrame), SF(Actor, standFrame),
    SF(Actor, talkStartFrame), SF(Actor, talkStopFrame), SF(Actor, frame),
    SF(Actor, talkColor), SF(Actor, width), SF(Actor, scalex), SF(Actor, scaley),
    SF(Actor, animSpeed), SF(Actor, animProgress), SF(Actor, boxscale), SF(Actor, walkbox),
    SF(Actor, speedx), SF(Actor, speedy), SF(Actor, lastValidX), SF(Actor, lastValidY),
    SF(Actor, talkPosX), SF(Actor, talkPosY), SF(Actor, walkScript), SF(Actor, talkScript),
    SFA(Actor, sound),
    SFA(Actor, animVariable),
    SF(Actor, walkdata.dest.x), SF(Actor, walkdata.dest.y), SF(Actor, walkdata.destbox),
    SF(Actor, walkdata.destdir), SF(Actor, walkdata.cur.x), SF(Actor, walkdata.cur.y),
    SF(Actor, walkdata.curbox), SF(Actor, walkdata.next.x), SF(Actor, walkdata.next.y),
    SF(Actor, walkdata.point3.x), SF(Actor, walkdata.point3.y),
    SF(Actor, walkdata.deltaXFactor), SF(Actor, walkdata.deltaYFactor),
    SF(Actor, walkdata.xfrac), SF(Actor, walkdata.yfrac),
    SFA(Actor, palette),                 /* bytes: ser_bytes's */
    SFA(Actor, name),
    SF(Actor, top), SF(Actor, bottom),
    SF(Actor, cost.animCounter), SF(Actor, cost.soundCounter), SF(Actor, cost.stopped),
    SFA(Actor, cost.curpos), SFA(Actor, cost.start), SFA(Actor, cost.end),
    SFA(Actor, cost.frame),
};

static const SerField slotFields[] = {
    SF(ScriptSlot, offs), SF(ScriptSlot, delay), SF(ScriptSlot, number),
    SF(ScriptSlot, delayFrameCount), SF(ScriptSlot, status), SF(ScriptSlot, where),
    SF(ScriptSlot, freezeResistant), SF(ScriptSlot, recursive), SF(ScriptSlot, freezeCount),
    SF(ScriptSlot, didexec), SF(ScriptSlot, cutsceneOverride), SF(ScriptSlot, cycle),
};
static const SerField localFields[] = {
    { 0, sizeof(g.localvar[0][0]), SF_SGN(g.localvar[0][0]), SFN(g.localvar[0]) },
};

static const SerField objFields[] = {
    SF(ObjectData, OBIMoffset), SF(ObjectData, OBCDoffset), SF(ObjectData, walk_x),
    SF(ObjectData, walk_y), SF(ObjectData, obj_nr), SF(ObjectData, x_pos),
    SF(ObjectData, y_pos), SF(ObjectData, width), SF(ObjectData, height),
    SF(ObjectData, actordir), SF(ObjectData, parent), SF(ObjectData, parentstate),
    SF(ObjectData, state), SF(ObjectData, fl_object_index), SF(ObjectData, flags),
};

/* version 6 on: no picture pointer between the fields and the name */
static const SerField verbFields[] = {
    SF(VerbSlot, x), SF(VerbSlot, y), SF(VerbSlot, right), SF(VerbSlot, bottom),
    SF(VerbSlot, oldLeft), SF(VerbSlot, oldTop), SF(VerbSlot, oldRight), SF(VerbSlot, oldBottom),
    SF(VerbSlot, color), SF(VerbSlot, hicolor), SF(VerbSlot, dimcolor), SF(VerbSlot, bkcolor),
    SF(VerbSlot, type), SF(VerbSlot, charset), SF(VerbSlot, curmode), SF(VerbSlot, saveid),
    SF(VerbSlot, key), SF(VerbSlot, center), SF(VerbSlot, prep), SF(VerbSlot, hasName),
    SF(VerbSlot, verbid), SF(VerbSlot, imgindex),
    SFA(VerbSlot, name),
};

static void ser_scumm(Ser *s)
{
    int i;
    int32_t var98;                   /* FOA: kept through a load (below) */

    /* VM: the slots and their locals; the nest is empty between rounds, kept anyway */
    for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
        ser_fields(s, &g.slot[i], 0, 1, slotFields, SFN(slotFields));
        ser_fields(s, g.localvar[i], 0, 1, localFields, SFN(localFields));
    }
    for (i = 0; i < MAX_NESTING; i++) {
        SER(s, g.nest[i].number); SER(s, g.nest[i].where); SER(s, g.nest[i].slot);
    }
    SER(s, g.numNestedScripts);
    SER(s, g.currentScript);
    SER_ARR(s, g.cutScenePtr);
    SER_ARR(s, g.cutSceneScript);
    SER_ARR(s, g.cutSceneData);
    SER(s, g.cutSceneScriptIndex);
    SER(s, g.cutSceneStackPointer);
    for (i = 0; i < NUM_SENTENCE; i++) {
        SER(s, g.sentence[i].verb); SER(s, g.sentence[i].preposition);
        SER(s, g.sentence[i].freezeCount); SER(s, g.sentence[i].objectA);
        SER(s, g.sentence[i].objectB);
    }
    SER(s, g.sentenceNum);
    /* "From disasm" (ScummVM saveLoadWithSerializer): FOA's variable 98 keeps its value
     * through a load.  The necklace's close-up (room 16's script 210 -> room 79, the
     * temporary state of SO_ROOM_SAVEGAME) brings back 9, "it got hot", through it: without
     * this Sophia never threw the necklace away (session 6, the user on hardware). */
    var98 = g.vars[98];
    SER_ARR(s, g.vars);
    if (g.game->id == GID_INDY4)
        g.vars[98] = var98;
    ser_bytes(s, g.bitVars, sizeof(g.bitVars));

    /* objects */
    SER_ARR(s, g.classData);
    ser_bytes(s, g.objectOwnerTable, sizeof(g.objectOwnerTable));
    ser_bytes(s, g.objectStateTable, sizeof(g.objectStateTable));
    ser_fields(s, g.objs, sizeof(g.objs[0]), NUM_LOCAL_OBJECTS, objFields, SFN(objFields));
    if (s->version >= 3)                     /* rtFlObject: the rooms (world_afterLoad binds) */
        ser_bytes(s, g.flobRoom, sizeof(g.flobRoom));
    else if (s->loading)
        memset(g.flobRoom, 0, sizeof(g.flobRoom));
    SER(s, g.numObjectsInRoom);
    SER_ARR(s, g.inventory);
    if (s->version < 6)                      /* 6 on: the OBCD copies are in the heap's part */
        for (i = 0; i < NUM_INVENTORY; i++)
            ser_imgptr(s, &g.inventoryPtr[i]);
    else if (s->loading)
        memset(g.inventoryPtr, 0, sizeof(g.inventoryPtr));

    /* room: its number and what scripts change; its static data comes back from the image */
    SER(s, g.currentRoom); SER(s, g.roomResource);
    ser_bytes(s, g.resourceMapper, sizeof(g.resourceMapper));
    SER(s, g.camera.cur_x); SER(s, g.camera.cur_y); SER(s, g.camera.dest_x);
    SER(s, g.camera.dest_y); SER(s, g.camera.mode); SER(s, g.camera.follows);
    SER(s, g.camera.last_x); SER(s, g.camera.movingToActor); SER(s, g.camera.leftTrigger);
    SER(s, g.camera.rightTrigger);
    SER(s, g.screenStartStrip); SER(s, g.screenEndStrip); SER(s, g.mainXStart);
    ser_bytes(s, g.roomPalette, sizeof(g.roomPalette));

    /* actors, strings, verbs, cursor */
    ser_fields(s, g.actors, sizeof(g.actors[0]), NUM_ACTORS, actorFields, SFN(actorFields));
    if (s->version >= 2) {
        ser_bytes(s, g.strings, sizeof(g.strings));
    } else {                                 /* version 1: 256 bytes a string */
        for (i = 0; i < NUM_STRINGS; i++) {
            memset(g.strings[i], 0, STRING_MAX);
            ser_bytes(s, g.strings[i], 256);
        }
    }
    for (i = 0; i < 6; i++) {
        TextSlot *t = &g.string[i], *d = &g.stringDefault[i];
        SER(s, t->xpos); SER(s, t->ypos); SER(s, t->right); SER(s, t->height);
        SER(s, t->color); SER(s, t->charset); SER(s, t->center); SER(s, t->overhead);
        SER(s, t->no_talk_anim);
        SER(s, d->xpos); SER(s, d->ypos); SER(s, d->right); SER(s, d->height);
        SER(s, d->color); SER(s, d->charset); SER(s, d->center); SER(s, d->overhead);
        SER(s, d->no_talk_anim);
    }
    SER(s, g.actorToPrintStrFor);
    if (s->version >= 6) {
        ser_fields(s, g.verbs, sizeof(g.verbs[0]), NUM_VERBS, verbFields, SFN(verbFields));
        if (s->loading)
            for (i = 0; i < NUM_VERBS; i++)
                g.verbs[i].image = 0;
    } else for (i = 0; i < NUM_VERBS; i++) {
        VerbSlot *v = &g.verbs[i];
        SER(s, v->x); SER(s, v->y); SER(s, v->right); SER(s, v->bottom);
        SER(s, v->oldLeft); SER(s, v->oldTop); SER(s, v->oldRight); SER(s, v->oldBottom);
        SER(s, v->color); SER(s, v->hicolor); SER(s, v->dimcolor); SER(s, v->bkcolor);
        SER(s, v->type); SER(s, v->charset); SER(s, v->curmode); SER(s, v->saveid);
        SER(s, v->key); SER(s, v->center); SER(s, v->prep); SER(s, v->hasName);
        SER(s, v->verbid); SER(s, v->imgindex);
        if (s->version < 6)                  /* 6 on: the picture is in the heap's part */
            ser_imgptr(s, &v->image);
        else if (s->loading)
            v->image = 0;
        ser_bytes(s, v->name, sizeof(v->name));
    }
    SER(s, g.cursor.state); SER(s, g.cursor.animate); SER(s, g.cursor.animateIndex);
    SER(s, g.cursor.width); SER(s, g.cursor.height); SER(s, g.cursor.hotspotX);
    SER(s, g.cursor.hotspotY);
    for (i = 0; i < 4; i++)
        SER_ARR(s, g.cursorImages[i]);
    ser_bytes(s, g.cursorHotspots, sizeof(g.cursorHotspots));
    ser_bytes(s, g.grabbedCursor, sizeof(g.grabbedCursor));
    SER(s, g.userPut); SER(s, g.currentCursor); SER(s, g.haveMsg); SER(s, g.talkDelay);
    SER(s, g.egoPositioned); SER(s, g.verbMouseOver);
    ser_bytes(s, g.charsetColorMap, sizeof(g.charsetColorMap));
    ser_bytes(s, g.charsetData, sizeof(g.charsetData));
    SER(s, g.newEffect); SER(s, g.switchRoomEffect); SER(s, g.switchRoomEffect2);
    SER(s, g.doEffect); SER(s, g.screenEffectFlag); SER(s, g.fullRedraw);

    /* palette */
    ser_bytes(s, g.currentPalette, sizeof(g.currentPalette));
    ser_bytes(s, g.shadowPalette, sizeof(g.shadowPalette));
    SER(s, g.palDirtyMin); SER(s, g.palDirtyMax); SER(s, g.curPalIndex);
    for (i = 0; i < 16; i++) {
        ColorCycle *c = &g.colorCycle[i];
        SER(s, c->delay); SER(s, c->counter); SER(s, c->flags); SER(s, c->start); SER(s, c->end);
    }
    ser_bytes(s, g.palManipPalette, sizeof(g.palManipPalette));
    SER_ARR(s, g.palManipIntermediatePal);
    SER(s, g.palManipStart); SER(s, g.palManipEnd); SER(s, g.palManipCounter);

    /* the game's random source, and the banner's mark */
    SER(s, g.randSeed);
    SER(s, g.postGUICharMask);
}

static void ser_all(Ser *s)
{
    ser_scumm(s);
    loop_saveLoad(s);
    boxes_saveLoad(s);
    gfx_saveLoad(s);
    text_saveLoad(s);
    world_saveLoad(s);
    if (s->version >= 5)                     /* the v6 arrays (version 5, jag-samnmax session 3) */
        heap_saveLoad(s);
    else if (s->loading)                     /* no heap part: the copies are made again */
        heap_resetDynamic();
    sound_saveLoad(s);
    if (g.game->version >= 5) {              /* last: a load starts the music again */
        /* not in a temporary state unless _saveSound (_imuse && (_saveSound ||
         * !_saveTemporaryState); v5 never sets it): the music plays on across Indy4's
         * journal */
        if (g.soundcard && (v6_saveSound || !g.saveTemporaryState))
            imuse_saveLoad(s);
    } else
        ad_saveLoad(s);
}

static void ser_header(Ser *s, uint32_t *magic, uint32_t *version, uint32_t *size)
{
    SER(s, *magic);
    SER(s, *version);
    SER(s, *size);
}

#define PACK_MAGIC 0x5A494D4AUL              /* "JMIZ" */

static void le32(uint8_t *p, uint32_t v)
{
    int k;
    for (k = 0; k < 4; k++)
        p[k] = (uint8_t)(v >> (8 * k));
}

/* one pass of a save: out 0 only counts (*packed: the packed size, header included) */
static int save_pass(uint8_t *out, uint32_t outMax, uint32_t *size, uint32_t *packed)
{
    Ser s;
    uint32_t magic = SAVE_MAGIC, version = SAVE_VERSION;
    memset(&s, 0, sizeof(s));
    s.max = 0xFFFFFFFFu;
    s.pk = out ? out + 8 : 0;
    s.pkMax = outMax > 8 ? outMax - 8 : 0;
    s.version = SAVE_VERSION;
    ser_header(&s, &magic, &version, size);
    ser_all(&s);
    pk_flush(&s);
    *size = s.pos;
    *packed = 8 + s.pkPos;
    return !s.err;
}

/* at most the file's size: the first pass's header has a size of 0, whose zeros join a run;
 * the real one costs at most 8 bytes more */
uint32_t scumm_saveSize(void)
{
    uint32_t size = 0, packed;
    return save_pass(0, 0, &size, &packed) ? packed + 8 : 0;
}

/* the state packed straight into out in one pass (version 7: the state's size only in the
 * packed stream's header, written after; up to version 6 a first pass counted it for the
 * state's own header, which doubled a save's time: ~4 s a pass on the Jaguar, Sam & Max's map
 * saving a temporary state); the same bytes as packing the whole state unpacked */
#ifdef SER_DUMP
#include <stdio.h>
#include <stdlib.h>
/* the PC's test of the serializer (session 13): every state saved, as DIR/NNNN.bin
 * (SER_DUMP=DIR in the environment) */
static void ser_dump(const uint8_t *p, uint32_t n)
{
    static int k;
    char name[512];
    const char *dir = getenv("SER_DUMP");
    FILE *f;
    if (!dir)
        return;
    snprintf(name, sizeof(name), "%s/%04d.bin", dir, k++);
    if ((f = fopen(name, "wb")) != 0) {
        fwrite(p, 1, n, f);
        fclose(f);
    }
}
#endif

uint32_t scumm_save(uint8_t *out, uint32_t outMax)
{
    uint32_t size = 0, packed;
    if (outMax < 8 || !save_pass(out, outMax, &size, &packed))
        return 0;
    le32(out, PACK_MAGIC);
    le32(out + 4, size);
#ifdef SER_DUMP
    ser_dump(out, packed);
#endif
    return packed;
}

/* the packed stream walked without its bytes: exactly the state's size, every run 1..255 */
static uint32_t pack_check(const uint8_t *in, uint32_t len)
{
    const uint8_t *q, *end;
    uint32_t o, n;
    if (len < 8 || rd32(in) != PACK_MAGIC)
        return 0;
    n = rd32(in + 4);
    q = in + 8;
    end = in + len;
    o = len - 8;                             /* every byte one of the state's, but each 0, k */
    while (q < end) {                        /* pair, k of them */
        if (!((uintptr_t)q & 3))             /* the literals a long at a time (session 13: */
            while (end - q >= 4 && !HAS_ZERO(*(const u32_alias *)q))   /* 10% of a load) */
                q += 4;
        if (q >= end)
            break;
        if (*q++)
            continue;
        if (q >= end || *q == 0)
            return 0;
        o += (uint32_t)*q++ - 2;
    }
    return o == n ? n : 0;
}

/* ScummEngine::loadState, a v4 DOS game's part: the sounds stopped, the state read, then what
 * it rebuilds */
int scumm_load(const uint8_t *in, uint32_t len)
{
    Ser s;
    uint32_t magic = 0, version = 0, size = 0;
    /* a temporary state is the game's own (loop.c, just packed): its size as its header has
     * it, not walked again; a save from the card is checked whole first */
    const uint32_t n = g.saveTemporaryState && len >= 8 && rd32(in) == PACK_MAGIC
                       ? rd32(in + 4) : pack_check(in, len);
    if (!n)
        return 0;
    memset(&s, 0, sizeof(s));
    s.pk = (uint8_t *)in + 8;
    s.pkMax = len - 8;
    s.max = n;
    s.loading = 1;
    ser_header(&s, &magic, &version, &size);
    if (s.err || magic != SAVE_MAGIC || version < 4 || version > SAVE_VERSION
        || size != (version >= 7 ? 0 : n))
        return 0;
    s.version = version;                     /* an older save loads as it was written */
   
    /* (!_imuse || _saveSound || !compat): a temporary state with iMUSE (v5) keeps the sounds
     * (ScummVM then stops only the talkie's voice: none here) */
    if (!(g.saveTemporaryState && g.game->version >= 5) || v6_saveSound)
        sound_stop_all();                    /* _sound->stopAllSounds() */
   
    ser_all(&s);
   
    if (s.err)
        plat_error("load: the save is cut");
    updateCursor();                          /* saveLoadWithSerializer: the cursor, and */
    {                                        /* the mouse warped to where it was */
        int x, y;
        scumm_mousePos(&x, &y);
        plat_warpMouse(x, y);
    }
    setDirtyColors(0, 255);                  /* resetPalette, DOS VGA */
   
    script_afterLoad();                      /* the port's: the live slots counted */
    world_afterLoad();                       /* setupRoomSubBlocks ... initBGBuffers */
   
    return 1;
}

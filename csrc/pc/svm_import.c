/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * svm_import.c - a ScummVM save of Sam & Max read into the engine (the PC's: scumm_pc
 * --scummvm-save FILE, where FILE is the serializer's bytes, tools/scummvm_save.py raw).
 *
 * ScummVM engines/scumm/saveload.cpp ScummEngine::saveLoadWithSerializer, version 124 only
 * (the oracle's; tools/scummvm_save.py dump reads the same fields in Python, to the last byte
 * of the user's 12 saves of that version), with SAMNMAX.000's sizes: 80 script slots, 189 local
 * objects, 15 verbs, 1100 global objects, 400 variables, 512 bit variables, 30 actors.
 *
 * Each field goes where the port keeps it; what the port has no use for is read and dropped
 * (the HE fields, the camera's acceleration, _defaultTextSpeed, _darkenPalette ...).  What
 * ScummVM keeps as copies the port reads in place: an inventory object's OBCD and a
 * flobject's code and picture are found again in their own rooms; the arrays (rtString) go
 * to the heap as ScummVM's; the box matrices (rtMatrix 1, 2) to boxes.c.  iMUSE's block is
 * read by imuse_saveLoad itself, whose fields have ScummVM's widths.  Then the same steps as
 * scumm_load (saveload.c): the room's static data, the screens, the cursor, the palette.
 */
#include <stdio.h>
#include <string.h>
#include "../scumm/scumm.h"
#include "../scumm/imuse.h"

#define SVM_SLOTS     80
#define SVM_LOCALS    26
#define SVM_OBJECTS   189
#define SVM_VERBS     15
#define SVM_GLOBALS   1100
#define SVM_VARS      400
#define SVM_BITVARS   512
#define SVM_ACTORS    30
#define SVM_NEST      40

enum { rtSound = 4, rtInventory = 5, rtString = 7, rtVerb = 8, rtActorName = 9,
       rtFlObject = 13, rtMatrix = 14, rtObjectName = 16 };

static const uint8_t *rp, *rend;
static int rerr;

static uint32_t rd(int n)
{
    uint32_t v = 0;
    int i;
    if (rp + n > rend) {
        rerr = 1;
        return 0;
    }
    for (i = 0; i < n; i++)
        v |= (uint32_t)rp[i] << (8 * i);
    rp += n;
    return v;
}
#define U8()  ((uint8_t)rd(1))
#define S8()  ((int8_t)rd(1))
#define U16() ((uint16_t)rd(2))
#define S16() ((int16_t)rd(2))
#define U32() (rd(4))
#define S32() ((int32_t)rd(4))

static const uint8_t *rbytes(uint32_t n)
{
    const uint8_t *p = rp;
    if (rp + n > rend) {
        rerr = 1;
        return rend;
    }
    rp += n;
    return p;
}

static void skip(uint32_t n) { (void)rbytes(n); }

static void read_actor(Actor *a)
{
    int i;
    uint16_t pal[256];
    a->x = S16(); a->y = S16();
    skip(4);                                     /* _heOffsX, _heOffsY */
    a->top = S16(); a->bottom = S16();           /* int16 in the save: "nothing drawn" is -1 */
    a->elevation = S16();
    a->width = (uint8_t)U16();
    a->facing = (int16_t)U16();
    a->costume = (int16_t)U16();
    a->room = U8();
    a->talkColor = U8();
    skip(6);                                     /* _talkFrequency, _talkPan, _talkVolume */
    a->boxscale = U16();
    a->scalex = U8(); a->scaley = U8();
    skip(1);                                     /* _charset */
    for (i = 0; i < 32; i++) {
        uint16_t v = U16();
        if (i < (int)sizeof(a->sound))
            a->sound[i] = (uint8_t)v;
    }
    for (i = 0; i < 27; i++)
        a->animVariable[i] = (int16_t)U16();
    a->targetFacing = (int16_t)U16();
    a->moving = U8(); a->ignoreBoxes = U8(); a->forceClip = U8();
    a->initFrame = U8(); a->walkFrame = U8(); a->standFrame = U8();
    a->talkStartFrame = U8(); a->talkStopFrame = U8();
    a->speedx = (uint8_t)U16(); a->speedy = (uint8_t)U16();
    a->cost.animCounter = U16();
    a->cost.soundCounter = U8();
    skip(3);                                     /* _drawToBackBuf, _flip, _heSkipLimbs */
    for (i = 0; i < 256; i++)
        pal[i] = U16();
    for (i = 0; i < (int)sizeof(a->palette); i++)
        a->palette[i] = (uint8_t)pal[i];
    a->shadowMode = U8(); a->visible = U8(); a->frame = U8(); a->animSpeed = U8();
    a->animProgress = U8(); a->walkbox = U8(); a->needRedraw = U8(); a->needBgReset = U8();
    a->costumeNeedsInit = U8();
    skip(12);                                    /* _heCondMask, _hePaletteNum, _heShadow */
    a->talkPosY = S16(); a->talkPosX = S16();
    a->ignoreTurns = U8();
    skip(4);                                     /* _layer */
    a->talkScript = (uint8_t)U16(); a->walkScript = (uint8_t)U16();
    a->walkdata.dest.x = S16(); a->walkdata.dest.y = S16();
    a->walkdata.destbox = U8();
    a->walkdata.destdir = (int16_t)U16();
    a->walkdata.curbox = U8();
    a->walkdata.cur.x = S16(); a->walkdata.cur.y = S16();
    a->walkdata.next.x = S16(); a->walkdata.next.y = S16();
    a->walkdata.deltaXFactor = S32(); a->walkdata.deltaYFactor = S32();
    a->walkdata.xfrac = U16(); a->walkdata.yfrac = U16();
    skip(2);                                     /* _walkdata.facing */
    a->walkdata.point3.x = (int16_t)U16(); a->walkdata.point3.y = (int16_t)U16();
    skip(16);                                    /* _cost.animType */
    a->cost.stopped = U16();
    for (i = 0; i < 16; i++) a->cost.curpos[i] = U16();
    for (i = 0; i < 16; i++) a->cost.start[i] = U16();
    for (i = 0; i < 16; i++) a->cost.end[i] = U16();
    for (i = 0; i < 16; i++) a->cost.frame[i] = U16();
    skip(16 * 2 + 16 * 2 + 16 * 4);              /* the HE jump and condition tables */
}

static void read_string(TextSlot *t, TextSlot *d)
{
    t->xpos = S16(); d->xpos = S16();
    t->ypos = S16(); d->ypos = S16();
    t->right = S16(); d->right = S16();
    t->color = (uint8_t)S8(); d->color = (uint8_t)S8();
    t->charset = (uint8_t)S8(); d->charset = (uint8_t)S8();
    t->center = U8(); d->center = U8();
    t->overhead = U8(); d->overhead = U8();
    t->no_talk_anim = U8(); d->no_talk_anim = U8();
    skip(2);                                     /* wrapping, both */
}

/* 1: read; 0: not a save of this kind (the message on stderr) */
int svm_load(const uint8_t *buf, uint32_t len)
{
    int i, j;
    int screenB, screenH, mx, my, bufPos, keep, talkAnims, charsetCol;
    const uint8_t *charsetBuf, *boxd = 0, *boxm = 0;
    uint32_t nd = 0, nm = 0;
    uint16_t slots[20][6];
    uint32_t bits[3 * 410];
    int bgRedraw;
    int32_t sndSize;

    rp = buf;
    rend = buf + len;
    rerr = 0;
    if (g.game->id != GID_SAMNMAX) {
        fprintf(stderr, "svm_load: Sam & Max's saves only\n");
        return 0;
    }
    sound_stop_all();                            /* _sound->stopAllSounds() */

    skip(16);                                    /* the game's MD5 */
    g.curPalIndex = U8();
    g.currentRoom = U8();
    g.roomResource = U8();
    g.numObjectsInRoom = U8();
    g.currentScript = U8();
    for (i = 0; i < SVM_SLOTS; i++)
        for (j = 0; j < SVM_LOCALS; j++)
            g.localvar[i][j] = S32();
    memcpy(g.resourceMapper, rbytes(128), 128);
    memcpy(g.charsetColorMap, rbytes(16), 16);
    for (i = 0; i < 23; i++) {
        const uint8_t *p = rbytes(16);
        if (i < NUM_CHARSETS)
            memcpy(g.charsetData[i], p, 16);
    }
    g.camera.dest_x = S16(); g.camera.dest_y = S16();
    g.camera.cur_x = S16(); g.camera.cur_y = S16();
    g.camera.last_x = S16(); skip(2);            /* _last.y */
    skip(4);                                     /* _accel */
    g.screenStartStrip = S16(); g.screenEndStrip = S16();
    g.camera.mode = U8(); g.camera.follows = U8();
    g.camera.leftTrigger = S16(); g.camera.rightTrigger = S16();
    g.camera.movingToActor = U16();
    skip(2);                                     /* _cameraIsFrozen, _useMacScreenCorrectHeight */
    g.actorToPrintStrFor = U8();
    charsetCol = U8();
    bufPos = S16();
    g.haveMsg = U8();
    skip(1);                                     /* _haveActorSpeechMsg */
    talkAnims = U8();
    g.talkDelay = S16();
    skip(2);                                     /* _defaultTextSpeed */
    g.sentenceNum = U8();
    g.cutSceneStackPointer = U8();
    for (i = 0; i < MAX_CUTSCENE; i++) g.cutScenePtr[i] = U32();
    for (i = 0; i < MAX_CUTSCENE; i++) g.cutSceneScript[i] = U8();
    for (i = 0; i < MAX_CUTSCENE; i++) g.cutSceneData[i] = S16();
    g.cutSceneScriptIndex = (uint8_t)S16();
    g.numNestedScripts = U8();
    g.userPut = (int8_t)U8();
    skip(2);                                     /* _userState */
    g.cursor.state = (int8_t)U8();
    g.currentCursor = U8();
    {
        const uint8_t *cur = rbytes(8192);
        g.cursor.width = S16(); g.cursor.height = S16();
        g.cursor.hotspotX = S16(); g.cursor.hotspotY = S16();
        if (g.cursor.width == 0 || g.cursor.height == 0) {  /* v6: an empty one */
            g.cursor.width = 15; g.cursor.height = 15;
            g.cursor.hotspotX = 7; g.cursor.hotspotY = 7;
        }
        if (g.cursor.width * g.cursor.height > (int)sizeof(g.grabbedCursor)) {
            fprintf(stderr, "svm_load: a cursor of %dx%d\n", g.cursor.width, g.cursor.height);
            return 0;
        }
        memcpy(g.grabbedCursor, cur, sizeof(g.grabbedCursor));
    }
    g.cursor.animate = U8(); g.cursor.animateIndex = U8();
    /* the mouse: "isUsingOriginalGUI()" (ScummVM's default) skips it, the mouse stays where
     * resetScumm put it (104, 56); the port, which has no GUI of ScummVM's, does the same */
    mx = S16(); my = S16();
    (void)mx; (void)my;
    memcpy(g.colorUsedByCycle, rbytes(256), 256);
    g.doEffect = U8(); g.switchRoomEffect = U8(); g.newEffect = U8(); g.switchRoomEffect2 = U8();
    bgRedraw = U8();
    g.palManipStart = U8(); g.palManipEnd = U8(); g.palManipCounter = U16();
    for (i = 0; i < 3 * 410; i++)
        bits[i] = U32();
    memcpy(g.currentPalette, rbytes(768), 768);
    skip(768);                                   /* _darkenPalette */
    charsetBuf = rbytes(256);
    g.egoPositioned = U8();
    g.screenEffectFlag = U8();
    skip(1 + 4);                                 /* _shakeEnabled, _shakeFrame */
    keep = U8();
    screenB = U16(); screenH = U16();
    skip(2);                                     /* _NESCostumeSet */

    for (i = 0; i < SVM_ACTORS; i++)
        read_actor(&g.actors[i]);
    skip(4);                                     /* Sound: _currentCDSound, _currentMusic */

    for (i = 0; i < SVM_SLOTS; i++) {
        ScriptSlot *ss = &g.slot[i];
        ss->offs = U32(); ss->delay = S32(); ss->number = U16(); ss->delayFrameCount = U16();
        ss->status = U8(); ss->where = U8(); ss->freezeResistant = U8(); ss->recursive = U8();
        ss->freezeCount = U8(); ss->didexec = U8(); ss->cutsceneOverride = U8(); ss->cycle = U8();
    }
    memset(g.objs, 0, sizeof(g.objs));
    for (i = 0; i < SVM_OBJECTS; i++) {
        ObjectData *od = &g.objs[i];
        od->OBIMoffset = U32(); od->OBCDoffset = U32();
        od->walk_x = (int16_t)U16(); od->walk_y = (int16_t)U16();
        od->obj_nr = U16(); od->x_pos = S16(); od->y_pos = S16();
        od->width = U16(); od->height = U16();
        od->actordir = U8(); od->parentstate = U8(); od->parent = U8(); od->state = U8();
        od->fl_object_index = U8(); od->flags = U8();
    }
    for (i = 0; i < SVM_VERBS; i++) {
        VerbSlot *v = &g.verbs[i];
        v->x = S16(); v->y = S16(); v->right = S16(); v->bottom = S16();
        v->oldLeft = S16(); v->oldTop = S16(); v->oldRight = S16(); v->oldBottom = S16();
        v->verbid = (uint16_t)S16();
        v->color = U8(); v->hicolor = U8(); v->dimcolor = U8(); v->bkcolor = U8();
        v->type = U8(); v->charset = U8(); v->curmode = U8(); v->saveid = U8(); v->key = U8();
        v->center = U8(); v->prep = U8();
        v->imgindex = U16();
        v->hasName = 0;
        v->image = 0;
    }
    for (i = 0; i < SVM_NEST; i++) {
        NestedScript n;
        n.number = U16(); n.where = U8(); n.slot = U8();
        if (i < MAX_NESTING)
            g.nest[i] = n;
    }
    for (i = 0; i < 6; i++) {
        SentenceTab *st = &g.sentence[i];
        st->verb = U8(); st->preposition = U8(); st->objectA = U16(); st->objectB = U16();
        st->freezeCount = U8();
    }
    for (i = 0; i < 6; i++)
        read_string(&g.string[i], &g.stringDefault[i]);
    for (i = 0; i < 16; i++) {
        ColorCycle *c = &g.colorCycle[i];
        c->delay = U16(); c->counter = U16(); c->flags = U16(); c->start = U8(); c->end = U8();
    }
    for (i = 0; i < 20; i++)
        for (j = 0; j < 6; j++)
            slots[i][j] = U16();

    /* the resources: (type, index, size, bytes) until 0xFFFF */
    heap_resetDynamic();                     /* the cache stays (the charsets are pinned in it) */
    world_importReset();
    sound_importReset();
    for (;;) {
        int type = U16(), idx;
        if (rerr || type == 0xFFFF)
            break;
        for (;;) {
            uint32_t size;
            const uint8_t *data;
            idx = U16();
            if (rerr || idx == 0xFFFF)
                break;
            if (type == rtSound) {               /* ensureResourceLoaded: only its number */
                sound_importLoaded(idx);
                continue;
            }
            size = U32();
            data = rbytes(size);
            switch (type) {
            case rtInventory:
                world_importInventory(idx, U16(), data, size);
                break;
            case rtString: {
                uint8_t *p = heap_create(RT_STRING, idx, size);
                if (!p)
                    return 0;
                memcpy(p, data, size);
                break;
            }
            case rtFlObject:
                world_importFlob(idx, data, size);
                break;
            case rtMatrix:
                if (idx == 2) { boxd = data; nd = size; }
                else if (idx == 1) { boxm = data; nm = size; }
                break;
            case rtActorName:
                if (idx < NUM_ACTORS) {
                    uint32_t n = size < sizeof(g.actors[idx].name) ? size : sizeof(g.actors[idx].name) - 1;
                    memcpy(g.actors[idx].name, data, n);
                    g.actors[idx].name[n] = 0;
                }
                break;
            case rtObjectName:
                (void)U16();
                fprintf(stderr, "svm_load: a new object name (not read: not in the user's saves)\n");
                return 0;
            case rtVerb:
                fprintf(stderr, "svm_load: a verb's name (not read: Sam & Max has none)\n");
                return 0;
            default:
                fprintf(stderr, "svm_load: resource type %d\n", type);
                return 0;
            }
        }
    }
    boxes_import(boxd, nd, boxm, nm, slots);

    memcpy(g.objectOwnerTable, rbytes(SVM_GLOBALS), SVM_GLOBALS);
    memcpy(g.objectStateTable, rbytes(SVM_GLOBALS), SVM_GLOBALS);
    memcpy(g.shadowPalette, rbytes(256), 256);
    if (g.palManipCounter) {
        memcpy(g.palManipPalette, rbytes(0x300), 0x300);
        for (i = 0; i < 0x300; i++)
            g.palManipIntermediatePal[i] = U16();
    }
    for (i = 0; i < SVM_GLOBALS; i++)
        g.classData[i] = U32();
    {   /* the variables; VAR_SOUNDCARD stays the configuration's (setSoundCardVarToCurrentConfig,
         * after the sound block) */
        for (i = 0; i < SVM_VARS; i++)
            g.vars[i] = S32();
        memcpy(g.bitVars, rbytes(SVM_BITVARS / 8), SVM_BITVARS / 8);
    }
    while (!rerr && U8() != 0xFF)                /* the locked resources: no heap of them yet */
        skip(2);
    skip(5 * 4);                                 /* the audio CD's status */
    sndSize = (int32_t)((uint32_t)rp[0] << 24 | (uint32_t)rp[1] << 16 | (uint32_t)rp[2] << 8 | rp[3]);
    skip(4);
    if (sndSize > 0) {
        Ser s;
        memset(&s, 0, sizeof(s));
        s.buf = (uint8_t *)rp;
        s.max = (uint32_t)sndSize;
        s.loading = 1;
        s.version = 5;
        if (g.soundcard)
            imuse_saveLoad(&s);
        if (g.soundcard && (s.err || s.pos != (uint32_t)sndSize)) {
            fprintf(stderr, "svm_load: iMUSE read %u of %d bytes\n", (unsigned)s.pos, (int)sndSize);
            return 0;
        }
        skip((uint32_t)sndSize);
    }
    VAR(VAR_SOUNDCARD) = g.soundcard;
    {
        int curId = S32(), color = U8();
        text_import(curId, color, charsetBuf, bufPos, keep, talkAnims, charsetCol);
    }
    if (rerr || rp != rend) {
        fprintf(stderr, "svm_load: read %u of %u bytes\n", (unsigned)(rp - buf), (unsigned)len);
        return 0;
    }
    gfx_import(bits, bgRedraw);
    loop_import(screenB, screenH);

    /* scumm_load's steps after the state */
    updateCursor();
    scumm_mousePos(&mx, &my);
    plat_warpMouse(mx, my);
    setDirtyColors(0, 255);
    script_afterLoad();
    world_afterLoad();
    return 1;
}

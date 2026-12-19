/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * world.c - rooms, room objects, global object tables, actors (the script-visible part).
 * Transcribed from ScummVM room.cpp (startScene, setupRoomSubBlocks) and object.cpp (the v4
 * path: object tables, positions, findObject, the inventory).  Actors and the camera live in
 * actor.c, the walk boxes in boxes.c.
 */
#include <stdio.h>
#include <string.h>
#include "scumm.h"

/* --- global object tables ------------------------------------------------------ */

static int smallHeaderClass(int cls)
{
    cls &= 0x7F;
    if (!(g.game->features & GF_SMALL_HEADER))
        return cls;
    switch (cls) {               /* GF_SMALL_HEADER remap (object.cpp getClass/putClass) */
    case 32: return 24;          /* kObjectClassUntouchable */
    case 31: return 23;          /* kObjectClassPlayer */
    case 30: return 19;          /* kObjectClassXFlip */
    case 29: return 18;          /* kObjectClassYFlip */
    default: return cls;
    }
}

int getClass(int obj, int cls)
{
    cls = smallHeaderClass(cls);
    return (g.classData[obj] & (1u << (cls - 1))) != 0;
}

void putClass(int obj, int cls, int set)
{
    cls = smallHeaderClass(cls);
    if (set)
        g.classData[obj] |= (1u << (cls - 1));
    else
        g.classData[obj] &= ~(1u << (cls - 1));
    if (g.game->version <= 4 && obj >= 1 && obj < g.numActors) {   /* Actor::classChanged */
        Actor *a = &g.actors[obj];
        if (cls == 21) a->forceClip = (uint8_t)set;     /* kObjectClassAlwaysClip */
        if (cls == 22) a->ignoreBoxes = (uint8_t)set;   /* kObjectClassIgnoreBoxes */
    }
}

int getOwner(int obj)               { return g.objectOwnerTable[obj]; }
void putOwner(int obj, int owner)   { g.objectOwnerTable[obj] = (uint8_t)owner; }
int getState(int obj)               { return g.objectStateTable[obj]; }
void putState(int obj, int state)   { g.objectStateTable[obj] = (uint8_t)state; }

/* --- room objects -------------------------------------------------------------- */

/* The port's: every slot from objsTop on is free (obj_nr 0).  A slot is taken only through
 * findLocalObjectSlot, the first free one, and they are all freed together when a room is
 * entered (clearRoomObjects), so the slots in use stay at the bottom: a search for an object
 * (never 0) stops at objsTop instead of _numLocalObjects (200).  Too high is never wrong, only
 * slower; a load counts it again (world_afterLoad).  Session 4: the loops over 200 slots, every
 * round and in every script's object lookup, were ~4 % of the 68000 in FOA's room 4. */
static int objsTop = NUM_LOCAL_OBJECTS;

int world_objsTop(void)
{
    return objsTop;
}

int getObjectIndex(int object)
{
    int i;
    if (object < 1)
        return -1;
    for (i = objsTop - 1; i > 0; i--)
        if (g.objs[i].obj_nr == object)
            return i;
    return -1;
}

int whereIsObject(int object)
{
    int i;
    if (object >= g.numGlobalObjects || object < 1)
        return WIO_NOT_FOUND;
    if (g.objectOwnerTable[object] != OF_OWNER_ROOM) {
        for (i = 0; i < NUM_INVENTORY; i++)
            if (g.inventory[i] == object)
                return WIO_INVENTORY;
        return WIO_NOT_FOUND;
    }
    for (i = objsTop - 1; i > 0; i--)                /* object >= 1 here */
        if (g.objs[i].obj_nr == object)
            return g.objs[i].fl_object_index ? WIO_FLOBJECT : WIO_ROOM;
    return WIO_NOT_FOUND;
}

uint32_t getOBCDOffs(int object)
{
    int i;
    if (g.objectOwnerTable[object] != OF_OWNER_ROOM)
        return 0;
    for (i = (object ? objsTop : NUM_LOCAL_OBJECTS) - 1; i > 0; i--)   /* 0: a free slot */
        if (g.objs[i].obj_nr == object)
            return g.objs[i].fl_object_index ? 8 : g.objs[i].OBCDoffset;
    return 0;
}

const uint8_t *getOBCDFromObject(int obj)
{
    int i;
    if (g.objectOwnerTable[obj] != OF_OWNER_ROOM) {
        for (i = 0; i < NUM_INVENTORY; i++)
            if (g.inventory[i] == obj)
                return g.inventoryPtr[i];
        return 0;
    }
    for (i = (obj ? objsTop : NUM_LOCAL_OBJECTS) - 1; i > 0; --i)     /* 0: a free slot */
        if (g.objs[i].obj_nr == obj)
            return (g.objs[i].fl_object_index ? g.flobBase[g.objs[i].fl_object_index] : g.roomPtr) +
                   g.objs[i].OBCDoffset;
    return 0;
}

/* getOBIMFromObjectData: a flobject's picture is its FLIM copy */
const uint8_t *getOBIMFromObjectData(const ObjectData *od)
{
    if (od->fl_object_index)
        return g.flobObim[od->fl_object_index];
    return g.roomImgPtr + od->OBIMoffset;
}

/* getScriptBaseAddress, WIO_FLOBJECT: the FLOB resource (here its OBCD - 8) */
const uint8_t *flob_base(int object)
{
    int idx = getObjectIndex(object);
    if (idx < 0 || !g.objs[idx].fl_object_index)
        plat_error("flob_base: not a flobject");
    return g.flobBase[g.objs[idx].fl_object_index];
}

static int findLocalObjectSlot(void)
{
    int i;
    for (i = 1; i < NUM_LOCAL_OBJECTS; i++) {
        if (!g.objs[i].obj_nr) {
            memset(&g.objs[i], 0, sizeof(g.objs[i]));
            if (i >= objsTop)
                objsTop = i + 1;
            return i;
        }
    }
    return -1;
}

/* getObjectIdFromOBIM */
static int getObjectIdFromOBIM(const uint8_t *obim)
{
    if (g.game->features & GF_SMALL_HEADER)
        return rd16(obim + 6);
    return rd16(findResourceData(MKTAG('I','M','H','D'), obim));
}

/* findObjectInRoom(foImageHeader): the object's OBIM block in room 'room' (v5; the room is
 * read in place, not loaded; its OBIMs are in res_roomImages, which says no to a banked room
 * other than the room in play) */
const uint8_t *findObjectImageInRoom(int obj, int room)
{
    const uint8_t *roomptr = res_room(room), *ptr;
    ResIter it;
    int numobj, i;
    if (!roomptr)
        plat_error("findObjectInRoom: failed getting roomptr");
    numobj = rd16(findResourceData(MKTAG('R','M','H','D'), roomptr) + 4);
    if (numobj == 0)
        plat_error("findObjectInRoom: No object found in room");
    resIter_init(&it, res_roomImages(room));
    for (i = 0; i < numobj; i++) {
        ptr = resIter_next(&it, MKTAG('O','B','I','M'));
        if (!ptr)
            plat_error("findObjectInRoom: Not enough image blocks in room");
        if (getObjectIdFromOBIM(ptr) == obj)
            return ptr;
    }
    return 0;
}

/* findObjectInRoom(foCodeHeader), v5: the object's OBCD block in room 'room' (the ROOM block
 * is in the cartridge's fixed part, read in place: the pointer stays good) */
const uint8_t *findObjectCodeInRoom(int obj, int room)
{
    const uint8_t *roomptr = res_room(room), *ptr, *cdhd;
    ResIter it;
    int numobj, i;
    if (!roomptr)
        plat_error("findObjectInRoom: failed getting roomptr");
    numobj = rd16(findResourceData(MKTAG('R','M','H','D'), roomptr) + 4);
    if (numobj == 0)
        plat_error("findObjectInRoom: No object found in room");
    resIter_init(&it, roomptr);
    for (i = 0; i < numobj; i++) {
        ptr = resIter_next(&it, MKTAG('O','B','C','D'));
        if (!ptr)
            plat_error("findObjectInRoom: Not enough code blocks in room");
        cdhd = findResourceData(MKTAG('C','D','H','D'), ptr);
        if (rd16(cdhd) == obj)                   /* cdhd->v5.obj_id */
            return ptr;
    }
    plat_error("findObjectInRoom: Object not found in room");
    return 0;
}

static void resetRoomObject(ObjectData *od, const uint8_t *room);

/* a dynamic copy of a block (createResource + memcpy) */
static uint8_t *copyBlock(int type, int idx, const uint8_t *src, uint32_t size)
{
    uint8_t *p = heap_create(type, idx, size);
    if (p)
        memcpy(p, src, size);
    return p;
}

/* a flobject slot's code and picture from the heap's FLOB copy: 8 bytes, the OBCD, the OBIM
 * (ScummVM's rtFlObject, as loadFlObject lays it out) */
static int flob_derive(int slot)
{
    uint8_t *f = heap_address(RT_FLOBJECT, slot);
    if (!f)
        return 0;
    g.flobBase[slot] = f;
    g.flobObim[slot] = f + 8 + rd32be(f + 8 + 4);
    return 1;
}

/* A CD title: object obj of room 'room' as its FLOB copy on the disc (8 bytes, the OBCD, the
 * OBIM: file 3), a cached resource of its own (RT_FLOBSRC, expired as any copy of the disc's):
 * the scripts load the inventory's ~25 flobjects again at every room change, and one read
 * each from the drive would cost ~1 s there.  The cache's index: the key's slot in an open
 * table (the keys are names: a slot keeps its key when its copy expires).  0: not on the
 * disc (a cartridge, the PC's image) or no memory; *slot its index. */
static uint32_t flobSrcKey[NUM_FLOBSRC];         /* key + 1; 0: free */

static const uint8_t *flob_source(int obj, int room, int *slot)
{
    uint32_t key, size;
    uint8_t *p;
    int i, n;
    if (!g.resCache || obj <= 0 || obj >= 0x20000 || room <= 0 || room >= NUM_ROOMS)
        return 0;
    key = ((uint32_t)obj << 15) + (uint32_t)room;
    i = (int)((key * 2654435761u) >> 24) & (NUM_FLOBSRC - 1);
    for (n = 0; n < NUM_FLOBSRC && flobSrcKey[i] && flobSrcKey[i] != key + 1; n++)
        i = (i + 1) & (NUM_FLOBSRC - 1);
    if (n == NUM_FLOBSRC)
        return 0;
    *slot = i;
    p = heap_address(RT_FLOBSRC, i);
    if (p) {
        heap_touch(RT_FLOBSRC, i);
        return p;
    }
    size = plat_resourceSize(FLOB_FILE, key);
    if (!size)
        return 0;
    flobSrcKey[i] = key + 1;
    p = heap_createFill(RT_FLOBSRC, i, size + RES_SLACK, size);
    if (!p)
        return 0;
    plat_readResource(p, FLOB_FILE, key, size);
    heap_countLoad();
    return p;
}

/* a flobject slot's FLOB copy made from its room (pinned meanwhile: the copy may expire
 * what it is copying from) and its picture (FLIM: the cartridge's, or in its room) */
static void flob_bind(int slot, int obj)
{
    const uint8_t *f = g.img->flim, *obcd, *obim = 0;
    uint32_t ncd, nim;
    uint8_t *p;
    int n, i, room = g.flobRoom[slot];
    /* a CD title: the copy made already, on the disc (file 3, tools/snm_cd.py flob_extents),
     * cached: no whole room read for one object (Sam & Max's room 94, 65 KB, at every room
     * change, fragmented the cache to an out-of-memory: session 11) */
    if ((obim = flob_source(obj, room, &i)) != 0) {
        n = (int)rd32be(obim + 4);
        heap_pin(RT_FLOBSRC, i);
        p = heap_create(RT_FLOBJECT, slot, (uint32_t)n);
        if (p)
            memcpy(p, obim, (uint32_t)n);
        heap_unpin(RT_FLOBSRC, i);
        flob_derive(slot);
        return;
    }
    res_room(room);
    heap_pin(RT_ROOM, room);
    obcd = findObjectCodeInRoom(obj, room);
    if (f) {
        n = rd16(f);
        for (i = 0; i < n; i++) {
            const uint8_t *e = f + 2 + 7 * i;
            if (e[0] == room && rd16(e + 1) == obj) {
                obim = f + rd32(e + 3);
                break;
            }
        }
    }
    else                                         /* the original files: in its room */
        obim = findObjectImageInRoom(obj, room);
    if (!obim)
        plat_error("loadFlObject: the object's picture is not in FLIM (tools/v5jag.py FLOBJECTS)");
    ncd = rd32be(obcd + 4);
    nim = rd32be(obim + 4);
    p = heap_create(RT_FLOBJECT, slot, 8 + ncd + nim);
    if (p) {
        p[0] = 'F'; p[1] = 'L'; p[2] = 'O'; p[3] = 'B';
        p[4] = (uint8_t)((8 + ncd + nim) >> 24); p[5] = (uint8_t)((8 + ncd + nim) >> 16);
        p[6] = (uint8_t)((8 + ncd + nim) >> 8); p[7] = (uint8_t)(8 + ncd + nim);
        memcpy(p + 8, obcd, ncd);
        memcpy(p + 8 + ncd, obim, nim);
    }
    heap_unpin(RT_ROOM, room);
    flob_derive(slot);
}

/* the cursor's picture from an object of another room (setCursorFromImg): the disc's copy
 * (it loaded all of Sam & Max's room 94 before); good until the next load */
const uint8_t *flob_peek(int obj, int room)
{
    int slot;
    return flob_source(obj, room, &slot);
}

static void flob_free(int slot)                  /* nukeResource(rtFlObject, slot) */
{
    g.flobRoom[slot] = 0;
    g.flobBase[slot] = g.flobObim[slot] = 0;
    heap_nuke(RT_FLOBJECT, slot);
}

/* ScummEngine::loadFlObject: an object of another room into the room's object table, its
 * code and picture its own (a FLOB resource, as ScummVM's; the picture from FLIM on FOA's
 * cartridge) */
void loadFlObject(int object, int room)
{
    ObjectData *od;
    int objslot, slot;
    const uint8_t *obcd;
    if (getObjectIndex(object) != -1)            /* don't load an already loaded object */
        return;
    objslot = findLocalObjectSlot();
    od = &g.objs[objslot];
    for (slot = 1; slot < NUM_FLOBJECTS && g.flobRoom[slot]; slot++)
        ;
    if (slot == NUM_FLOBJECTS)
        plat_error("findFlObjectSlot: Out of FLObject slots");
    g.flobRoom[slot] = (uint8_t)room;
    flob_bind(slot, object);
    obcd = g.flobBase[slot] + 8;
    od->OBCDoffset = 8;
    od->OBIMoffset = rd32be(obcd + 4) + 8;
    resetRoomObject(od, g.flobBase[slot]);
    od->fl_object_index = (uint8_t)slot;
}

/* resetRoomObject: the object's fields from its code header (v4: the OC block itself; v5:
 * its CDHD) */
static void resetRoomObject(ObjectData *od, const uint8_t *room)
{
    const uint8_t *ptr = room + od->OBCDoffset;
    if (g.game->features & GF_SMALL_HEADER) {    /* ScummEngine_v4::resetRoomObject */
        od->obj_nr = rd16(ptr + 6);
        od->x_pos = (int16_t)(ptr[9] * 8);
        od->y_pos = (int16_t)((ptr[10] & 0x7F) * 8);
        od->parentstate = (ptr[10] & 0x80) ? 1 : 0;
        od->width = (uint16_t)(ptr[11] * 8);
        od->parent = ptr[12];
        od->walk_x = (int16_t)rd16(ptr + 13);
        od->walk_y = (int16_t)rd16(ptr + 15);
        od->actordir = ptr[17] & 7;
        od->height = ptr[17] & 0xF8;
    } else if (g.game->version == 6) {           /* ScummEngine::resetRoomObject, v6 */
        /* CDHD v6: obj_id, x, y, w, h (LE16, in pixels), flags, parent; no walk point (the
         * IMHD's hotspots give it: getObjectXYPos) */
        const uint8_t *cdhd = findResourceData(MKTAG('C','D','H','D'), ptr);
        if (!cdhd)
            plat_error("Room missing CDHD blocks(s)");
        od->flags = DB_ALLOW_MASK_OR;
        od->obj_nr = rd16(cdhd);
        od->width = rd16(cdhd + 6);
        od->height = rd16(cdhd + 8);
        od->x_pos = (int16_t)rd16(cdhd + 2);
        od->y_pos = (int16_t)rd16(cdhd + 4);
        if (cdhd[10] == 0x80)
            od->parentstate = 1;
        else
            od->parentstate = cdhd[10] & 0xF;
        od->parent = cdhd[11];
        od->actordir = cdhd[16];
    } else {                                     /* ScummEngine::resetRoomObject, v5 */
        const uint8_t *cdhd = findResourceData(MKTAG('C','D','H','D'), ptr);
        if (!cdhd)
            plat_error("Room missing CDHD blocks(s)");
        od->flags = DB_ALLOW_MASK_OR;
        od->obj_nr = rd16(cdhd);
        od->width = (uint16_t)(cdhd[4] * 8);
        od->height = (uint16_t)(cdhd[5] * 8);
        od->x_pos = (int16_t)(cdhd[2] * 8);
        od->y_pos = (int16_t)(cdhd[3] * 8);
        if (cdhd[6] == 0x80)
            od->parentstate = 1;
        else
            od->parentstate = cdhd[6] & 0xF;
        od->parent = cdhd[7];
        od->walk_x = (int16_t)rd16(cdhd + 8);
        od->walk_y = (int16_t)rd16(cdhd + 10);
        od->actordir = cdhd[12];
    }
    od->fl_object_index = 0;
}

/* resetRoomObjects (ScummEngine::resetRoomObjects; v4's differs only in where the id is) */
static void resetRoomObjects(void)
{
    const uint8_t *room = g.roomPtr, *pics = g.roomImgPtr, *ptr;
    ResIter obcds, obims;
    int i, j;

    if (g.numObjectsInRoom == 0)
        return;
    if (g.numObjectsInRoom > NUM_LOCAL_OBJECTS)
        plat_error("resetRoomObjects: more objects than _numLocalObjects");
    resIter_init(&obcds, room);
    for (i = 0; i < g.numObjectsInRoom; i++) {
        ObjectData *od = &g.objs[findLocalObjectSlot()];
        ptr = resIter_next(&obcds, MKTAG('O','B','C','D'));
        if (!ptr)
            plat_error("Room missing object code block(s)");
        od->OBCDoffset = (uint32_t)(ptr - room);
        if (g.game->features & GF_SMALL_HEADER)
            od->obj_nr = rd16(ptr + 6);
        else
            od->obj_nr = rd16(findResourceData(MKTAG('C','D','H','D'), ptr));
    }
    resIter_init(&obims, pics);
    for (i = 0; i < g.numObjectsInRoom; i++) {
        int id;
        ptr = resIter_next(&obims, MKTAG('O','B','I','M'));
        if (!ptr)
            break;                               /* ScummVM: error (MI1 ran with this) */
        id = getObjectIdFromOBIM(ptr);
        for (j = 1; j < NUM_LOCAL_OBJECTS; j++)
            if (g.objs[j].obj_nr == id)
                g.objs[j].OBIMoffset = (uint32_t)(ptr - pics);   /* from roomImgPtr */
    }
    for (i = 1; i < NUM_LOCAL_OBJECTS; i++) {
        ObjectData *od = &g.objs[i];
        if (od->obj_nr && !od->fl_object_index)
            resetRoomObject(od, room);
    }
}

/* ScummEngine::setupRoomSubBlocks */
static void setupRoomSubBlocks(void)
{
    const uint8_t *room = g.roomPtr, *ptr;
    ResIter it;
    int small = (g.game->features & GF_SMALL_HEADER) != 0;

    g.ENCD_offs = g.EXCD_offs = 0;
    ptr = findResourceData(MKTAG('R','M','H','D'), room);
    g.roomWidth = rd16(ptr);
    g.roomHeight = rd16(ptr + 2);
    g.numObjectsInRoom = (uint8_t)rd16(ptr + 4);
    if (small) {                                 /* _IM00_offs: IM00 is BM with small headers */
        g.roomImage = findResourceData(MKTAG('I','M','0','0'), room);
        if (!g.roomImage)
            plat_error("setupRoomSubBlocks: the room has no image");
        /* MI1's rooms 88 and 94 have a BM block of 2 bytes (height 0): rooms without a
         * picture.  ScummVM reads an LE32 there anyway and walks out of the resource (in 94 it
         * dies, in 88 it happens to survive).  Here such a room has no image: nothing to
         * draw, one plane. */
        if (rd32(g.roomImage - 6) < 6 + 4)
            g.roomImage = 0;
    } else {                                     /* the IM00 block inside RMIM, header included */
        g.roomImage = findResource(MKTAG('I','M','0','0'), findResource(MKTAG('R','M','I','M'), g.roomImgPtr));
        if (!g.roomImage)
            plat_error("setupRoomSubBlocks: the room has no image");
    }

    ptr = findResourceData(MKTAG('E','X','C','D'), room);
    if (ptr)
        g.EXCD_offs = (uint32_t)(ptr - room);
    ptr = findResourceData(MKTAG('E','N','C','D'), room);
    if (ptr)
        g.ENCD_offs = (uint32_t)(ptr - room);

    memset(g.localScriptOffsets, 0, sizeof(g.localScriptOffsets));
    resIter_init(&it, room);
    while ((ptr = resIter_next(&it, MKTAG('L','S','C','R'))) != 0) {
        int id;
        ptr += res_headerSize();
        id = ptr[0];
        if (id >= NUM_GLOBAL_SCRIPTS && id < NUM_GLOBAL_SCRIPTS + NUM_LOCAL_SCRIPTS)
            g.localScriptOffsets[id - NUM_GLOBAL_SCRIPTS] = (uint32_t)(ptr + 1 - room);
    }

    /* the transparent colour (TRNS; v4 rooms have none: 255) */
    ptr = small ? 0 : findResourceData(MKTAG('T','R','N','S'), room);
    g.transparentColor = ptr ? ptr[0] : 255;
}

/* initBGBuffers, the count: v4, the z-planes chained after the image by their LE16 sizes, at
 * most 4 counted; v5, RMIH's count + 1.  The buffers are the platform's. */
static void initBGBuffers(void)
{
    const uint8_t *ptr = g.roomImage;
    unsigned off;
    if (!(g.game->features & GF_SMALL_HEADER)) {
        ptr = findResource(MKTAG('R','M','I','H'), findResource(MKTAG('R','M','I','M'), g.roomImgPtr));
        g.numZBuffer = ptr ? rd16(ptr + 8) + 1 : 1;
    } else if (!ptr) {                           /* a room without a picture (MI1's 88, 94) */
        g.numZBuffer = 1;
        return;
    } else {
        off = rd32(ptr);
        g.numZBuffer = 0;
        while (off && g.numZBuffer < 4) {
            g.numZBuffer++;
            ptr += off;
            off = rd16(ptr);
        }
    }
    if (g.numZBuffer < 1 || g.numZBuffer > 8)
        plat_error("initBGBuffers: numZBuffer");
}

/* ScummEngine::startScene (v4 path; a == NULL and objectNr == 0 for v4) */
void startScene(int room)
{
    startSceneEgo(room, 0, 0);
}

/* startScene(room, a, objectNr): v5 puts the actor a (loadRoomWithEgo's ego) at the object
 * before the entry script, and again after it unless the script placed it */
void startSceneEgo(int room, Actor *a, int objectNr)
{
    int i;

    SCENE_START(room);
    if (g.trace) {
        char tbuf[32];
        sprintf(tbuf, "Loading room %d", room);
        plat_trace(tbuf);
    }
    stopTalk();
    fadeOut(g.switchRoomEffect2);
    g.newEffect = g.switchRoomEffect;

    if (g.currentScript != 0xFF) {
        ScriptSlot *ss = &g.slot[g.currentScript];
        if (ss->where == WIO_ROOM || ss->where == WIO_FLOBJECT || ss->where == WIO_LOCAL)
            g.currentScript = 0xFF;
    }

    if (g.game->version >= 5)                    /* VAR_NEW_ROOM: a v5 variable */
        VAR(VAR_NEW_ROOM) = room;
    runExitScript();
    killScriptsAndResources();
    stopCycle(0);
    if (g.game->id == GID_SAMNMAX)
        /* "WORKAROUND bug #1132 SAM: Overlapping music at Bigfoot convention": the sound
         * queue processed between the exit and the entry script (processSound, the voice
         * included) */
        sound_process();
    clearDrawObjectQueue();                      /* clearDrawQueues */

    for (i = 1; i < NUM_ACTORS; i++)
        actor_hide(&g.actors[i]);
    for (i = 0; i < 256; i++) {
        g.roomPalette[i] = (uint8_t)i;
        g.shadowPalette[i] = (uint8_t)i;
    }
    g.roomPaletteGen++;
    if (g.game->features & GF_SMALL_HEADER)
        setDirtyColors(0, 255);

    VAR(VAR_ROOM) = room;
    g.fullRedraw = 1;
    g.currentRoom = room;
    VAR(VAR_ROOM) = room;

    if (room >= 0x80)
        g.roomResource = g.resourceMapper[room & 0x7F];
    else
        g.roomResource = room;
    VAR(VAR_ROOM_RESOURCE) = g.roomResource;

    g.roomPtr = room ? res_room(g.roomResource) : 0;
    if (room && !g.roomPtr)
        plat_error("startScene: the room is not in the game (ScummVM asks for disk 0)");
    g.roomImgPtr = room ? res_roomImages(g.roomResource) : 0;
    plat_room();                                 /* the platform shows the new room */

    for (i = 0; i < NUM_LOCAL_OBJECTS; i++) {    /* clearRoomObjects: the flobjects too (v5 */
        g.objs[i].obj_nr = 0;                    /* locks none: all of them are nuked) */
        g.objs[i].fl_object_index = 0;
    }
    for (i = 1; i < NUM_FLOBJECTS; i++)
        flob_free(i);
    objsTop = 1;

    if (g.currentRoom == 0) {
        g.ENCD_offs = g.EXCD_offs = 0;
        g.numObjectsInRoom = 0;
        return;
    }

    setupRoomSubBlocks();
    boxes_resetRoom(g.roomPtr);                  /* resetRoomSubBlocks: boxes, scale slots */
    palette_resetRoom();                         /* resetRoomSubBlocks: the CLUT, the cycles */
    initBGBuffers();
    plat_initBGBuffers(g.roomHeight);
    resetRoomObjects();

    VAR(VAR_CAMERA_MIN_X) = g.screenWidth / 2;
    VAR(VAR_CAMERA_MAX_X) = g.roomWidth - (g.screenWidth / 2);
    g.camera.mode = 1;                           /* kNormalCameraMode */
    g.camera.cur_x = g.camera.dest_x = g.screenWidth / 2;
    g.camera.cur_y = g.camera.dest_y = g.screenHeight / 2;

    if (g.roomResource == 0)
        return;

    gfx_clearUsageBits();

    if (g.game->version >= 5 && a) {
        int x, y, dir, where = whereIsObject(objectNr);
        if (where != WIO_ROOM && where != WIO_FLOBJECT)
            plat_error("startScene: the object is not in the room");
        getObjectXYPos(objectNr, &x, &y, &dir);
        actor_put(a, x, y, g.currentRoom);
        actor_setDirection(a, dir + 180);
        actor_stopMoving(a);
        if (g.game->id == GID_SAMNMAX) {         /* the camera jumps to the actor */
            g.camera.cur_x = g.camera.dest_x = a->x;
            setCameraAt(a->x, a->y);
        }
    }

    showActors();
    g.egoPositioned = 0;
    runEntryScript();
    if (g.game->version >= 5 && a && !g.egoPositioned) {
        int x, y, dir;
        getObjectXYPos(objectNr, &x, &y, &dir);
        actor_put(a, x, y, g.currentRoom);
        a->moving = 0;
    }
    g.doEffect = 1;
}

/* --- object state, positions, findObject (object.cpp) ------------------------------- */

/* updateObjectStates: the room objects' copy of their global state, once per loop */
void updateObjectStates(void)
{
    ObjectData *o = &g.objs[1], *const end = &g.objs[objsTop];
    for (; o < end; o++)
        if (o->obj_nr > 0)
            o->state = (uint8_t)getState(o->obj_nr);
}

static int objIsActor(int obj) { return obj < g.numActors; }

/* getObjectXYPos (v3-v5): the walk-to point and the direction to face */
void getObjectXYPos(int object, int *x, int *y, int *dir)
{
    int idx = getObjectIndex(object);
    if (idx < 0) {
        plat_error("getObjectXYPos: object not in the room");
        return;
    }
    if (g.game->version >= 6) {
        /* v6: the object's position + the hotspot of its state (IMHD, "old" layout: the
         * hotspots from byte 18, LE16 x and y each) */
        int state = getState(object) - 1;
        const uint8_t *ptr = getOBIMFromObjectData(&g.objs[idx]), *imhd;
        if (state < 0)
            state = 0;
        if (!ptr)
            return;                              /* ScummVM: debug, and on */
        imhd = findResourceData(MKTAG('I','M','H','D'), ptr);
        if (!imhd) {
            plat_error("getObjectXYPos: no IMHD");
            return;
        }
        *x = g.objs[idx].x_pos + (int16_t)rd16(imhd + 18 + 4 * state);
        *y = g.objs[idx].y_pos + (int16_t)rd16(imhd + 20 + 4 * state);
    } else {
        *x = g.objs[idx].walk_x;
        *y = g.objs[idx].walk_y;
    }
    if (dir)
        *dir = oldDirToNewDir(g.objs[idx].actordir & 3);
}

int getObjectOrActorXY(int object, int *x, int *y)
{
    Actor *act;
    if (objIsActor(object)) {
        if (!isValidActor(object))
            return -1;                           /* derefActorSafe: NULL */
        act = &g.actors[object];
        if (actor_inCurrentRoom(act)) {
            *x = act->x;
            *y = act->y;
            return 0;
        }
        return -1;
    }
    switch (whereIsObject(object)) {
    case WIO_NOT_FOUND:
        return -1;
    case WIO_INVENTORY:
        if (objIsActor(g.objectOwnerTable[object])) {
            act = derefActor(g.objectOwnerTable[object]);
            if (actor_inCurrentRoom(act)) {
                *x = act->x;
                *y = act->y;
                return 0;
            }
        }
        return -1;
    default:
        break;
    }
    getObjectXYPos(object, x, y, 0);
    return 0;
}

int getObjectOrActorWidth(int object, int *width)
{
    Actor *act;
    if (objIsActor(object)) {
        if (!isValidActor(object))
            return -1;
        act = &g.actors[object];
        if (actor_inCurrentRoom(act)) {
            *width = act->width;
            return 0;
        }
        return -1;
    }
    switch (whereIsObject(object)) {
    case WIO_NOT_FOUND:
        return -1;
    case WIO_INVENTORY:
        if (objIsActor(g.objectOwnerTable[object])) {
            act = derefActor(g.objectOwnerTable[object]);
            if (actor_inCurrentRoom(act)) {
                *width = act->width;
                return 0;
            }
        }
        return -1;
    default:
        break;
    }
    {   /* getObjectWidth */
        int idx = getObjectIndex(object);
        *width = idx >= 0 ? g.objs[idx].width : 0;
    }
    return 0;
}

int getObjX(int obj)
{
    int x, y;
    if (obj < 1)
        return 0;
    if (objIsActor(obj))
        return derefActor(obj)->x;
    if (whereIsObject(obj) == WIO_NOT_FOUND)
        return -1;
    if (getObjectOrActorXY(obj, &x, &y) == -1)
        return -1;
    return x;
}

int getObjY(int obj)
{
    int x, y;
    if (obj < 1)
        return 0;
    if (objIsActor(obj))
        return derefActor(obj)->y;
    if (whereIsObject(obj) == WIO_NOT_FOUND)
        return -1;
    if (getObjectOrActorXY(obj, &x, &y) == -1)
        return -1;
    return y;
}

/* findObject: the first touchable object whose rectangle holds (x, y), its parents in the
 * states that show it */
int findObject(int x, int y)
{
    int i, b;
    uint8_t a;
    for (i = 1; i < NUM_LOCAL_OBJECTS; i++) {
        if (g.objs[i].obj_nr < 1 || getClass(g.objs[i].obj_nr, 32))     /* Untouchable */
            continue;
        b = i;
        do {
            a = g.objs[b].parentstate;
            b = g.objs[b].parent;
            if (b == 0) {
                if (g.objs[i].x_pos <= x && g.objs[i].width + g.objs[i].x_pos > x &&
                    g.objs[i].y_pos <= y && g.objs[i].height + g.objs[i].y_pos > y)
                    return g.objs[i].obj_nr;
                break;
            }
        } while ((g.objs[b].state & 0xF) == a);
    }
    return 0;
}

/* --- new object names (object.cpp setObjectName, getObjOrActorName) -------------------------
 * ScummVM copies the new name, inline in the script, into an rtObjectName resource: so does
 * the port (the script's block may be expired from the cache). */

#define numNewNames (g.game->version >= 5 ? 150 : 50)
static uint16_t newNames[NUM_NEW_NAMES];
static const uint8_t *newNamePtr[NUM_NEW_NAMES];

void setObjectName(int obj, const uint8_t *name)
{
    int i;

    if (obj < g.numActors)
        plat_error("Can't set actor name with new-name-of");

    for (i = 0; i < numNewNames; i++) {
        if (newNames[i] == obj) {
            newNamePtr[i] = 0;                  /* nukeResource(rtObjectName, i) */
            heap_nuke(RT_OBJNAME, i);
            newNames[i] = 0;
            break;
        }
    }
    for (i = 0; i < numNewNames; i++) {
        if (newNames[i] == 0) {
            newNamePtr[i] = copyBlock(RT_OBJNAME, i, name, (uint32_t)resStrLen(name) + 1);
                                                /* loadPtrToResource(rtObjectName, i, nullptr) */
            newNames[i] = (uint16_t)obj;
            runInventoryScript(0);
            return;
        }
    }
    plat_error("New name overflows name table");
}

const uint8_t *getNewName(int obj)
{
    int i;
    for (i = 0; i < numNewNames; i++)
        if (newNames[i] == obj)
            return newNamePtr[i];
    return 0;
}

/* killScriptsAndResources, "nuke local object names": a name whose object nobody owns any
 * more, or a room owns, goes. */
void nukeLocalObjectNames(void)
{
    int i;
    for (i = 0; i < numNewNames; i++) {
        int obj = newNames[i];
        if (obj) {
            int owner = getOwner(obj);
            if (owner == 0 || owner == OF_OWNER_ROOM) {
                newNames[i] = 0;
                newNamePtr[i] = 0;
                heap_nuke(RT_OBJNAME, i);
            }
        }
    }
}

void resetNewNames(void)
{
    int i;
    for (i = 0; i < numNewNames; i++) {
        newNames[i] = 0;
        newNamePtr[i] = 0;
        heap_nuke(RT_OBJNAME, i);
    }
}

/* after a load: the names' copies (version 6), or (before) the pointers into the image
 * copied */
static void names_afterLoad(void)
{
    int i;
    for (i = 0; i < NUM_NEW_NAMES; i++)
        if (!newNames[i]) {
            newNamePtr[i] = 0;
            heap_nuke(RT_OBJNAME, i);
        } else if (heap_address(RT_OBJNAME, i))
            newNamePtr[i] = heap_address(RT_OBJNAME, i);
        else if (newNamePtr[i])
            newNamePtr[i] = copyBlock(RT_OBJNAME, i, newNamePtr[i], (uint32_t)resStrLen(newNamePtr[i]) + 1);
}

/* --- the inventory (object.cpp) -------------------------------------------------------- */

void runInventoryScript(int i)
{
    if (VAR(VAR_INVENTORY_SCRIPT)) {
        int32_t args[NUM_SCRIPT_LOCAL];
        memset(args, 0, sizeof(args));
        args[0] = i;
        runScript(VAR(VAR_INVENTORY_SCRIPT), 0, 0, args);
    }
}

int findInventory(int owner, int idx)
{
    int count = 1, i, obj;
    for (i = 0; i < NUM_INVENTORY; i++) {
        obj = g.inventory[i];
        if (obj && getOwner(obj) == owner && count++ == idx)
            return obj;
    }
    return 0;
}

int getInventoryCount(int owner)
{
    int i, obj, count = 0;
    for (i = 0; i < NUM_INVENTORY; i++) {
        obj = g.inventory[i];
        if (obj && getOwner(obj) == owner)
            count++;
    }
    return count;
}

/* addObjectToInventory: the inventory keeps the object's OC block.  The game image is
 * read-only and lives as long as the game, so the block is referenced, not copied. */
/* A CD title: the OBCD of object obj of room 'room', not the room in the cache, from the room's
 * pack of OBCDs on the disc (file 3, OBCD_PACK_KEY + (room << 13); a few KB) into inventory slot
 * 'slot'.  Session 12: the dinosaur's tooth (room 59) picked up in room 58 loaded all of room
 * 59 (75 KB) beside 58 (63 KB) and ran the cache out of memory.  0: not done that way. */
static uint8_t *inventoryFromPack(int slot, int obj, int room)
{
    const uint32_t key = OBCD_PACK_KEY + ((uint32_t)room << 13);
    uint32_t size, n;
    uint8_t *pk, *res = 0;
    const uint8_t *p;
    if (!g.resCache || room <= 0 || room >= NUM_ROOMS || heap_address(RT_ROOM, room))
        return 0;
    size = plat_resourceSize(FLOB_FILE, key);
    if (!size || !(pk = heap_scratchTry(0, size + RES_SLACK)))
        return 0;
    plat_readResource(pk, FLOB_FILE, key, size);
    heap_countLoad();
    for (p = pk; p + 8 <= pk + size; p += n) {
        n = rd32be(p + 4);
        if (n < 8)
            break;
        if (rd16(findResourceData(MKTAG('C','D','H','D'), p)) == obj) {
            res = copyBlock(RT_INVENTORY, slot, p, n);
            break;
        }
    }
    heap_scratchFreeAt(0);
    return res;
}

void addObjectToInventory(int obj, int room)
{
    int i, slot = -1, idx, pinned = 0;
    const uint8_t *src;
    for (i = 0; i < NUM_INVENTORY; i++)
        if (g.inventory[i] == 0) {
            slot = i;
            break;
        }
    if (slot < 0) {
        plat_error("Inventory full");
        return;
    }
    idx = getObjectIndex(obj);
    g.inventory[slot] = (uint16_t)obj;
    /* the OBCD copied into an rtInventory resource, as ScummVM's */
    if (whereIsObject(obj) == WIO_FLOBJECT) {    /* the FLOB's OBCD */
        src = g.flobBase[g.objs[idx].fl_object_index] + 8;
    } else if (g.game->version >= 5 && (g.inventoryPtr[slot] = inventoryFromPack(slot, obj, room)) != 0) {
        return;
    } else if (g.game->version >= 5) {
        /* findObjectInRoom(foCodeHeader, obj, room): any room (session 5: leaving Sophia's,
         * an object of another room goes into the inventory); pinned while copied */
        res_room(room);
        heap_pin(RT_ROOM, room);
        pinned = room;
        src = findObjectCodeInRoom(obj, room);
    } else {
        if (idx < 0)
            plat_error("addObjectToInventory: the object is not in this room");
        src = g.roomPtr + g.objs[idx].OBCDoffset;
    }
    g.inventoryPtr[slot] = src ? copyBlock(RT_INVENTORY, slot, src, res_blockSize(src)) : 0;
    if (pinned)
        heap_unpin(RT_ROOM, pinned);
}

static void clearOwnerOf(int obj)
{
    int i;
    stopObjectScript(obj);
    if (getOwner(obj) == OF_OWNER_ROOM) {
        for (i = 0; i < NUM_LOCAL_OBJECTS; i++)
            if (g.objs[i].obj_nr == obj && g.objs[i].fl_object_index) {
                flob_free(g.objs[i].fl_object_index);
                g.objs[i].obj_nr = 0;
                g.objs[i].fl_object_index = 0;
            }
    } else {
        for (i = 0; i < NUM_INVENTORY; i++) {
            if (g.inventory[i] == obj) {
                g.inventory[i] = 0;
                g.inventoryPtr[i] = 0;
                heap_nuke(RT_INVENTORY, i);
                for (i = 0; i < NUM_INVENTORY - 1; i++)      /* v >= 4: close the gap */
                    if (!g.inventory[i] && g.inventory[i + 1]) {
                        g.inventory[i] = g.inventory[i + 1];
                        g.inventoryPtr[i] = g.inventoryPtr[i + 1];
                        heap_rename(RT_INVENTORY, i + 1, i);
                        g.inventory[i + 1] = 0;
                        g.inventoryPtr[i + 1] = 0;
                    }
                break;
            }
        }
    }
}

void setOwnerOf(int obj, int owner)
{
    if (obj <= 0) {
        plat_error("setOwnerOf: bad object");
        return;
    }
    if (owner == 0) {
        clearOwnerOf(obj);
        if (g.currentScript != 0xFF && g.slot[g.currentScript].where == WIO_INVENTORY) {
            ScriptSlot *ss = &g.slot[g.currentScript];
            if ((ss->number < NUM_INVENTORY && g.inventory[ss->number] == obj) || ss->number == obj)
                plat_error("setOwnerOf: odd case (ScummVM errors here too)");
        }
    }
    putOwner(obj, owner);
    /* v6 on: the object (ScummVM's setOwnerOf: "In Sam & Max this is necessary, or you won't
     * get your stuff back from the Lost and Found tent after riding the Cone of Tragedy";
     * session 10, the user's play-through: "Mi sento di nuovo intero!" and no inventory) */
    runInventoryScript(g.game->version >= 6 ? obj : 0);
}

/* --- save and load (saveload.c) ------------------------------------------------------- */
void world_saveLoad(Ser *s)
{
    int i;
    SER_ARR(s, newNames);
    if (s->version < 6)                      /* 6 on: the copies are in the heap's part */
        for (i = 0; i < numNewNames; i++)
            ser_imgptr(s, &newNamePtr[i]);
    else if (s->loading)
        memset(newNamePtr, 0, sizeof(newNamePtr));
}

/* loadState after the state is read: the room's static data from the image (not its boxes
 * nor its palette: the save has them, as ScummVM's), the screens, a complete redraw, the
 * text surface cleared, the camera, the buffers.  No entry script runs. */
void world_afterLoad(void)
{
    int i;
    for (objsTop = NUM_LOCAL_OBJECTS; objsTop > 1 && !g.objs[objsTop - 1].obj_nr; objsTop--)
        ;                                    /* the slots in use, as loaded */
    for (i = 1; i < objsTop; i++)            /* the flobjects' code and pictures: the save's
                                                copies, or (a save before version 6) made */
        if (g.objs[i].obj_nr && g.objs[i].fl_object_index && !flob_derive(g.objs[i].fl_object_index))
            flob_bind(g.objs[i].fl_object_index, g.objs[i].obj_nr);
    for (i = 0; i < NUM_INVENTORY; i++)      /* the inventory's OBCDs: the same */
        if (!g.inventory[i])
            heap_nuke(RT_INVENTORY, i);
        else if (heap_address(RT_INVENTORY, i))
            g.inventoryPtr[i] = heap_address(RT_INVENTORY, i);
        else if (g.inventoryPtr[i])
            g.inventoryPtr[i] = copyBlock(RT_INVENTORY, i, g.inventoryPtr[i],
                                          res_blockSize(g.inventoryPtr[i]));
    for (i = 0; i < NUM_VERBS; i++)          /* the verbs' pictures: the same */
        if (heap_address(RT_VERB, i))
            g.verbs[i].image = heap_address(RT_VERB, i);
        else if (g.verbs[i].image)
            g.verbs[i].image = copyBlock(RT_VERB, i, g.verbs[i].image, res_blockSize(g.verbs[i].image));
    names_afterLoad();
    g.roomPtr = g.currentRoom ? res_room(g.roomResource) : 0;
    if (g.currentRoom && !g.roomPtr)
        plat_error("load: the room is not in the game");
    g.roomImgPtr = g.currentRoom ? res_roomImages(g.roomResource) : 0;
    g.roomPaletteGen++;
    plat_room();
    if (g.currentRoom)
        setupRoomSubBlocks();
    g.camera.last_x = g.camera.cur_x;
    loop_afterLoad();                        /* initScreens(_screenB, _screenH) */
    g.completeScreenRedraw = 1;
    text_afterLoad();                        /* _charset->_hasMask = false, clearTextSurface */
    gfx_afterLoad();                         /* _drawObjectQueNr = 0 */
    g.verbMouseOver = 0;
    actor_cameraMoved();
    if (g.currentRoom) {
        initBGBuffers();
        plat_initBGBuffers(g.roomHeight);
    }
}

/* --- a ScummVM save's inventory and flobjects (csrc/pc/svm_import.c) ----------------------
 * ScummVM keeps copies (rtInventory: the OBCD; rtFlObject: FLOB with the OBCD and the OBIM),
 * and so does the port: they are taken as they are (a flobject's room is looked for too). */
int world_objectRoom(int obj)
{
    int room, i, numobj;
    for (room = 1; room < NUM_ROOMS; room++) {
        const uint8_t *roomptr = res_room_offs(room, 0), *ptr, *cdhd;   /* the image: the
                                                PC's import only, not through the cache */
        ResIter it;
        if (!roomptr || !(cdhd = findResourceData(MKTAG('R','M','H','D'), roomptr)))
            continue;
        numobj = rd16(cdhd + 4);
        resIter_init(&it, roomptr);
        for (i = 0; i < numobj; i++) {
            if (!(ptr = resIter_next(&it, MKTAG('O','B','C','D'))))
                break;
            if (rd16(findResourceData(MKTAG('C','D','H','D'), ptr)) == obj)
                return room;
        }
    }
    return 0;
}

void world_importInventory(int slot, int obj, const uint8_t *obcd, uint32_t n)
{
    if (slot < 0 || slot >= NUM_INVENTORY)
        plat_error("import: an inventory slot out of range");
    g.inventory[slot] = (uint16_t)obj;
    g.inventoryPtr[slot] = copyBlock(RT_INVENTORY, slot, obcd, n);
}

/* the slot's FLOB: its OBCD's object; world_afterLoad binds the code and the picture */
void world_importFlob(int slot, const uint8_t *flob, uint32_t n)
{
    const uint8_t *obcd = 0, *cdhd;
    uint32_t p = 8;
    int room;
    while (p + 8 <= n) {
        if (rd32be(flob + p) == MKTAG('O','B','C','D')) {
            obcd = flob + p;
            break;
        }
        p += rd32be(flob + p + 4);
    }
    if (!obcd || !(cdhd = findResourceData(MKTAG('C','D','H','D'), obcd)))
        plat_error("import: a flobject without its OBCD");
    room = world_objectRoom(rd16(cdhd));
    if (!room || slot <= 0 || slot >= NUM_FLOBJECTS)
        plat_error("import: a flobject in no room");
    g.flobRoom[slot] = (uint8_t)room;
    copyBlock(RT_FLOBJECT, slot, flob, n);       /* ScummVM's FLOB, as ours */
}

void world_importReset(void)
{
    memset(g.flobRoom, 0, sizeof(g.flobRoom));
    memset(g.inventory, 0, sizeof(g.inventory));
    memset(g.inventoryPtr, 0, sizeof(g.inventoryPtr));
    resetNewNames();
}

/* nukeFlObjects (o6_kernelSetFunctions 104): the flobjects numbered min..max leave the room
 * (ScummVM walks _objs[0 .. _numLocalObjects - 2]) */
void nukeFlObjects(int min, int max)
{
    int i;
    for (i = 0; i < NUM_LOCAL_OBJECTS - 1; i++) {
        ObjectData *od = &g.objs[i];
        if (od->fl_object_index && od->obj_nr >= min && od->obj_nr <= max) {
            flob_free(od->fl_object_index);
            od->obj_nr = 0;
            od->fl_object_index = 0;
        }
    }
}

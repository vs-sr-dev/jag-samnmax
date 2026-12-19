/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * res.c - resources read in place from the game image, and the blocks inside them.
 *
 * A resource is the block found at its room's base (image.c: v4 the room's RO block, v5 its
 * ROOM block, as ScummVM's openRoom sets _fileOffset) + the offset in its index directory; a
 * room is the block at the base itself (offset 0).  ScummVM: ScummEngine::loadResource and
 * getResourceRoomOffset (resource.cpp).
 *
 * Blocks: v4 ("small header", GF_SMALL_HEADER) LE32 size + 2-character tag; v5 4-character
 * tag + BE32 size; sizes include the header.  The engine asks with the v5 tags, as ScummVM
 * does; for v4 they become the 2-character ones (newTag2Old).  ScummVM: findResource,
 * findResourceData, findResourceSmall, ResourceIterator, newTag2Old.
 */
#include "scumm.h"


static int smallHeader(void)
{
    return (g.game->features & GF_SMALL_HEADER) != 0;
}

int res_headerSize(void)
{
    return smallHeader() ? 6 : 8;
}

uint32_t res_blockSize(const uint8_t *block)
{
    return smallHeader() ? rd32(block) : rd32be(block + 4);
}

/* a block of the game image (the data file in memory; on the Jaguar, the disc's copy) */
const uint8_t *res_room_offs(int room, uint32_t offs)
{
    const GameImage *img = g.img;
    if (room <= 0 || room >= NUM_ROOMS || !img->room_base[room])
        return 0;
    return img->file[img->room_file[room]] + img->room_base[room] + offs;
}

/* where a cached resource is in the game image, and so its size (its block's) */
static const uint8_t *imageBlock(int type, int n)
{
    const GameImage *img = g.img;
    switch (type) {
    case RT_ROOM:
        return res_room_offs(n, 0);
    case RT_SCRIPT:
        if (n <= 0 || n >= NUM_GLOBAL_SCRIPTS)
            return 0;
        return res_room_offs(img->script_room[n], img->script_offs[n]);
    case RT_COSTUME:
        if (n <= 0 || n >= NUM_COSTUMES)
            return 0;
        return res_room_offs(img->costume_room[n], img->costume_offs[n]);
    case RT_SOUND:
        if (n <= 0 || n >= NUM_SOUNDS || !img->sound_room[n])
            return 0;
        return res_room_offs(img->sound_room[n], img->sound_offs[n]);
    case RT_CHARSET:
        if (n < 0 || n >= NUM_CHARSETS || !img->charsetBlock[n])
            return 0;
        return img->charsetBlock[n];
    }
    return 0;
}

/* where a cached resource is in the game's files (file, offset): the cache's key for the
 * platform's read (plat_resourceSize, plat_readResource: memory or a disc's extent table) */
static int imageLoc(int type, int n, int *file, uint32_t *offs)
{
    const GameImage *img = g.img;
    int room;
    uint32_t o;
    switch (type) {
    case RT_ROOM:
        room = n;
        o = 0;
        break;
    case RT_SCRIPT:
        if (n <= 0 || n >= NUM_GLOBAL_SCRIPTS)
            return 0;
        room = img->script_room[n];
        o = img->script_offs[n];
        break;
    case RT_COSTUME:
        if (n <= 0 || n >= NUM_COSTUMES)
            return 0;
        room = img->costume_room[n];
        o = img->costume_offs[n];
        break;
    case RT_SOUND:
        if (n <= 0 || n >= NUM_SOUNDS)
            return 0;
        room = img->sound_room[n];
        o = img->sound_offs[n];
        break;
    case RT_CHARSET:
        if (n < 0 || n >= NUM_CHARSETS)
            return 0;
        room = img->charset_room[n];
        o = img->charset_offs[n];
        break;
    default:
        return 0;
    }
    if (room <= 0 || room >= NUM_ROOMS || !img->room_base[room])
        return 0;
    *file = img->room_file[room];
    *offs = img->room_base[room] + o;
    return 1;
}

int res_exists(int type, int n)
{
    int file;
    uint32_t offs;
    return imageLoc(type, n, &file, &offs);
}

/* ScummEngine::getResourceAddress for the game's blocks: from the cache (heap.c), loaded
 * there first if it is not (ensureResourceLoaded, loadResource: the whole block, header
 * included).  Loading may expire other resources: see heap.c.  Without the cache (v4, v5:
 * the cartridge's image is always there) the block in place. */
const uint8_t *res_get(int type, int n)
{
    uint8_t *p;
    uint32_t size, offs;
    int file;
    if (!g.resCache)
        return imageBlock(type, n);
    p = heap_address(type, n);
    if (p) {
        heap_touch(type, n);
        return p;
    }
    if (!imageLoc(type, n, &file, &offs) || !(size = plat_resourceSize(file, offs)))
        return 0;
    p = heap_createFill(type, n, size + RES_SLACK, size);   /* the read fills 0..size-1 */
    if (!p)
        return 0;
    plat_readResource(p, file, offs, size);
    heap_countLoad();
    return p;
}

int res_isLoaded(int type, int n)
{
    return !g.resCache || heap_address(type, n) != 0;
}

const uint8_t *res_room(int room)
{
    if (room <= 0 || room >= NUM_ROOMS)
        return 0;
    return res_get(RT_ROOM, room);
}

/* ScummEngine::isResourceInUse: what the cache never expires */
int scumm_resInUse(int type, int idx)
{
    int i;
    switch (type) {
    case RT_ROOM:
        return g.roomResource == idx;
    case RT_SCRIPT:                              /* isScriptInUse */
        for (i = 0; i < NUM_SCRIPT_SLOT; i++)
            if (g.slot[i].number == idx && g.slot[i].status != SS_DEAD)
                return 1;
        return 0;
    case RT_COSTUME:                             /* isCostumeInUse */
        if (g.roomResource)
            for (i = 1; i < g.numActors; i++)
                if (actor_inCurrentRoom(&g.actors[i]) && g.actors[i].costume == idx)
                    return 1;
        return 0;
    case RT_SOUND:
        return sound_isInUse(idx);
    case RT_CHARSET:
        return text_curCharset() == idx;
    }
    return 0;
}

/* The port's: the original keeps a room's pictures inside its ROOM; the banked cartridge
 * (tools/v5jag.py) moves them to a JIMG block in a bank, which the window shows while the
 * room is played.  Asked for at room entry (startScene, a load) and for room 'room' only while
 * it is the room in play: a pointer into the window lives as long as its room does. */
const uint8_t *res_roomImages(int room)
{
    const GameImage *img = g.img;
    if (room <= 0 || room >= NUM_ROOMS || !img->room_img_bank[room])
        return res_room(room);
    const uint8_t *p;
    if (room != g.roomResource)
        plat_error("res_roomImages: the pictures of a banked room other than the room in play");
    p = plat_imageBank(img->room_img_bank[room]) + img->room_img_offs[room];
    if (rd32be(p) != MKTAG('J','I','M','G'))     /* a short upload, a bank not switched */
        plat_error("res_roomImages: the bank shown does not hold the room's pictures");
    return p;
}

const uint8_t *res_script(int n)
{
    if (n <= 0 || n >= NUM_GLOBAL_SCRIPTS)
        return 0;
    return res_get(RT_SCRIPT, n);
}

/* newTag2Old: the 2-character tag of a v4 block, 0 if v4 has none */
static uint16_t newTag2Old(uint32_t tag)
{
    switch (tag) {
    case MKTAG('R','M','H','D'): return 0x4448;   /* HD */
    case MKTAG('I','M','0','0'): return 0x4D42;   /* BM */
    case MKTAG('E','X','C','D'): return 0x5845;   /* EX */
    case MKTAG('E','N','C','D'): return 0x4E45;   /* EN */
    case MKTAG('S','C','A','L'): return 0x4153;   /* SA */
    case MKTAG('L','S','C','R'): return 0x534C;   /* LS */
    case MKTAG('O','B','C','D'): return 0x434F;   /* OC */
    case MKTAG('O','B','I','M'): return 0x494F;   /* OI */
    case MKTAG('S','M','A','P'): return 0x4D42;   /* BM */
    case MKTAG('C','L','U','T'): return 0x4150;   /* PA */
    case MKTAG('B','O','X','D'): return 0x5842;   /* BX */
    case MKTAG('C','Y','C','L'): return 0x4343;   /* CC */
    case MKTAG('E','P','A','L'): return 0x5053;   /* SP */
    case MKTAG('T','I','L','E'): return 0x4C54;   /* TL */
    case MKTAG('Z','P','0','0'): return 0x505A;   /* ZP */
    default: return 0;
    }
}

void resIter_init(ResIter *it, const uint8_t *block)
{
    it->block = block;
    it->size = res_blockSize(block);
    it->pos = (uint32_t)res_headerSize();
}

const uint8_t *resIter_next(ResIter *it, uint32_t tag)
{
    const uint8_t *result;
    uint32_t size;
    if (smallHeader()) {
        uint16_t smallTag = newTag2Old(tag);
        do {
            if (it->pos >= it->size)
                return 0;
            result = it->block + it->pos;
            size = rd32(result);
            if ((int32_t)size <= 0)
                return 0;
            it->pos += size;
        } while (rd16(result + 4) != smallTag);
    } else {
        do {
            if (it->pos >= it->size)
                return 0;
            result = it->block + it->pos;
            size = rd32be(result + 4);
            if ((int32_t)size <= 0)
                return 0;
            it->pos += size;
        } while (rd32be(result) != tag);
    }
    return result;
}

/* findResource (big headers) / findResourceSmall: the first sub-block with the tag */
const uint8_t *findResource(uint32_t tag, const uint8_t *block)
{
    ResIter it;
    if (!block)
        return 0;
    if (smallHeader() && !newTag2Old(tag))
        return 0;
    resIter_init(&it, block);
    return resIter_next(&it, tag);
}

const uint8_t *findResourceData(uint32_t tag, const uint8_t *block)
{
    const uint8_t *p = findResource(tag, block);
    return p ? p + res_headerSize() : 0;
}

/* a costume block, header included (ClassicCostumeLoader::loadCostume adds the version's
 * offset to its _baseptr) */
const uint8_t *res_costume(int n)
{
    if (n <= 0 || n >= NUM_COSTUMES)
        return 0;
    return res_get(RT_COSTUME, n);
}

/* a sound block (v4 SO, v5 SOUN), header included */
const uint8_t *res_sound(int n)
{
    if (n <= 0 || n >= NUM_SOUNDS || !g.img->sound_room[n])
        return 0;
    return res_get(RT_SOUND, n);
}

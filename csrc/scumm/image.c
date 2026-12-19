/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * image.c - the game image: where every room, script, sound, costume and charset of the game
 * is, and the games this engine runs.
 *
 * The platform hands over the game's own files, already decrypted (XOR 0x69 undone).  Nothing
 * is copied: the PC passes the files it read, the Jaguar passes the cartridge.  The interpreter
 * reads every resource in place, so the data must stay where it is and is never written.
 *
 * v4 (MI1): the index 000.LFL (ScummVM resource_v4.cpp readIndexFile: the 0R, 0S, 0N, 0C
 * directories and the 0O object table), the four disks DISKnn.LEC (the LF blocks inside each
 * LE: room number -> offset), the charsets 90x.LFL.
 * v5 (FOA): the index NAME.000 (resource.cpp readIndexBlock: MAXS, DROO, DSCR, DSOU, DCOS,
 * DCHR, DOBJ) and the data file NAME.001 (LECF > LOFF: room number -> its ROOM block,
 * readRoomsOffsets).  A resource is its room's base + its directory offset (res.c).
 * The cartridge's v5 image (tools/v5jag.py) is the same two files rewritten, the rooms'
 * pictures moved to the banks: the index's DIMG block says where (res_roomImages).
 */
#include "scumm.h"

/* ScummVM detection_tables.h: the entries this engine runs */
const GameDesc gameMonkeyVGA = { GID_MONKEY_VGA, "monkey", 4, GF_SMALL_HEADER, "000.LFL", 0, 0 };
const GameDesc gameIndy4 = { GID_INDY4, "atlantis", 5, 0, "ATLANTIS.000", 'i', 0 };
const GameDesc gameSamnmax = { GID_SAMNMAX, "samnmax", 6, 0, "SAMNMAX.000", 0, 'q' };

/* --- v4 ------------------------------------------------------------------------------ */

static void read_dir_v4(const uint8_t *p, uint8_t *rooms, uint32_t *offs, int max)
{
    int n = rd16(p), i;
    p += 2;
    for (i = 0; i < n && i < max; i++, p += 5) {
        rooms[i] = p[0];
        offs[i] = rd32(p + 1);
    }
}

/* 000.LFL: the directories of scripts, sounds and costumes, and the global objects */
void image_index(GameImage *img, const uint8_t *idx, uint32_t size)
{
    uint32_t pos;
    img->game = &gameMonkeyVGA;
    for (pos = 0; pos + 6 <= size;) {
        uint32_t s = rd32(idx + pos);
        const uint8_t *b = idx + pos + 6;
        if (idx[pos + 4] == '0') {
            switch (idx[pos + 5]) {
            case 'S': read_dir_v4(b, img->script_room, img->script_offs, NUM_GLOBAL_SCRIPTS); break;
            case 'N': read_dir_v4(b, img->sound_room, img->sound_offs, NUM_SOUNDS); break;
            case 'C': read_dir_v4(b, img->costume_room, img->costume_offs, NUM_COSTUMES); break;
            case 'O':                               /* ScummEngine_v4::readGlobalObjects */
                img->numGlobalObjects = 1000;
                img->objClass = b + 2;
                img->objOwnerState = b + 2 + 3;
                img->objStride = 4;
                img->objClassBytes = 3;
                break;
            default: break;                         /* 0R: the LF blocks say it too */
            }
        }
        if (s < 6)
            break;
        pos += s;
    }
}

/* DISKnn.LEC, decrypted: the LF blocks inside its LE, room number -> its RO block */
void image_disk(GameImage *img, int d, const uint8_t *data, uint32_t size)
{
    uint32_t pos;
    img->file[d] = data;
    img->file_size[d] = size;
    for (pos = 6; pos + 8 <= size;) {
        uint32_t s = rd32(data + pos);
        if (s < 6)
            break;
        if (data[pos + 4] == 'L' && data[pos + 5] == 'F') {
            int room = rd16(data + pos + 6);
            if (room > 0 && room < NUM_ROOMS) {
                img->room_file[room] = (uint8_t)d;
                img->room_base[room] = pos + 8;    /* the LF header and the room number */
            }
        }
        pos += s;
    }
}

/* 90x.LFL: the file's LE32 size, then the charset; CharsetRendererCommon::setCurID adds 17 */
void image_charset_v4(GameImage *img, int id, const uint8_t *file)
{
    if (id >= 0 && id < NUM_CHARSETS)
        img->charsetFont[id] = file ? file + 4 + 17 : 0;
}

/* --- v5 ------------------------------------------------------------------------------ */

/* readResTypeList: LE16 count, the rooms (a byte each), the offsets (LE32 each) */
static int read_dir_v5(const uint8_t *p, uint8_t *rooms, uint32_t *offs, int max)
{
    int n = rd16(p), i;
    for (i = 0; i < n && i < max; i++) {
        rooms[i] = p[2 + i];
        offs[i] = rd32(p + 2 + n + 4 * i);
    }
    return n;
}

void image_v5(GameImage *img, const uint8_t *idx, uint32_t isize, const uint8_t *data, uint32_t dsize)
{
    uint8_t charset_room[NUM_CHARSETS];
    uint32_t charset_offs[NUM_CHARSETS], pos;
    int i, n, ncharsets = 0;

    img->game = &gameIndy4;
    img->file[1] = data;
    img->file_size[1] = dsize;
    for (pos = 0; pos + 8 <= isize;) {
        uint32_t tag = rd32be(idx + pos), s = rd32be(idx + pos + 4);
        const uint8_t *b = idx + pos + 8;
        if (s < 8 || pos + s > isize)
            break;
        switch (tag) {
        case MKTAG('D','R','O','O'): {              /* the file of each room (its offset: LOFF) */
            n = rd16(b);
            for (i = 0; i < n && i < NUM_ROOMS; i++)
                img->room_file[i] = b[2 + i];
            break;
        }
        case MKTAG('D','S','C','R'): read_dir_v5(b, img->script_room, img->script_offs, NUM_GLOBAL_SCRIPTS); break;
        case MKTAG('D','S','O','U'): read_dir_v5(b, img->sound_room, img->sound_offs, NUM_SOUNDS); break;
        case MKTAG('D','C','O','S'): read_dir_v5(b, img->costume_room, img->costume_offs, NUM_COSTUMES); break;
        case MKTAG('D','C','H','R'):
            ncharsets = read_dir_v5(b, charset_room, charset_offs, NUM_CHARSETS);
            break;
        case MKTAG('D','I','M','G'):                /* the port's (tools/v5jag.py): the banks */
            read_dir_v5(b, img->room_img_bank, img->room_img_offs, NUM_ROOMS);
            break;
        case MKTAG('F','L','I','M'):                /* the port's: the flobjects' pictures */
            img->flim = b;
            break;
        case MKTAG('D','O','B','J'):                /* readGlobalObjects */
            n = rd16(b);
            img->numGlobalObjects = n < NUM_GLOBAL_OBJECTS ? n : NUM_GLOBAL_OBJECTS;
            img->objOwnerState = b + 2;
            img->objClass = b + 2 + n;
            img->objStride = 1;
            img->objClassBytes = 4;
            break;
        default:                                    /* RNAM, MAXS: the engine's fixed limits */
            break;
        }
        pos += s;
    }

    /* readRoomsOffsets: LECF, then LOFF: a count, then (room, LE32 offset of its ROOM) */
    if (dsize >= 17 && rd32be(data) == MKTAG('L','E','C','F') && rd32be(data + 8) == MKTAG('L','O','F','F')) {
        n = data[16];
        for (i = 0; i < n && 17 + 5 * i + 5 <= (int)dsize; i++) {
            int room = data[17 + 5 * i];
            if (room > 0 && room < NUM_ROOMS)
                img->room_base[room] = rd32(data + 17 + 5 * i + 1);
        }
    }

    /* the charsets: rtCharset resources; setCurID adds 29 (the CHAR header and its own) */
    for (i = 0; i < ncharsets && i < NUM_CHARSETS; i++)
        if (charset_room[i]) {
            img->charset_room[i] = charset_room[i];
            img->charset_offs[i] = charset_offs[i];
            const uint8_t *p = img->room_base[charset_room[i]] ?
                img->file[img->room_file[charset_room[i]]] + img->room_base[charset_room[i]] + charset_offs[i] : 0;
            img->charsetBlock[i] = p;
            img->charsetFont[i] = p ? p + 29 : 0;
        }
}

/* --- v6 ------------------------------------------------------------------------------ */

/* Sam & Max: the index and the data file are v5's containers (readIndexFile: MAXS of 38
 * bytes, ScummEngine_v6::readMAXS; AARY, the global arrays, read by the v6 VM) */
void image_v6(GameImage *img, const uint8_t *idx, uint32_t isize, const uint8_t *data, uint32_t dsize)
{
    uint32_t pos;
    image_v5(img, idx, isize, data, dsize);
    img->game = &gameSamnmax;
    for (pos = 0; pos + 8 <= isize;) {
        uint32_t tag = rd32be(idx + pos), s = rd32be(idx + pos + 4);
        if (s < 8 || pos + s > isize)
            break;
        if (tag == MKTAG('M','A','X','S') && s == 38)
            img->numArray = rd16(idx + pos + 8 + 8);    /* the fifth word */
        else if (tag == MKTAG('A','A','R','Y')) {
            img->aary = idx + pos + 8;
            img->aarySize = s - 8;
        }
        pos += s;
    }
}

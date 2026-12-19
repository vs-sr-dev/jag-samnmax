/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * ops_v6.c - the v6 opcodes (ScummVM script_v6.cpp): Sam & Max Hit the Road.
 *
 * v6 is a stack machine: an opcode's arguments are pushed by the ones before it (push,
 * pop: script.c, ScummVM's _vmStack[256]).  The dispatch table and the names are generated
 * from ScummEngine_v6::setupOpcodes by tools/gen_opcodes.py into opcodes_v6_gen.h, included at
 * the end: every o6_ function defined here is wired in, any other opcode halts the
 * interpreter with its name, so the trace shows where the next missing piece is.
 */
#include <stdio.h>
#include <string.h>
#include "scumm.h"

static void halt(const char *what)
{
    if (!g.halted) {
        g.halted = 1;
        snprintf(g.haltMsg, sizeof(g.haltMsg), "%s", what);
    }
    g.currentScript = 0xFF;
}

/* --- the arrays (script_v6.cpp) -----------------------------------------------------
 * An array is an rtString resource whose number is held by a variable: the header
 * (ArrayHeader: dim1, type, dim2, LE16 each, as ScummVM keeps them), then the data.  Every
 * array but a string one is made an int array (16 bits in v6): ScummVM's defineArray does it
 * "for savegame compatibility", and readArray / writeArray follow the type.  The ints are
 * kept little endian as ScummVM's (WRITE_LE_UINT16), the same bytes on both machines. */
enum { kBitArray = 1, kNibbleArray = 2, kByteArray = 3, kStringArray = 4, kIntArray = 5 };
#define AH_DIM1 0
#define AH_TYPE 2
#define AH_DIM2 4
#define AH_DATA 6

static void wr16(uint8_t *p, int v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void nukeArray(int a)
{
    int data = readVar((unsigned)a);
    if (data)
        heap_nuke(RT_STRING, data);
    writeVar((unsigned)a, 0);
}

static int findFreeArrayId(void)
{
    int i;
    for (i = 1; i < g.img->numArray && i < NUM_ARRAYS; i++)
        if (!heap_address(RT_STRING, i))
            return i;
    plat_error("Out of array pointers");
    return -1;
}

static uint8_t *defineArray(int array, int type, int dim2, int dim1)
{
    int id, size;
    uint8_t *ah;
    if (type != kStringArray)
        type = kIntArray;
    nukeArray(array);
    id = findFreeArrayId();
    if (array & 0x8000) {
        plat_error("Can't define bit variable as array pointer");
        return 0;
    }
    size = type == kIntArray ? 2 : 1;
    writeVar((unsigned)array, id);
    size *= dim2 + 1;
    size *= dim1 + 1;
    if (g.trace) {                               /* ScummVM's DEBUG_RESOURCE line */
        char line[64];
        sprintf(line, "_res->createResource(String,%d,%d)", id, size + AH_DATA);
        plat_trace(line);
    }
    ah = heap_create(RT_STRING, id, (uint32_t)(size + AH_DATA));
    if (!ah)
        return 0;
    wr16(ah + AH_TYPE, type);
    wr16(ah + AH_DIM1, dim1 + 1);
    wr16(ah + AH_DIM2, dim2 + 1);
    return ah + AH_DATA;
}

static uint8_t *getArray(int array)
{
    return heap_address(RT_STRING, readVar((unsigned)array));
}

int v6_readArray(int array, int idx, int base)
{
    const uint8_t *ah = getArray(array);
    int offset;
    if (!ah) {
        plat_error("readArray: invalid array");
        return 0;
    }
    offset = base + idx * rd16(ah + AH_DIM1);
    if (offset < 0 || offset >= rd16(ah + AH_DIM1) * rd16(ah + AH_DIM2)) {
        plat_error("readArray: array out of bounds");
        return 0;
    }
    if (rd16(ah + AH_TYPE) != kIntArray)
        return ah[AH_DATA + offset];
    return (int16_t)rd16(ah + AH_DATA + 2 * offset);
}

void v6_writeArray(int array, int idx, int base, int value)
{
    uint8_t *ah = getArray(array);
    int offset;
    if (!ah)
        return;
    offset = base + idx * rd16(ah + AH_DIM1);
    if (offset < 0 || offset >= rd16(ah + AH_DIM1) * rd16(ah + AH_DIM2)) {
        plat_error("writeArray: array out of bounds");
        return;
    }
    if (rd16(ah + AH_TYPE) != kIntArray)
        ah[AH_DATA + offset] = (uint8_t)value;
    else
        wr16(ah + AH_DATA + 2 * offset, value);
}

/* readArrayFromIndexFile: LE16 num, a, b, c until num == 0 */
void v6_readArrayFromIndexFile(void)
{
    const uint8_t *p = g.img->aary, *end = p + g.img->aarySize;
    if (!p)
        return;
    while (p + 2 <= end) {
        int num = rd16(p), a, b, c;
        if (num == 0 || p + 8 > end)
            break;
        a = rd16(p + 2);
        b = rd16(p + 4);
        c = rd16(p + 6);
        p += 8;
        defineArray(num, c == kBitArray ? kBitArray : kIntArray, a, b);
    }
}

/* --- 00: the pushes ------------------------------------------------------------------ */

static void o6_pushByte(void)    { push(fetchScriptByte()); }
static void o6_pushWord(void)    { push(fetchScriptWordSigned()); }
static void o6_pushByteVar(void) { push(readVar(fetchScriptByte())); }
static void o6_pushWordVar(void) { push(readVar(fetchScriptWord())); }

/* --- helpers (script_v6.cpp) --------------------------------------------------------- */

/* the v6 sub-opcodes (scumm_v6.h) */
enum {
    SO_INT_ARRAY = 199, SO_BIT_ARRAY = 200, SO_NIBBLE_ARRAY = 201, SO_BYTE_ARRAY = 202,
    SO_STRING_ARRAY = 203, SO_UNDIM_ARRAY = 204
};
#define kObjectClassUntouchable 32
#define ROOM_VAL(v) (0x8000 + (v))              /* script.h: a room's bit variable */

static int currentScriptSlotIs(int script)
{
    return g.currentScript != 0xFF && g.slot[g.currentScript].number == script;
}

/* getStackList: a count on the stack, then that many values (the first pushed first) */
static int getStackList(int32_t *args, int maxnum)
{
    int num, i;
    for (i = 0; i < maxnum; i++)
        args[i] = 0;
    num = pop();
    if (num < 0 || num > maxnum) {
        plat_error("Too many items in stack list");
        return 0;
    }
    for (i = num; i--;)
        args[i] = pop();
    return num;
}

/* popRoomAndObj, v6: the room is on top */
static int popRoomAndObj(int *room)
{
    *room = pop();
    return pop();
}

static void o6_breakHere(void)
{
    updateScriptPtr();
    g.currentScript = 0xFF;
}

/* --- arrays, variables, arithmetic --------------------------------------------------- */

static void o6_byteArrayRead(void)  { int base = pop(); push(v6_readArray(fetchScriptByte(), 0, base)); }
static void o6_wordArrayRead(void)  { int base = pop(); push(v6_readArray((int)fetchScriptWord(), 0, base)); }

static void o6_byteArrayIndexedRead(void)
{
    int base = pop(), idx = pop();
    push(v6_readArray(fetchScriptByte(), idx, base));
}

static void o6_wordArrayIndexedRead(void)
{
    int base = pop(), idx = pop();
    push(v6_readArray((int)fetchScriptWord(), idx, base));
}

static void o6_dup(void) { int a = pop(); push(a); push(a); }
static void o6_not(void) { push(pop() == 0); }
static void o6_eq(void)  { int a = pop(), b = pop(); push(a == b); }
static void o6_neq(void) { int a = pop(), b = pop(); push(a != b); }
static void o6_gt(void)  { int a = pop(), b = pop(); push(b > a); }
static void o6_lt(void)  { int a = pop(), b = pop(); push(b < a); }
static void o6_le(void)  { int a = pop(), b = pop(); push(b <= a); }
static void o6_ge(void)  { int a = pop(), b = pop(); push(b >= a); }
static void o6_add(void) { int a = pop(), b = pop(); push(b + a); }
static void o6_sub(void) { int a = pop(), b = pop(); push(b - a); }
static void o6_mul(void) { int a = pop(), b = pop(); push(b * a); }
static void o6_land(void) { int a = pop(), b = pop(); push(b && a); }
static void o6_lor(void) { int a = pop(), b = pop(); push(b || a); }
static void o6_bor(void) { int a = pop(), b = pop(); push(b | a); }
static void o6_band(void) { int a = pop(), b = pop(); push(b & a); }
static void o6_pop(void) { pop(); }
static void o6_abs(void) { int a = pop(); push(a < 0 ? -a : a); }

static void o6_div(void)
{
    int a = pop(), b;
    if (a == 0) {
        plat_error("division by zero");
        return;
    }
    b = pop();
    push(b / a);
}

static void o6_writeByteVar(void) { writeVar(fetchScriptByte(), pop()); }
static void o6_writeWordVar(void) { writeVar(fetchScriptWord(), pop()); }

static void o6_byteArrayWrite(void)
{
    int a = pop();
    int array = fetchScriptByte();
    v6_writeArray(array, 0, pop(), a);
}

static void o6_wordArrayWrite(void)
{
    int a = pop();
    int array = (int)fetchScriptWord();
    v6_writeArray(array, 0, pop(), a);
}

static void o6_byteArrayIndexedWrite(void)
{
    int val = pop(), base = pop();
    int array = fetchScriptByte();
    v6_writeArray(array, pop(), base, val);
}

static void o6_wordArrayIndexedWrite(void)
{
    int val = pop(), base = pop();
    int array = (int)fetchScriptWord();
    v6_writeArray(array, pop(), base, val);
}

static void o6_byteVarInc(void) { int v = fetchScriptByte(); writeVar(v, readVar(v) + 1); }
static void o6_wordVarInc(void) { unsigned v = fetchScriptWord(); writeVar(v, readVar(v) + 1); }
static void o6_byteVarDec(void) { int v = fetchScriptByte(); writeVar(v, readVar(v) - 1); }
static void o6_wordVarDec(void) { unsigned v = fetchScriptWord(); writeVar(v, readVar(v) - 1); }

static void o6_byteArrayInc(void)
{
    int v = fetchScriptByte(), base = pop();
    v6_writeArray(v, 0, base, v6_readArray(v, 0, base) + 1);
}

static void o6_wordArrayInc(void)
{
    int v = (int)fetchScriptWord(), base = pop();
    v6_writeArray(v, 0, base, v6_readArray(v, 0, base) + 1);
}

static void o6_byteArrayDec(void)
{
    int v = fetchScriptByte(), base = pop();
    v6_writeArray(v, 0, base, v6_readArray(v, 0, base) - 1);
}

static void o6_wordArrayDec(void)
{
    int v = (int)fetchScriptWord(), base = pop();
    v6_writeArray(v, 0, base, v6_readArray(v, 0, base) - 1);
}

static void o6_dimArray(void)
{
    int data;
    switch (fetchScriptByte()) {
    case SO_INT_ARRAY:    data = kIntArray; break;
    case SO_BIT_ARRAY:    data = kBitArray; break;
    case SO_NIBBLE_ARRAY: data = kNibbleArray; break;
    case SO_BYTE_ARRAY:   data = kByteArray; break;
    case SO_STRING_ARRAY: data = kStringArray; break;
    case SO_UNDIM_ARRAY:  nukeArray((int)fetchScriptWord()); return;
    default: plat_error("o6_dimArray: default case"); return;
    }
    {
        int array = (int)fetchScriptWord();
        defineArray(array, data, 0, pop());
    }
}

static void o6_dim2dimArray(void)
{
    int a, b, data;
    switch (fetchScriptByte()) {
    case SO_INT_ARRAY:    data = kIntArray; break;
    case SO_BIT_ARRAY:    data = kBitArray; break;
    case SO_NIBBLE_ARRAY: data = kNibbleArray; break;
    case SO_BYTE_ARRAY:   data = kByteArray; break;
    case SO_STRING_ARRAY: data = kStringArray; break;
    default: plat_error("o6_dim2dimArray: default case"); return;
    }
    b = pop();
    a = pop();
    defineArray((int)fetchScriptWord(), data, a, b);
}

/* --- flow ---------------------------------------------------------------------------- */

static void o6_jump(void)
{
    int offset = fetchScriptWordSigned();
    /* kEnhGameBreakingBugFixes (docs/scummvm_samnmax.md section 2): script 101's missing
     * jump hangs the game, in the original too */
    if (g.game->id == GID_SAMNMAX && currentScriptSlotIs(101) && readVar(ROOM_VAL(97)) == 1 &&
        offset == 1)
        offset = -18;
    g.scriptPointer += offset;
}

static void o6_if(void)
{
    if (pop())
        o6_jump();
    else
        fetchScriptWord();
}

static void o6_ifNot(void)
{
    if (!pop())
        o6_jump();
    else
        fetchScriptWord();
}

static void o6_stopObjectCode(void) { stopObjectCode(); }

static void o6_startScript(void)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    int script, flags;
    getStackList(args, NUM_SCRIPT_LOCAL);
    script = pop();
    flags = pop();
    runScript(script, (flags & 1) != 0, (flags & 2) != 0, args);
}

static void o6_startScriptQuick(void)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    getStackList(args, NUM_SCRIPT_LOCAL);
    runScript(pop(), 0, 0, args);
}

static void o6_startScriptQuick2(void)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    getStackList(args, NUM_SCRIPT_LOCAL);
    runScript(pop(), 0, 1, args);
}

static void o6_startObject(void)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    int script, entryp, flags;
    getStackList(args, NUM_SCRIPT_LOCAL);
    entryp = pop();
    script = pop();
    flags = pop();
    runObjectScript(script, entryp, (flags & 1) != 0, (flags & 2) != 0, args);
}

static void o6_startObjectQuick(void)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    int script, entryp;
    getStackList(args, NUM_SCRIPT_LOCAL);
    entryp = pop();
    script = pop();
    runObjectScript(script, entryp, 0, 1, args);
}

static void o6_stopScript(void)
{
    int script = pop();
    if (script == 0)
        stopObjectCode();
    else
        stopScript(script);
}

static void o6_stopObjectScript(void) { stopObjectScript(pop()); }
static void o6_isScriptRunning(void) { push(isScriptRunning(pop())); }
static void o6_isRoomScriptRunning(void) { push(isRoomScriptRunning(pop())); }

static void o6_cutscene(void)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    getStackList(args, NUM_SCRIPT_LOCAL);
    beginCutscene(args);
}

static void o6_endCutscene(void) { endCutscene(); }
static void o6_beginOverride(void) { beginOverride(); }
static void o6_endOverride(void) { endOverride(); }

static void o6_freezeUnfreeze(void)
{
    int a = pop();
    if (a)
        freezeScripts(a);
    else
        unfreezeScripts();
}

static void delayAndBreak(uint32_t delay)
{
    g.slot[g.currentScript].delay = (int32_t)delay;
    g.slot[g.currentScript].status = SS_PAUSED;
    o6_breakHere();
}

static void o6_delay(void)        { delayAndBreak((uint16_t)pop()); }
static void o6_delaySeconds(void) { delayAndBreak((uint32_t)pop() * 60); }
static void o6_delayMinutes(void) { delayAndBreak((uint32_t)(uint16_t)pop() * 3600); }

static void o6_delayFrames(void)
{
    ScriptSlot *ss = &g.slot[g.currentScript];
    if (ss->delayFrameCount == 0)
        ss->delayFrameCount = (uint16_t)pop();
    else
        ss->delayFrameCount--;
    if (ss->delayFrameCount) {
        g.scriptPointer--;
        o6_breakHere();
    }
}

static void o6_getRandomNumber(void)
{
    int rnd = (int)scumm_random(0x7fff);
    rnd = rnd % (pop() + 1);
    VAR(VAR_RANDOM_NR) = rnd;
    push(rnd);
}

static void o6_getRandomNumberRange(void)
{
    int max = pop(), min = pop();
    int rnd = (int)scumm_random(0x7fff);
    rnd = min + (rnd % (max - min + 1));
    VAR(VAR_RANDOM_NR) = rnd;
    push(rnd);
}

static void o6_isAnyOf(void)
{
    int32_t list[100];
    int num = getStackList(list, 100);
    int32_t val = pop();
    while (--num >= 0)
        if (list[num] == val) {
            push(1);
            return;
        }
    push(0);
}

/* --- objects ------------------------------------------------------------------------- */

static void o6_ifClassOfIs(void)
{
    int32_t args[16];
    int num = getStackList(args, 16), obj = pop(), cond = 1;
    while (--num >= 0) {
        int cls = args[num], b = getClass(obj, cls);
        if (((cls & 0x80) && !b) || (!(cls & 0x80) && b))
            cond = 0;
    }
    push(cond);
}

static void o6_setClass(void)
{
    int32_t args[16];
    int num = getStackList(args, 16), obj = pop();
    while (--num >= 0) {
        int cls = args[num];
        if (cls == 0)
            g.classData[num] = 0;               /* ScummVM's: [num], not [obj] */
        else
            putClass(obj, cls, (cls & 0x80) != 0);
    }
}

static void o6_getState(void) { push(getState(pop())); }

static void o6_setState(void)
{
    int state = pop(), obj = pop();
    putState(obj, state);
    markObjectRectAsDirty(obj);
    if (gfx_bgNeedsRedraw())
        clearDrawObjectQueue();
}

static void o6_setOwner(void) { int owner = pop(), obj = pop(); setOwnerOf(obj, owner); }
static void o6_getOwner(void) { push(getOwner(pop())); }

static void o6_pickupObject(void)
{
    int room, i, obj = popRoomAndObj(&room);
    if (room == 0)
        room = g.roomResource;
    for (i = 0; i < NUM_INVENTORY; i++)         /* _numInventory: MAXS's 40 < 80 */
        if (g.inventory[i] == (uint16_t)obj) {
            putOwner(obj, VAR(VAR_EGO));
            runInventoryScript(obj);
            return;
        }
    addObjectToInventory(obj, room);
    putOwner(obj, VAR(VAR_EGO));
    putClass(obj, kObjectClassUntouchable, 1);
    putState(obj, 1);
    markObjectRectAsDirty(obj);
    clearDrawObjectQueue();
    runInventoryScript(obj);
}

static void o6_getObjectX(void) { push(getObjX(pop())); }
static void o6_getObjectY(void) { push(getObjY(pop())); }
static void o6_findInventory(void) { int idx = pop(), owner = pop(); push(findInventory(owner, idx)); }
static void o6_getInventoryCount(void) { push(getInventoryCount(pop())); }

static void o6_findObject(void)
{
    int y = pop(), x = pop();
    push(findObject(x, y));
}

static void o6_getActorFromXY(void)
{
    int y = pop(), x = pop();
    push(getActorFromPos(x, y));
}

static void o6_getVerbEntrypoint(void)
{
    int e = pop(), v = pop();
    push(getVerbEntrypoint(v, e));
}

static void o6_getVerbFromXY(void)
{
    int y = pop(), x = pop(), over = findVerbAtPos(x, y);
    if (over)
        over = g.verbs[over].verbid;
    push(over);
}

/* --- cursor, strings ----------------------------------------------------------------- */

enum {
    SO_CURSOR_ON = 144, SO_CURSOR_OFF = 145, SO_USERPUT_ON = 146, SO_USERPUT_OFF = 147,
    SO_CURSOR_SOFT_ON = 148, SO_CURSOR_SOFT_OFF = 149, SO_USERPUT_SOFT_ON = 150,
    SO_USERPUT_SOFT_OFF = 151, SO_CURSOR_IMAGE = 153, SO_CURSOR_HOTSPOT = 154,
    SO_CHARSET_SET = 156, SO_CHARSET_COLOR = 157, SO_CURSOR_TRANSPARENT = 214,
    SO_ASSIGN_STRING = 205, SO_ASSIGN_INT_LIST = 208, SO_ASSIGN_2DIM_LIST = 212
};

static void o6_cursorCommand(void)
{
    int32_t args[16];
    int i;
    switch (fetchScriptByte()) {
    case SO_CURSOR_ON:  g.cursor.state = 1; verbMouseOver(0); break;
    case SO_CURSOR_OFF: g.cursor.state = 0; verbMouseOver(0); break;
    case SO_USERPUT_ON:  g.userPut = 1; break;
    case SO_USERPUT_OFF: g.userPut = 0; break;
    case SO_CURSOR_SOFT_ON:
        g.cursor.state++;
        if (g.cursor.state > 1)
            plat_error("Cursor state greater than 1 in script");
        verbMouseOver(0);
        break;
    case SO_CURSOR_SOFT_OFF: g.cursor.state--; verbMouseOver(0); break;
    case SO_USERPUT_SOFT_ON:  g.userPut++; break;
    case SO_USERPUT_SOFT_OFF: g.userPut--; break;
    case SO_CURSOR_IMAGE: {
        /* an object's picture as the cursor.  Sam & Max: (0, 93) is skipped ("Post-load
         * fix for broken SAMNMAX savegames", ScummVM bug 14467) */
        int room, obj = popRoomAndObj(&room);
        if (g.game->id == GID_SAMNMAX && obj == 0 && room == 93)
            break;
        setCursorFromImg(obj, room, 1);
        break;
    }
    case SO_CURSOR_HOTSPOT: {
        int a = pop();
        setCursorHotspot(pop(), a);
        updateCursor();
        break;
    }
    case SO_CHARSET_SET:
        initCharset(pop());
        break;
    case SO_CHARSET_COLOR: {
        int cs = g.stringDefault[1].charset;
        getStackList(args, 16);
        for (i = 0; i < 16; i++)
            g.charsetColorMap[i] = g.charsetData[cs][i] = (uint8_t)args[i];
        break;
    }
    case SO_CURSOR_TRANSPARENT:
        setCursorTransparency(pop());
        break;
    default:
        halt("o6_cursorCommand: default case");
        return;
    }
    VAR(VAR_CURSORSTATE) = g.cursor.state;
    VAR(VAR_USERPUT) = g.userPut;
}

/* copyScriptString: the string with its terminator, and one more 0 */
static void copyScriptString(uint8_t *dst)
{
    int len = resStrLen(g.scriptPointer) + 1;
    memcpy(dst, g.scriptPointer, (size_t)len);
    g.scriptPointer += len;
    dst[len] = 0;
}

static void o6_arrayOps(void)
{
    int sub = fetchScriptByte();
    int array = (int)fetchScriptWord();
    int b, c, d, len;
    int32_t list[128];
    uint8_t *data;
    switch (sub) {
    case SO_ASSIGN_STRING:
        b = pop();
        len = resStrLen(g.scriptPointer);
        data = defineArray(array, kStringArray, 0, len + 1);
        if (data)
            copyScriptString(data + b);
        break;
    case SO_ASSIGN_INT_LIST:
        b = pop();
        c = pop();
        d = readVar((unsigned)array);
        if (d == 0)
            defineArray(array, kIntArray, 0, b + c);
        while (c--)
            v6_writeArray(array, 0, b + c, pop());
        break;
    case SO_ASSIGN_2DIM_LIST:
        b = pop();
        len = getStackList(list, 128);
        d = readVar((unsigned)array);
        if (d == 0) {
            plat_error("Must DIM a two dimensional array before assigning");
            return;
        }
        c = pop();
        while (--len >= 0)
            v6_writeArray(array, c, b + len, list[len]);
        break;
    default:
        halt("o6_arrayOps: default case");
    }
}

/* --- actors -------------------------------------------------------------------------- */

static Actor *derefActorSafe(int id)
{
    return isValidActor(id) ? &g.actors[id] : 0;
}

static void o6_putActorAtXY(void)
{
    int room = pop(), y = pop(), x = pop(), act = pop();
    Actor *a = derefActor(act);
    if (room == 0xFF || room == 0x7FFFFFFF) {
        room = a->room;
    } else {
        if (a->visible && g.currentRoom != room && VAR(VAR_TALK_ACTOR) == a->number)
            stopTalk();                          /* getTalkingActor() */
        if (room != 0)
            a->room = (int16_t)room;
    }
    actor_put(a, x, y, room);
}

static void o6_putActorAtObject(void)
{
    int room, x, y, dir, obj = popRoomAndObj(&room);
    Actor *a = derefActor(pop());
    if (whereIsObject(obj) != WIO_NOT_FOUND) {
        getObjectXYPos(obj, &x, &y, &dir);
    } else {
        x = 160;
        y = 120;
    }
    if (room == 0xFF)
        room = a->room;
    actor_put(a, x, y, room);
}

static void o6_faceActor(void)
{
    int obj = pop();
    actor_faceToObject(derefActor(pop()), obj);
}

static void o6_animateActor(void)
{
    int anim = pop(), act = pop();
    Actor *a = derefActorSafe(act);
    if (a)
        actor_animate(a, anim);
}

static void o6_walkActorTo(void)
{
    int y = pop(), x = pop();
    actor_startWalk(derefActor(pop()), x, y, -1);
}

static void o6_walkActorToObj(void)
{
    int dist = pop(), obj = pop(), act = pop(), x, y;
    Actor *a = derefActor(act);
    if (obj >= g.numActors) {
        int wio = whereIsObject(obj), dir;
        if (wio != WIO_FLOBJECT && wio != WIO_ROOM)
            return;
        getObjectXYPos(obj, &x, &y, &dir);
        actor_startWalk(a, x, y, dir);
    } else {
        Actor *a2;
        if (!isValidActor(obj))
            return;
        a2 = derefActor(obj);
        if (!actor_inCurrentRoom(a) || !actor_inCurrentRoom(a2))
            return;
        if (dist == 0) {
            dist = a2->scalex * a2->width / 0xFF;
            dist += dist / 2;
        }
        x = a2->x;
        y = a2->y;
        if (x < a->x)
            x += dist;
        else
            x -= dist;
        actor_startWalk(a, x, y, -1);
    }
}

static void o6_getActorRoom(void)
{
    int act = pop();
    Actor *a;
    if (act == 0 || act == 255) {
        push(0);
        return;
    }
    a = derefActorSafe(act);
    push(a ? a->room : 0);
}

static void o6_getActorMoving(void)   { push(derefActor(pop())->moving); }
static void o6_getActorWalkBox(void)  { Actor *a = derefActor(pop()); push(a->ignoreBoxes ? 0 : a->walkbox); }
static void o6_getActorCostume(void)  { push(derefActor(pop())->costume); }
static void o6_getActorElevation(void) { push(derefActor(pop())->elevation); }
static void o6_getActorWidth(void)    { push(derefActor(pop())->width); }
static void o6_getActorScaleX(void)   { push(derefActor(pop())->scalex); }
static void o6_getActorAnimCounter(void) { push(derefActor(pop())->cost.animCounter); }

static void o6_isActorInBox(void)
{
    int box = pop();
    Actor *a = derefActor(pop());
    push(checkXYInBoxBounds(box, a->x, a->y));
}

enum {
    SO_COSTUME = 76, SO_STEP_DIST = 77, SO_SOUND = 78, SO_WALK_ANIMATION = 79,
    SO_TALK_ANIMATION = 80, SO_STAND_ANIMATION = 81, SO_ANIMATION = 82, SO_DEFAULT = 83,
    SO_ELEVATION = 84, SO_ANIMATION_DEFAULT = 85, SO_PALETTE = 86, SO_TALK_COLOR = 87,
    SO_ACTOR_NAME = 88, SO_INIT_ANIMATION = 89, SO_ACTOR_WIDTH = 91, SO_SCALE = 92,
    SO_NEVER_ZCLIP = 93, SO_ALWAYS_ZCLIP = 94, SO_IGNORE_BOXES = 95, SO_FOLLOW_BOXES = 96,
    SO_ANIMATION_SPEED = 97, SO_SHADOW = 98, SO_TEXT_OFFSET = 99, SO_ACTOR_INIT = 197,
    SO_ACTOR_VARIABLE = 198, SO_ACTOR_IGNORE_TURNS_ON = 215, SO_ACTOR_IGNORE_TURNS_OFF = 216,
    SO_NEW = 217, SO_ALWAYS_ZCLIP_FT_DEMO = 225
};

static int curActor;                             /* _curActor (SO_ACTOR_INIT) */

/* Actor::setScale: -1 keeps that axis */
static void setScale(Actor *a, int sx, int sy)
{
    if (sx != -1)
        a->scalex = (uint8_t)sx;
    if (sy != -1)
        a->scaley = (uint8_t)sy;
    a->needRedraw = 1;
}

static void o6_actorOps(void)
{
    int32_t args[8];
    int i, j, k, sub = fetchScriptByte();
    Actor *a;
    if (sub == SO_ACTOR_INIT) {
        curActor = pop();
        return;
    }
    a = derefActorSafe(curActor);
    if (!a)
        return;
    switch (sub) {
    case SO_COSTUME:          actor_setCostume(a, pop()); break;
    case SO_STEP_DIST:        j = pop(); i = pop(); actor_setWalkSpeed(a, i, j); break;
    case SO_SOUND:
        k = getStackList(args, 8);
        for (i = 0; i < k; i++)
            a->sound[i] = (uint8_t)args[i];
        break;
    case SO_WALK_ANIMATION:   a->walkFrame = (uint8_t)pop(); break;
    case SO_TALK_ANIMATION:   a->talkStopFrame = (uint8_t)pop(); a->talkStartFrame = (uint8_t)pop(); break;
    case SO_STAND_ANIMATION:  a->standFrame = (uint8_t)pop(); break;
    case SO_ANIMATION:        pop(); pop(); pop(); break;
    case SO_DEFAULT:          actor_init(a, 0); break;
    case SO_ELEVATION:
        i = pop();                               /* Actor::setElevation */
        if (a->elevation != i) {
            a->elevation = (int16_t)i;
            a->needRedraw = 1;
        }
        break;
    case SO_ANIMATION_DEFAULT:
        a->initFrame = 1; a->walkFrame = 2; a->standFrame = 3;
        a->talkStartFrame = 4; a->talkStopFrame = 5;
        break;
    case SO_PALETTE:
        j = pop();
        i = pop();
        if (i < 0 || i > 255)
            plat_error("o6_actorOps: palette slot");
        else if (i < (int)sizeof(a->palette))   /* the costume reads 32 at most */
            a->palette[i] = (uint8_t)j;
        a->needRedraw = 1;                       /* Actor::setPalette */
        break;
    case SO_TALK_COLOR:       a->talkColor = (uint8_t)pop(); break;
    case SO_ACTOR_NAME: {                        /* loadPtrToResource(rtActorName, ...) */
        int len = resStrLen(g.scriptPointer) + 1;
        if (len > (int)sizeof(a->name)) {
            plat_error("SO_ACTOR_NAME: the name does not fit");
            return;
        }
        memcpy(a->name, g.scriptPointer, (size_t)len);
        g.scriptPointer += len;
        break;
    }
    case SO_INIT_ANIMATION:   a->initFrame = (uint8_t)pop(); break;
    case SO_ACTOR_WIDTH:      a->width = (uint8_t)pop(); break;
    case SO_SCALE:            i = pop(); setScale(a, i, i); break;
    case SO_NEVER_ZCLIP:      a->forceClip = 0; break;
    case SO_ALWAYS_ZCLIP_FT_DEMO:
    case SO_ALWAYS_ZCLIP:     a->forceClip = (uint8_t)pop(); break;
    case SO_IGNORE_BOXES:
    case SO_FOLLOW_BOXES:
        a->ignoreBoxes = sub == SO_IGNORE_BOXES;
        a->forceClip = 0;
        if (actor_inCurrentRoom(a))
            actor_put(a, a->x, a->y, a->room);
        break;
    case SO_ANIMATION_SPEED:  a->animSpeed = (uint8_t)pop(); a->animProgress = 0; break;
    case SO_SHADOW:           a->shadowMode = (uint8_t)pop(); break;
    case SO_TEXT_OFFSET:      a->talkPosY = (int16_t)pop(); a->talkPosX = (int16_t)pop(); break;
    case SO_ACTOR_VARIABLE:
        i = pop();
        j = pop();
        if (j >= 0 && j < 27)                    /* Actor::setAnimVar: assertRange */
            a->animVariable[j] = i;
        else
            plat_error("setAnimVar: out of range");
        break;
    case SO_ACTOR_IGNORE_TURNS_ON:  a->ignoreTurns = 1; break;
    case SO_ACTOR_IGNORE_TURNS_OFF: a->ignoreTurns = 0; break;
    case SO_NEW:              actor_init(a, 2); break;
    default:
        halt("o6_actorOps: default case");
    }
}

static void o6_getAnimateVariable(void)
{
    int var = pop();
    Actor *a = derefActor(pop());
    push(var >= 0 && var < 27 ? a->animVariable[var] : 0);
}

/* --- room ---------------------------------------------------------------------------- */

enum {
    SO_ROOM_SCROLL = 172, SO_ROOM_SCREEN = 174, SO_ROOM_PALETTE = 175, SO_ROOM_SHAKE_ON = 176,
    SO_ROOM_SHAKE_OFF = 177, SO_ROOM_INTENSITY = 179, SO_ROOM_SAVEGAME = 180,
    SO_ROOM_FADE = 181, SO_RGB_ROOM_INTENSITY = 182, SO_ROOM_SHADOW = 183,
    SO_SAVE_STRING = 184, SO_LOAD_STRING = 185, SO_ROOM_TRANSFORM = 186,
    SO_CYCLE_SPEED = 187, SO_ROOM_NEW_PALETTE = 213
};

static void o6_roomOps(void)
{
    int a, b, c, d, e;
    switch (fetchScriptByte()) {
    case SO_ROOM_SCROLL:
        b = pop();
        a = pop();
        if (a < g.screenWidth / 2) a = g.screenWidth / 2;
        if (b < g.screenWidth / 2) b = g.screenWidth / 2;
        if (a > g.roomWidth - g.screenWidth / 2) a = g.roomWidth - g.screenWidth / 2;
        if (b > g.roomWidth - g.screenWidth / 2) b = g.roomWidth - g.screenWidth / 2;
        VAR(VAR_CAMERA_MIN_X) = a;
        VAR(VAR_CAMERA_MAX_X) = b;
        break;
    case SO_ROOM_SCREEN:
        b = pop();
        a = pop();
        scumm_initScreens(a, b);
        break;
    case SO_ROOM_PALETTE:
        d = pop(); c = pop(); b = pop(); a = pop();
        setPalColor(d, a, b, c);
        break;
    case SO_ROOM_SHAKE_ON:
    case SO_ROOM_SHAKE_OFF:                      /* setShake: the picture only */
        break;
    case SO_ROOM_INTENSITY:
        c = pop(); b = pop(); a = pop();
        darkenPalette(a, a, a, b, c);
        break;
    case SO_ROOM_SAVEGAME:
        g.saveTemporaryState = 1;
        (void)pop();                             /* _saveLoadSlot */
        g.saveLoadFlag = pop();
        break;
    case SO_ROOM_FADE:
        a = pop();
        if (a) {
            g.switchRoomEffect = a & 0xFF;
            g.switchRoomEffect2 = (a >> 8) & 0xFF;
        } else {
            fadeIn(g.newEffect);
        }
        break;
    case SO_RGB_ROOM_INTENSITY:
        e = pop(); d = pop(); c = pop(); b = pop(); a = pop();
        darkenPalette(a, b, c, d, e);
        break;
    case SO_ROOM_SHADOW:
        e = pop(); d = pop(); c = pop(); b = pop(); a = pop();
        setShadowPalette(a, b, c, d, e, 0, 256);
        break;
    case SO_ROOM_TRANSFORM:
        d = pop(); c = pop(); b = pop(); a = pop();
        palManipulateInit(a, b, c, d);
        break;
    case SO_CYCLE_SPEED:
        b = pop();
        a = pop();
        if (a < 1 || a > 16) {
            plat_error("o6_roomOps: 187: color cycle");
            return;
        }
        g.colorCycle[a - 1].delay = (uint16_t)(b != 0 ? 0x4000 / (b * 0x4C) : 0);
        break;
    case SO_ROOM_NEW_PALETTE:
        setCurrentPalette(pop());                /* the original's path (kEnhMinorBugFixes off) */
        break;
    default:                                     /* SO_SAVE_STRING, SO_LOAD_STRING: errors */
        halt("o6_roomOps: default case");
    }
}

/* --- sound --------------------------------------------------------------------------- */

static void o6_startSound(void)  { sound_queue(pop()); }      /* Sound::startSound */
static void o6_startMusic(void)  { sound_queue(pop()); }
static void o6_stopSound(void)   { sound_stop(pop()); }
static void o6_stopMusic(void)   { sound_stop_all(); }

static void o6_isSoundRunning(void)
{
    int snd = pop();
    if (snd)
        snd = sound_running(snd);
    push(snd);
}

static void o6_soundKludge(void)
{
    int32_t list[16];
    int num = getStackList(list, 16);
    sound_kludge(list, num);
}

/* --- text ---------------------------------------------------------------------------- */

enum {
    SO_AT = 65, SO_COLOR = 66, SO_CLIPPED = 67, SO_CENTER = 69, SO_LEFT = 71,
    SO_OVERHEAD = 72, SO_MUMBLE = 74, SO_TEXTSTRING = 75, SO_BASEOP = 254, SO_END = 255
};

/* decodeParseString, v6: one sub-opcode per opcode; SO_BASEOP loads the slot's default,
 * SO_END saves it */
static void decodeParseString(int m, int n)
{
    TextSlot *st = &g.string[m];
    switch (fetchScriptByte()) {
    case SO_AT:
        st->ypos = (int16_t)pop();
        st->xpos = (int16_t)pop();
        st->overhead = 0;
        break;
    case SO_COLOR:   st->color = (uint8_t)pop(); break;
    case SO_CLIPPED: st->right = (int16_t)pop(); break;
    case SO_CENTER:  st->center = 1; st->overhead = 0; break;
    case SO_LEFT:    st->center = 0; st->overhead = 0; break;
    case SO_OVERHEAD: st->overhead = 1; st->no_talk_anim = 0; break;
    case SO_MUMBLE:  st->no_talk_anim = 1; break;
    case SO_TEXTSTRING: {
        int len = resStrLen(g.scriptPointer);
        printString(m, g.scriptPointer);
        g.scriptPointer += len + 1;
        break;
    }
    case SO_BASEOP:
        *st = g.stringDefault[m];               /* loadDefault */
        if (n)
            g.actorToPrintStrFor = pop();
        break;
    case SO_END:
        g.stringDefault[m] = *st;               /* saveDefault */
        break;
    default:
        halt("decodeParseString: default case");
    }
}

static void o6_printLine(void)   { g.actorToPrintStrFor = 0xFF; decodeParseString(0, 0); }
static void o6_printText(void)   { decodeParseString(1, 0); }
static void o6_printDebug(void)  { decodeParseString(2, 0); }
static void o6_printSystem(void) { decodeParseString(3, 0); }
static void o6_printActor(void)  { decodeParseString(0, 1); }
static void o6_printEgo(void)    { push(VAR(VAR_EGO)); decodeParseString(0, 1); }

static void o6_talkActor(void)
{
    g.actorToPrintStrFor = pop();
    g.string[0] = g.stringDefault[0];            /* loadDefault */
    actorTalk(g.scriptPointer);
    g.scriptPointer += resStrLen(g.scriptPointer) + 1;
}

static void o6_talkEgo(void)     { push(VAR(VAR_EGO)); o6_talkActor(); }
static void o6_stopTalking(void) { stopTalk(); }

/* --- the kernel functions ------------------------------------------------------------ */

int v6_saveSound;                                /* _saveSound (kernelSetFunctions 124): saveload.c */

static void o6_kernelSetFunctions(void)
{
    int32_t args[30];
    int num = getStackList(args, 30), i;
    Actor *a;
    switch (args[0]) {
    case 3:
        break;
    case 4:
        grabCursor(args[1], args[2], args[3], args[4]);
        break;
    case 5:
        fadeOut(args[1]);
        break;
    case 6:
        gfx_kernelRedraw();                      /* _fullRedraw, redrawBGAreas, actors */
        fadeIn(args[1]);
        break;
    case 9:                                      /* killAllScriptsExceptCurrent */
        for (i = 0; i < NUM_SCRIPT_SLOT; i++)
            if (i != g.currentScript) {
                g.slot[i].status = SS_DEAD;
                g.slot[i].cutsceneOverride = 0;
            }
        break;
    case 107:                                    /* the actor's scale */
        a = derefActor(args[1]);
        setScale(a, (uint8_t)args[2], -1);
        break;
    case 108:
    case 109:
        if (num != 6) {
            plat_error("o6_kernelSetFunctions 108/109: expected 6 params");
            return;
        }
        setShadowPalette(args[3], args[4], args[5], args[1], args[2], 0, 256);
        break;
    case 111:
        a = derefActor(args[1]);
        a->shadowMode = (uint8_t)(args[2] + args[3]);
        break;
    case 112:
        setShadowPalette(args[3], args[4], args[5], args[1], args[2], args[6], args[7]);
        break;
    case 117:
        freezeScripts(0x80);
        break;
    case 118:
        enqueueObject(args[1], args[2], args[3], args[4], args[5], args[6], args[7], args[8], 3);
        break;
    case 119:
        enqueueObject(args[1], args[2], args[3], args[4], args[5], args[6], args[7], args[8], 0);
        break;
    case 122:                                    /* iMUSE: VAR_SOUNDRESULT */
        sound_doCommand(num - 1, args + 1);
        break;
    case 124:
        v6_saveSound = args[1];
        break;
    case 104:                                    /* nukeFlObjects(args[2], args[3]) */
        nukeFlObjects(args[2], args[3]);
        break;
    case 110:                                    /* clearCharsetMask: the text's mask (P4) */
        text_clearCharsetMask();
        break;
    case 114:                                    /* Sam & Max's noir, the original's way */
        applyGrayscaleToPaletteRange(0, 254);
        break;
    case 120:
        swapPalColors(args[1], args[2]);
        break;
    case 123:
        copyPalColor(args[2], args[1]);
        break;
    default:                                     /* 8 startManiac: DOTT's */
        halt("o6_kernelSetFunctions: case not written");
    }
}

static void o6_kernelGetFunctions(void)
{
    int32_t args[30];
    getStackList(args, 30);
    switch (args[0]) {
    case 116:
        push(checkXYInBoxBounds(args[3], args[1], args[2]));
        break;
    case 212:
        push(derefActor(args[1])->frame);
        break;
    case 215:                                    /* _extraBoxFlags: none in v6 */
        push(getBoxFlags(args[1]));
        break;
    case 113:
        /* the main screen's pixel; "WORKAROUND for bug #1465": out of bounds (the screen
         * savers' hard-coded sizes in a smaller room) gives 0 */
        if (args[1] >= 0 && args[1] <= g.screenWidth && args[2] >= 0 &&
            args[2] <= scumm_virtscrHeight(0))
            push(plat_virtPixel(0, args[1], args[2]));
        else
            push(0);
        break;
    case 115: {                                  /* getSpecialBox */
        int i, r = -1;
        for (i = getNumBoxes() - 1; i >= 0; i--) {
            int flag = getBoxFlags(i);
            if (!(flag & kBoxInvisible) && (flag & kBoxPlayerOnly))
                break;
            if (checkXYInBoxBounds(i, args[1], args[2])) {
                r = i;
                break;
            }
        }
        push(r);
        break;
    }
    case 206:
        push(remapPaletteColor(args[1], args[2], args[3], -1));
        break;
    case 207: case 208: case 209: case 210: {    /* the object's x, y, width, height */
        int i = getObjectIndex(args[1]);
        if (i <= 0) {
            plat_error("o6_kernelGetFunctions: no such object");
            push(0);
            break;
        }
        push(args[0] == 207 ? g.objs[i].x_pos : args[0] == 208 ? g.objs[i].y_pos :
             args[0] == 209 ? g.objs[i].width : g.objs[i].height);
        break;
    }
    case 213: case 214: {                        /* a verb's left, top */
        int slot = getVerbSlot(args[1], 0);
        push(args[0] == 213 ? g.verbs[slot].x : g.verbs[slot].y);
        break;
    }
    default:                                     /* 211 getKeyState: Highway Surfin' */
        halt("o6_kernelGetFunctions: case not written");
    }
}

/* --- rooms, resources, waits --------------------------------------------------------- */

static void o6_loadRoom(void)
{
    startScene(pop());
    g.fullRedraw = 1;
}

/* resourceRoutines: loads, nukes, locks are the cache's (P3); today every resource is read in
 * place.  SO_LOAD_OBJECT, the charsets and the sounds (iMUSE asks whether one is loaded) act. */
enum {
    SO_LOAD_SCRIPT = 100, SO_LOAD_SOUND = 101, SO_LOAD_COSTUME = 102, SO_LOAD_ROOM = 103,
    SO_NUKE_SCRIPT = 104, SO_NUKE_SOUND = 105, SO_NUKE_COSTUME = 106, SO_NUKE_ROOM = 107,
    SO_LOCK_SCRIPT = 108, SO_LOCK_SOUND = 109, SO_LOCK_COSTUME = 110, SO_LOCK_ROOM = 111,
    SO_UNLOCK_SCRIPT = 112, SO_UNLOCK_SOUND = 113, SO_UNLOCK_COSTUME = 114,
    SO_UNLOCK_ROOM = 115, SO_CLEAR_HEAP = 116, SO_LOAD_CHARSET = 117, SO_NUKE_CHARSET = 118,
    SO_LOAD_OBJECT = 119
};

/* a room number as ensureResourceLoaded takes it: > 0x7F through _resourceMapper */
static int roomResource(int room)
{
    if (room > 0x7F)
        room = g.resourceMapper[room & 0x7F];
    return room > 0 && room < NUM_ROOMS ? room : 0;
}

static void o6_resourceRoutines(void)
{
    int sub = fetchScriptByte(), resid;
    switch (sub) {
    case SO_LOAD_SOUND:
        sound_loadResource(pop());
        break;
    case SO_NUKE_SOUND:
        sound_nukeResource(pop());
        break;
    /* the cache's (heap.c): a nuke makes the block the first to go (setResourceCounter
     * 0x7F), a lock is a preference.  A load reads nothing (session 7): a block is read where
     * it is used (res_get).  The golf's entry script loads 851 KB of costumes into a 587 KB
     * cache, and the disc read them, expired them, read them again: without the loads the
     * s10a run reads 1.18 MB instead of 2.35 (76 reads instead of 136), office1 1.10 instead
     * of 1.95, and no round more than before.  (Reading only those that fit without
     * expiring was worse: 1.81 MB.)  A lock on a block not read waits for it.  None of it
     * changes the game's logic. */
    case SO_LOAD_SCRIPT:
    case SO_LOAD_COSTUME:
    case SO_LOAD_ROOM:     pop(); break;
    case SO_NUKE_SCRIPT:   heap_markOld(RT_SCRIPT, pop()); break;
    case SO_NUKE_COSTUME:  heap_markOld(RT_COSTUME, pop()); break;
    case SO_NUKE_ROOM:     heap_markOld(RT_ROOM, roomResource(pop())); break;
    case SO_LOCK_SCRIPT:   heap_lock(RT_SCRIPT, pop()); break;
    case SO_LOCK_SOUND:    heap_lock(RT_SOUND, pop()); break;
    case SO_LOCK_COSTUME:  heap_lock(RT_COSTUME, pop()); break;
    case SO_LOCK_ROOM:     heap_lock(RT_ROOM, roomResource(pop())); break;
    case SO_UNLOCK_SCRIPT: heap_unlock(RT_SCRIPT, pop()); break;
    case SO_UNLOCK_SOUND:  heap_unlock(RT_SOUND, pop()); break;
    case SO_UNLOCK_COSTUME: heap_unlock(RT_COSTUME, pop()); break;
    case SO_UNLOCK_ROOM:   heap_unlock(RT_ROOM, roomResource(pop())); break;
    case SO_LOAD_CHARSET: case SO_NUKE_CHARSET:  /* pinned at boot (scumm_init) */
        resid = pop();
        (void)resid;
        break;
    case SO_LOAD_OBJECT: {
        int room, obj = popRoomAndObj(&room);
        loadFlObject(obj, room);
        break;
    }
    default:                                     /* SO_CLEAR_HEAP: an error in ScummVM too */
        halt("o6_resourceRoutines: default case");
    }
}

enum {
    SO_WAIT_FOR_ACTOR = 168, SO_WAIT_FOR_MESSAGE = 169, SO_WAIT_FOR_CAMERA = 170,
    SO_WAIT_FOR_SENTENCE = 171, SO_WAIT_FOR_ANIMATION = 226
};

static void o6_wait(void)
{
    int offs = -2;
    Actor *a;
    switch (fetchScriptByte()) {
    case SO_WAIT_FOR_ACTOR:
        offs = fetchScriptWordSigned();
        a = derefActor(pop());
        if (a->moving)
            break;
        return;
    case SO_WAIT_FOR_MESSAGE:
        if (VAR(VAR_HAVE_MSG))
            break;
        return;
    case SO_WAIT_FOR_CAMERA:
        if (g.camera.cur_x / 8 != g.camera.dest_x / 8)
            break;
        return;
    case SO_WAIT_FOR_SENTENCE:
        if (g.sentenceNum) {
            if (g.sentence[g.sentenceNum - 1].freezeCount && !isScriptInUse(VAR(VAR_SENTENCE_SCRIPT)))
                return;
            break;
        }
        if (!isScriptInUse(VAR(VAR_SENTENCE_SCRIPT)))
            return;
        break;
    case SO_WAIT_FOR_ANIMATION:
        offs = fetchScriptWordSigned();
        a = derefActor(pop());
        if (actor_inCurrentRoom(a) && a->needRedraw)
            break;
        return;
    default:
        halt("o6_wait: default case");
        return;
    }
    g.scriptPointer += offs;
    o6_breakHere();
}

static void o6_drawBox(void)
{
    int color = pop(), y2 = pop(), x2 = pop(), y = pop(), x = pop();
    plat_drawBox(x, y, x2, y2, color);
}

/* setObjectState: draw the object (its index in the draw queue), at (x, y) * 8 if asked */
static void setObjectState(int obj, int state, int x, int y)
{
    int i = getObjectIndex(obj);
    if (i == -1)
        return;
    if (x != -1 && x != 0x7FFFFFFF) {
        g.objs[i].x_pos = (int16_t)(x * 8);
        g.objs[i].y_pos = (int16_t)(y * 8);
    }
    addObjectToDrawQue(i);
    putState(obj, state);
}

static void o6_drawObject(void)
{
    int state = pop(), obj = pop();
    if (state == 0)                              /* "based on disassembly" */
        state = 1;
    setObjectState(obj, state, -1, -1);
}

static void o6_drawObjectAt(void)
{
    int y = pop(), x = pop(), obj = pop();
    setObjectState(obj, 1, x, y);
}

static void o6_stampObject(void)
{
    int state = pop(), y = pop(), x = pop(), object = pop(), objnum;
    if (state == 0)
        state = 1;
    objnum = getObjectIndex(object);
    if (objnum == -1)
        return;
    if (x != -1) {
        g.objs[objnum].x_pos = (int16_t)(x * 8);
        g.objs[objnum].y_pos = (int16_t)(y * 8);
    }
    putState(object, state);
    gfx_drawObject(objnum, 0);
}

static void o6_setBlastObjectWindow(void) { pop(); pop(); pop(); pop(); }

static void o6_drawBlastObject(void)
{
    int32_t args[16];
    int a, b, c, d, e;
    getStackList(args, 16);
    e = pop();
    d = pop();
    c = pop();
    b = pop();
    a = pop();
    enqueueObject(a, b, c, d, e, 0xFF, 0xFF, 1, 0);
}

static int objIsActor(int obj) { return obj < g.numActors; }

static int getObjNewDir(int obj)
{
    int dir, x, y;
    if (objIsActor(obj))
        return derefActor(obj)->facing;
    getObjectXYPos(obj, &x, &y, &dir);
    return dir;
}

static void o6_getObjectNewDir(void) { push(getObjNewDir(pop())); }
static void o6_getObjectOldDir(void) { push(newDirToOldDir(getObjNewDir(pop()))); }

static void o6_findAllObjects(void)
{
    int room = pop(), i;
    if (room != g.currentRoom) {
        plat_error("o6_findAllObjects: not the current room");
        return;
    }
    writeVar(0, 0);
    defineArray(0, kIntArray, 0, NUM_LOCAL_OBJECTS + 1);   /* _numLocalObjects: 189 < 200 */
    v6_writeArray(0, 0, 0, NUM_LOCAL_OBJECTS);
    for (i = 1; i < NUM_LOCAL_OBJECTS; i++)
        v6_writeArray(0, 0, i, g.objs[i].obj_nr);
    push(readVar(0));
}

/* getDistanceBetween: the larger of |dx| and |dy|, scaled by the actors' x scales */
static int getDistanceBetween(int is_obj_1, int b, int c, int is_obj_2, int e, int f)
{
    int i = 0xFF, j = 0xFF, x, y, x2, y2, dx, dy;
    if (is_obj_1) {
        if (getObjectOrActorXY(b, &x, &y) == -1)
            return -1;
        if (b < g.numActors)
            i = derefActor(b)->scalex;
    } else {
        x = b;
        y = c;
    }
    if (is_obj_2) {
        if (getObjectOrActorXY(e, &x2, &y2) == -1)
            return -1;
        if (e < g.numActors)
            j = derefActor(e)->scalex;
    } else {
        x2 = e;
        y2 = f;
    }
    dx = x - x2 < 0 ? x2 - x : x - x2;
    dy = y - y2 < 0 ? y2 - y : y - y2;
    return (dx > dy ? dx : dy) * 0xFF / ((i + j) / 2);
}

static void o6_distObjectObject(void) { int b = pop(), a = pop(); push(getDistanceBetween(1, a, 0, 1, b, 0)); }
static void o6_distObjectPt(void) { int c = pop(), b = pop(), a = pop(); push(getDistanceBetween(1, a, 0, 0, b, c)); }

static void o6_distPtPt(void)
{
    int d = pop(), c = pop(), b = pop(), a = pop();
    push(getDistanceBetween(0, a, b, 0, c, d));
}

static void o6_setObjectName(void)
{
    int obj = pop();
    const uint8_t *name = g.scriptPointer;
    g.scriptPointer += resStrLen(name) + 1;
    setObjectName(obj, name);
}

/* --- camera, sentences, boxes -------------------------------------------------------- */

static void o6_panCameraTo(void)
{
    g.camera.dest_x = pop();                     /* panCameraTo(x, 0), v < 7 */
    g.camera.mode = 3;                           /* kPanningCameraMode */
    g.camera.movingToActor = 0;
}

static void o6_actorFollowCamera(void) { actorFollowCamera(pop()); }

static void o6_setCameraAt(void)
{
    int at = pop();                              /* setCameraAtEx */
    g.camera.mode = 1;
    g.camera.cur_x = at;
    setCameraAt(at, 0);
    g.camera.movingToActor = 0;
}

static void o6_loadRoomWithEgo(void)
{
    int y = pop(), x = pop(), room, obj = popRoomAndObj(&room);
    Actor *a = derefActor(VAR(VAR_EGO));
    actor_put(a, 0, 0, room);
    g.egoPositioned = 0;
    VAR(VAR_WALKTO_OBJ) = obj;
    startSceneEgo(a->room, a, obj);
    VAR(VAR_WALKTO_OBJ) = 0;
    g.camera.cur_x = g.camera.dest_x = a->x;
    setCameraFollows(a, 0);
    g.fullRedraw = 1;
    if (x != -1 && x != 0x7FFFFFFF)
        actor_startWalk(a, x, y, -1);
}

static void o6_stopSentence(void)
{
    g.sentenceNum = 0;
    stopScript(VAR(VAR_SENTENCE_SCRIPT));
    clearClickedStatus();
}

static void o6_doSentence(void)
{
    int objectB = pop(), objectA, verb;
    pop();                                       /* dummy, in v6 */
    objectA = pop();
    verb = pop();
    doSentence(verb, objectA, objectB);
}

static void o6_setBoxFlags(void)
{
    int32_t table[65];
    int value = pop(), num = getStackList(table, 65);
    while (--num >= 0)
        setBoxFlags(table[num], value);
}

static void o6_createBoxMatrix(void) { createBoxMatrix(); }

/* --- random choices ------------------------------------------------------------------ */

static void shuffleArray(int num, int minIdx, int maxIdx)
{
    int range = maxIdx - minIdx, count = range * 2;
    while (count--) {
        int rand1 = (int)scumm_random((unsigned)range) + minIdx;
        int rand2 = (int)scumm_random((unsigned)range) + minIdx;
        int val1 = v6_readArray(num, 0, rand1), val2 = v6_readArray(num, 0, rand2);
        v6_writeArray(num, 0, rand1, val2);
        v6_writeArray(num, 0, rand2, val1);
    }
}

static void o6_shuffle(void)
{
    int b = pop(), a = pop();
    shuffleArray((int)fetchScriptWord(), a, b);
}

static void o6_pickOneOf(void)
{
    int32_t args[100];
    int num = getStackList(args, 100), i = pop();
    if (i < 0 || i > num) {                      /* ScummVM's check: args[num] is 0 */
        plat_error("o6_pickOneOf: out of range");
        return;
    }
    push(args[i]);
}

static void o6_pickOneOfDefault(void)
{
    int32_t args[100];
    int def = pop(), num = getStackList(args, 100), i = pop();
    push(i < 0 || i >= num ? def : args[i]);
}

static void o6_pickVarRandom(void)
{
    int32_t args[100];
    int num = getStackList(args, 100), value = (int)fetchScriptWord(), dim1, counter;
    if (readVar((unsigned)value) == 0) {
        defineArray(value, kIntArray, 0, num);
        for (counter = 0; counter < num; counter++)
            v6_writeArray(value, 0, counter + 1, args[counter]);
        shuffleArray(value, 1, num);
        v6_writeArray(value, 0, 0, 2);
        push(v6_readArray(value, 0, 1));
        return;
    }
    num = v6_readArray(value, 0, 0);
    dim1 = rd16(getArray(value) + AH_DIM1) - 1;
    if (dim1 < num) {
        int16_t var_2 = (int16_t)v6_readArray(value, 0, num - 1);
        shuffleArray(value, 1, dim1);
        num = v6_readArray(value, 0, 1) == var_2 ? 2 : 1;
    }
    v6_writeArray(value, 0, 0, num + 1);
    push(v6_readArray(value, 0, num));
}

static void o6_jumpToScript(void)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    int script, flags;
    getStackList(args, NUM_SCRIPT_LOCAL);
    script = pop();
    flags = pop();
    stopObjectCode();
    runScript(script, (flags & 1) != 0, (flags & 2) != 0, args);
}

static void o6_dummy(void) { }

/* --- verbs (v6: the slot chosen by SO_VERB_INIT, one sub-opcode per opcode) ----------- */

enum {
    SO_VERB_IMAGE = 124, SO_VERB_NAME = 125, SO_VERB_COLOR = 126, SO_VERB_HICOLOR = 127,
    SO_VERB_AT = 128, SO_VERB_ON = 129, SO_VERB_OFF = 130, SO_VERB_DELETE = 131,
    SO_VERB_NEW = 132, SO_VERB_DIMCOLOR = 133, SO_VERB_DIM = 134, SO_VERB_KEY = 135,
    SO_VERB_CENTER = 136, SO_VERB_NAME_STR = 137, SO_VERB_IMAGE_IN_ROOM = 139,
    SO_VERB_BAKCOLOR = 140, SO_SAVE_VERBS = 141, SO_RESTORE_VERBS = 142,
    SO_DELETE_VERBS = 143, SO_VERB_INIT = 196
};

static int curVerb, curVerbSlot;                 /* _curVerb, _curVerbSlot */

static void setVerbName(VerbSlot *vs, const uint8_t *src)   /* loadPtrToResource(rtVerb) */
{
    int len = resStrLen(src) + 1;
    if (len > (int)sizeof(vs->name)) {
        plat_error("verbOps: the name does not fit");
        len = (int)sizeof(vs->name);
    }
    memcpy(vs->name, src, (size_t)len);
    vs->name[sizeof(vs->name) - 1] = 0;
    vs->hasName = 1;
    verb_dropImage(vs);
}

static void o6_verbOps(void)
{
    int sub = fetchScriptByte(), slot, a, b;
    VerbSlot *vs;
    if (sub == SO_VERB_INIT) {
        curVerb = pop();
        curVerbSlot = getVerbSlot(curVerb, 0);
        if (curVerbSlot < 0 || curVerbSlot >= NUM_VERBS)
            plat_error("new verb slot");
        return;
    }
    vs = &g.verbs[curVerbSlot];
    slot = curVerbSlot;
    switch (sub) {
    case SO_VERB_IMAGE:
        a = pop();
        if (curVerbSlot) {
            setVerbObject(g.roomResource, a, slot);
            vs->type = 1;                        /* kImageVerbType */
        }
        break;
    case SO_VERB_NAME:
        setVerbName(vs, g.scriptPointer);
        g.scriptPointer += resStrLen(g.scriptPointer) + 1;
        vs->type = 0;                            /* kTextVerbType */
        vs->imgindex = 0;
        break;
    case SO_VERB_COLOR:    vs->color = (uint8_t)pop(); break;
    case SO_VERB_HICOLOR:  vs->hicolor = (uint8_t)pop(); break;
    case SO_VERB_AT:
        vs->y = (int16_t)pop();
        vs->x = (int16_t)pop();                  /* curRect.left = origLeft */
        break;
    case SO_VERB_ON:       vs->curmode = 1; break;
    case SO_VERB_OFF:      vs->curmode = 0; break;
    case SO_VERB_DELETE:   killVerb(slot); break;
    case SO_VERB_NEW:
        slot = getVerbSlot(curVerb, 0);
        if (slot == 0) {
            for (slot = 1; slot < NUM_VERBS; slot++)
                if (g.verbs[slot].verbid == 0)
                    break;
            if (slot == NUM_VERBS) {
                halt("Too many verbs");
                return;
            }
            curVerbSlot = slot;
        }
        vs = &g.verbs[slot];
        vs->verbid = (uint16_t)curVerb;
        vs->color = 2;
        vs->hicolor = 0;
        vs->dimcolor = 8;
        vs->type = 0;
        vs->charset = (uint8_t)g.stringDefault[0].charset;
        vs->curmode = 0;
        vs->saveid = 0;
        vs->key = 0;
        vs->center = 0;
        vs->imgindex = 0;
        break;
    case SO_VERB_DIMCOLOR: vs->dimcolor = (uint8_t)pop(); break;
    case SO_VERB_DIM:      vs->curmode = 2; break;
    case SO_VERB_KEY:      vs->key = (uint8_t)pop(); break;
    case SO_VERB_CENTER:   vs->center = 1; break;
    case SO_VERB_NAME_STR: {
        const uint8_t *ah;
        a = pop();
        ah = a ? heap_address(RT_STRING, a) : 0;   /* getStringAddress: the array's data */
        if (ah)
            setVerbName(vs, ah + AH_DATA);
        else {
            vs->name[0] = 0;
            vs->hasName = a == 0;                /* "": an empty name */
            verb_dropImage(vs);
        }
        vs->type = 0;
        vs->imgindex = 0;
        break;
    }
    case SO_VERB_IMAGE_IN_ROOM:
        b = pop();
        a = pop();
        if (slot && a != vs->imgindex) {
            setVerbObject(b, a, slot);
            vs->type = 1;
            vs->imgindex = (uint16_t)a;
        }
        break;
    case SO_VERB_BAKCOLOR: vs->bkcolor = (uint8_t)pop(); break;
    case SO_END:
        drawVerb(slot, 0);
        verbMouseOver(0);
        break;
    default:
        halt("o6_verbOps: default case");
    }
}

static void o6_saveRestoreVerbs(void)
{
    int c = pop(), b = pop(), a = pop(), slot, slot2;
    switch (fetchScriptByte()) {
    case SO_SAVE_VERBS:
        for (; a <= b; a++) {
            slot = getVerbSlot(a, 0);
            if (slot && g.verbs[slot].saveid == 0) {
                g.verbs[slot].saveid = (uint8_t)c;
                drawVerb(slot, 0);
                verbMouseOver(0);
            }
        }
        break;
    case SO_RESTORE_VERBS:
        for (; a <= b; a++) {
            slot = getVerbSlot(a, c);
            if (slot) {
                slot2 = getVerbSlot(a, 0);
                if (slot2)
                    killVerb(slot2);
                slot = getVerbSlot(a, c);
                g.verbs[slot].saveid = 0;
                drawVerb(slot, 0);
                verbMouseOver(0);
            }
        }
        break;
    case SO_DELETE_VERBS:
        for (; a <= b; a++) {
            slot = getVerbSlot(a, c);
            if (slot)
                killVerb(slot);
        }
        break;
    default:
        halt("o6_saveRestoreVerbs: default case");
    }
}

/* --- system, boxes, time, pixels ----------------------------------------------------- */

static void o6_systemOps(void)
{
    switch (fetchScriptByte()) {
    case 160:                                    /* SO_QUIT */
        g.quit = 1;
        break;
    default:                                     /* 158 SO_RESTART, 159 SO_PAUSE */
        halt("o6_systemOps: restart / pause (not written)");
    }
}

static void o6_setBoxSet(void)
{
    if (!boxes_setBoxSet(pop() - 1))
        plat_error("o6_setBoxSet: no such box set");
}

static void o6_getDateTime(void)
{
    int t[5];
    plat_timeDate(t);                            /* year - 1900, month 0-11, day, hour, minute */
    VAR(VAR_TIMEDATE_YEAR) = t[0];
    VAR(VAR_TIMEDATE_MONTH) = t[1];
    VAR(VAR_TIMEDATE_DAY) = t[2];
    VAR(VAR_TIMEDATE_HOUR) = t[3];
    VAR(VAR_TIMEDATE_MINUTE) = t[4];
}

static void o6_getPixel(void)
{
    int y = pop(), x = pop(), virt = scumm_findVirtScreen(y);
    if (virt < 0 || x > g.screenWidth - 1 || x < 0) {
        push(-1);
        return;
    }
    push(plat_virtPixel(virt, x, y - scumm_virtscrTop(virt)));
}

static void o6_getActorLayer(void)
{
    derefActor(pop());
    push(0);                                     /* _layer: only v7's SO_ACTOR_DEPTH sets it */
}

static void o6_pseudoRoom(void)
{
    int32_t list[100];
    int num = getStackList(list, 100), value = pop();
    while (--num >= 0)
        if (list[num] > 0x7F)
            g.resourceMapper[list[num] & 0x7F] = (uint8_t)value;
}

#include "opcodes_v6_gen.h"

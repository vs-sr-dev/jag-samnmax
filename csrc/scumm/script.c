/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * script.c - the script VM: slots, nesting, variables, freeze, cutscenes, sentences.
 * Transcribed from ScummVM engines/scumm/script.cpp (v4 path, no HE, no workarounds).
 */
#include <stdio.h>
#include <string.h>
#include "scumm.h"

Scumm g;

static char tbuf[128];

#define VM_STACK_SIZE_V6 ((int)(sizeof(g.vmStack) / sizeof(g.vmStack[0])))

static void initializeLocals(int slot, const int32_t *vars)
{
    int i;
    for (i = 0; i < NUM_SCRIPT_LOCAL; i++)
        g.localvar[slot][i] = vars ? vars[i] : 0;
}

/* The port's: every slot from slotsTop on is dead (status 0: a frozen slot is a live one, and
 * every kill writes SS_DEAD).  A slot comes alive through getScriptSlot (the first dead one)
 * or abortCutscene (slot_live); slotsTop rises then, and comes down over dead slots at each
 * runAllScripts.  The loops that look at live slots only stop at it (session 4: the scans of
 * 80 slots every round were ~5 % of the 68000 in FOA's room 4).  A slot that rises above it
 * has its didexec cleared then: runAllScripts clears every slot's at its start, and a dead
 * slot's is not set meanwhile.  Too high is never wrong, only slower; a load counts it again.
 * isScriptInUse and killScriptsAndResources still go over every slot (they read or write
 * dead slots too). */
static int slotsTop = NUM_SCRIPT_SLOT;

static void slot_live(int slot)
{
    if (slot >= slotsTop) {
        g.slot[slot].didexec = 0;
        slotsTop = slot + 1;
    }
}

void script_afterLoad(void)
{
    for (slotsTop = NUM_SCRIPT_SLOT; slotsTop > 1 && g.slot[slotsTop - 1].status == SS_DEAD;
         slotsTop--)
        ;
}

static int getScriptSlot(void)
{
    int i;
    for (i = 1; i < slotsTop; i++)
        if (g.slot[i].status == SS_DEAD)
            return i;
    if (i < NUM_SCRIPT_SLOT) {               /* the first dead one is slotsTop itself */
        slot_live(i);
        return i;
    }
    plat_error("Too many scripts running");
    return -1;
}

static void getScriptBaseAddress(void)
{
    ScriptSlot *ss;
    if (g.currentScript == 0xFF)
        return;
    ss = &g.slot[g.currentScript];
    switch (ss->where) {
    case WIO_LOCAL:
    case WIO_ROOM:
        g.scriptOrgPointer = g.roomPtr;
        break;
    case WIO_GLOBAL:
        g.scriptOrgPointer = res_script(ss->number);
        break;
    case WIO_INVENTORY: {                        /* the object's OC block (rtInventory) */
        int idx;
        for (idx = 0; idx < NUM_INVENTORY; idx++)
            if (g.inventory[idx] == ss->number)
                break;
        if (idx == NUM_INVENTORY)
            plat_error("getScriptBaseAddress: object not in the inventory");
        else
            g.scriptOrgPointer = g.inventoryPtr[idx];
        break;
    }
    case WIO_FLOBJECT:                           /* the FLOB resource */
        g.scriptOrgPointer = flob_base(ss->number);
        break;
    default:
        plat_error("getScriptBaseAddress: where?");
    }
}

static void resetScriptPointer(void)
{
    if (g.currentScript == 0xFF)
        return;
    g.scriptPointer = g.scriptOrgPointer + g.slot[g.currentScript].offs;
}

void updateScriptPtr(void)
{
    if (g.currentScript == 0xFF)
        return;
    g.slot[g.currentScript].offs = (uint32_t)(g.scriptPointer - g.scriptOrgPointer);
}

/* ---- v6: the frequent opcodes in line (session 9) ----
 * The Escher room (37) runs ~510 opcodes a round, half of them pushWordVar / pushWord /
 * writeWordVar / ifNot; on the Jaguar the interpreter was ~57 % of the 68000 there: each
 * opcode went executeScript -> opcodes_execute (a 108-byte frame) -> opcodes_execute_v6 (140)
 * -> o6_x -> fetchScriptWord, readVar, push, all calls.  Here the script pointer and the VM
 * stack live in registers; the opcodes below are done in line, every other one (and any of
 * these whose operands would take the old path to an error, or SnM's jump fix, o6_jump) goes
 * to opcodes_execute_v6 exactly as before, nothing consumed.  Same trace lines. */
static inline int v6_readVar(unsigned var, const int32_t *loc)
{
    if (var < NUM_VARIABLES)
        return g.vars[var];
    if ((var & 0xC000) == 0x4000 && (var & 0xFFF) <= 20)   /* readVar's local variable */
        return loc[var & 0xFFF];
    return readVar(var);
}

static inline void v6_writeVar(unsigned var, int value, int32_t *loc)
{
    if (!g.trace) {
        if (var < NUM_VARIABLES) {
            g.vars[var] = value;
            return;
        }
        if ((var & 0xC000) == 0x4000 && (var & 0xFFF) <= 20) {
            loc[var & 0xFFF] = value;
            return;
        }
    }
    writeVar(var, value);
}

static void executeScript_v6(void)
{
    int32_t *const base = g.vmStack;
    int32_t *const top = g.vmStack + VM_STACK_SIZE_V6;
    const uint8_t *ip = g.scriptPointer;
    int32_t *sp, *loc;
    int a, b;
    uint8_t op;

    if (g.currentScript == 0xFF || g.halted)
        return;
    g.slot[g.currentScript].didexec = 1;
    loc = g.localvar[g.currentScript];
    sp = base + g.stackPos;
    if (g.stackPos < 0 || g.stackPos > VM_STACK_SIZE_V6)
        sp = 0;                                  /* only the old path from here (its errors) */
    for (;;) {
        op = *ip++;
        if (g.trace) {
            unsigned at;
            g.scriptPointer = ip;
            at = (unsigned)(ip - g.scriptOrgPointer);
            if (g.scriptOrgPointer == g.roomPtr && g.roomImgPtr && g.roomImgPtr != g.roomPtr)
                at += (unsigned)res_blockSize(g.roomImgPtr) - 8;
            sprintf(tbuf, "Script %d, offset 0x%x: [%X] %s()", g.slot[g.currentScript].number,
                    at, op, opcodeName(op));
            plat_trace(tbuf);
        }
        if (!sp)
            goto generic;
        switch (op) {
        case 0x00:                               /* pushByte */
            if (sp >= top) goto generic;
            *sp++ = *ip++;
            continue;
        case 0x01:                               /* pushWord */
            if (sp >= top) goto generic;
            *sp++ = (int16_t)rd16(ip);
            ip += 2;
            continue;
        case 0x02:                               /* pushByteVar */
            if (sp >= top) goto generic;
            *sp++ = v6_readVar(*ip++, loc);
            continue;
        case 0x03:                               /* pushWordVar */
            if (sp >= top) goto generic;
            *sp++ = v6_readVar(rd16(ip), loc);
            ip += 2;
            continue;
        case 0x0C:                               /* dup */
            if (sp <= base || sp >= top) goto generic;
            sp[0] = sp[-1];
            sp++;
            continue;
        case 0x0D:                               /* not */
            if (sp <= base) goto generic;
            sp[-1] = sp[-1] == 0;
            continue;
        case 0x1A:                               /* pop */
            if (sp <= base) goto generic;
            sp--;
            continue;
        case 0xC4:                               /* abs */
            if (sp <= base) goto generic;
            if (sp[-1] < 0)
                sp[-1] = -sp[-1];
            continue;
        case 0x0E: case 0x0F: case 0x10: case 0x11: case 0x12: case 0x13: case 0x14:
        case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0xD6: case 0xD7:
            if (sp < base + 2) goto generic;
            a = sp[-1];
            b = sp[-2];
            switch (op) {
            case 0x0E: b = a == b; break;        /* eq */
            case 0x0F: b = a != b; break;        /* neq */
            case 0x10: b = b > a; break;         /* gt */
            case 0x11: b = b < a; break;         /* lt */
            case 0x12: b = b <= a; break;        /* le */
            case 0x13: b = b >= a; break;        /* ge */
            case 0x14: b = b + a; break;         /* add */
            case 0x15: b = b - a; break;         /* sub */
            case 0x16: b = b * a; break;         /* mul */
            case 0x17:                           /* div */
                if (!a) goto generic;            /* its error */
                b = b / a;
                break;
            case 0x18: b = b && a; break;        /* land */
            case 0x19: b = b || a; break;        /* lor */
            case 0xD6: b = b & a; break;         /* band */
            default:   b = b | a; break;         /* bor */
            }
            sp--;
            sp[-1] = b;
            continue;
        case 0x42:                               /* writeByteVar */
            if (sp <= base) goto generic;
            a = *--sp;
            v6_writeVar(*ip++, a, loc);
            continue;
        case 0x43:                               /* writeWordVar */
            if (sp <= base) goto generic;
            a = *--sp;
            v6_writeVar(rd16(ip), a, loc);
            ip += 2;
            continue;
        case 0x4E: case 0x56:                    /* byteVarInc, byteVarDec */
            a = *ip++;
            v6_writeVar(a, v6_readVar(a, loc) + (op == 0x4E ? 1 : -1), loc);
            continue;
        case 0x4F: case 0x57:                    /* wordVarInc, wordVarDec */
            a = rd16(ip);
            ip += 2;
            v6_writeVar(a, v6_readVar(a, loc) + (op == 0x4F ? 1 : -1), loc);
            continue;
        case 0x5C: case 0x5D:                    /* if, ifNot */
            if (sp <= base) goto generic;
            if ((sp[-1] != 0) == (op == 0x5C)) { /* the jump */
                a = (int16_t)rd16(ip);
                if (a == 1) goto generic;        /* o6_jump's SnM fix may apply */
                sp--;
                ip += 2 + a;
            } else {
                sp--;
                ip += 2;
            }
            continue;
        case 0x73:                               /* jump */
            a = (int16_t)rd16(ip);
            if (a == 1) goto generic;
            ip += 2 + a;
            continue;
        default:
            break;
        }
    generic:
        g.scriptPointer = ip;
        if (sp)
            g.stackPos = (int)(sp - base);
        g.opcode = op;
        opcodes_execute_v6(op);
        if (g.currentScript == 0xFF || g.halted)
            return;
        g.slot[g.currentScript].didexec = 1;     /* the next opcode's, as executeScript */
        loc = g.localvar[g.currentScript];
        ip = g.scriptPointer;
        sp = base + g.stackPos;
        if (g.stackPos < 0 || g.stackPos > VM_STACK_SIZE_V6)
            sp = 0;
    }
}

static void executeScript(void)
{
    if (g.game->version >= 6) {
        executeScript_v6();
        return;
    }
    while (g.currentScript != 0xFF && !g.halted) {
        g.opcode = fetchScriptByte();
        g.slot[g.currentScript].didexec = 1;
        if (g.trace) {
            unsigned at = (unsigned)(g.scriptPointer - g.scriptOrgPointer);
            /* a room's code, counted from its ROOM as in the original file: the banked
             * cartridge moved the room's pictures out, and they all came before the code
             * (tools/v5jag.py checks it) */
            if (g.scriptOrgPointer == g.roomPtr && g.roomImgPtr && g.roomImgPtr != g.roomPtr)
                at += (unsigned)res_blockSize(g.roomImgPtr) - 8;
            sprintf(tbuf, "Script %d, offset 0x%x: [%X] %s()", g.slot[g.currentScript].number,
                    at, g.opcode, opcodeName(g.opcode));
            plat_trace(tbuf);
        }
        executeOpcode(g.opcode);
    }
}

void executeOpcode(uint8_t op)
{
    opcodes_execute(op);
}

static void runScriptNested(int script)
{
    NestedScript *nest;
    ScriptSlot *slot;

    updateScriptPtr();
    if (g.numNestedScripts >= MAX_NESTING)
        plat_error("Too many nested scripts");
    nest = &g.nest[g.numNestedScripts];
    if (g.currentScript == 0xFF) {
        nest->number = 0;
        nest->where = 0xFF;
    } else {
        slot = &g.slot[g.currentScript];
        nest->number = slot->number;
        nest->where = slot->where;
        nest->slot = g.currentScript;
    }
    g.numNestedScripts++;

    g.currentScript = (uint8_t)script;
    getScriptBaseAddress();
    resetScriptPointer();
    executeScript();

    if (g.numNestedScripts != 0)
        g.numNestedScripts--;

    if (nest->number) {
        slot = &g.slot[nest->slot];
        if (slot->number == nest->number && slot->where == nest->where &&
            slot->status != SS_DEAD && slot->freezeCount == 0) {
            g.currentScript = nest->slot;
            getScriptBaseAddress();
            resetScriptPointer();
            return;
        }
    }
    g.currentScript = 0xFF;
}

void runScript(int script, int freezeResistant, int recursive, const int32_t *lvarptr)
{
    ScriptSlot *s;
    uint32_t scriptOffs;
    uint8_t scriptType;
    int slot;
    unsigned number;

    if (!script)
        return;
    if (!recursive)
        stopScript(script);

    number = (g.currentScript != 0xFF) ? g.slot[g.currentScript].number : 0;

    if (script < NUM_GLOBAL_SCRIPTS) {
        scriptOffs = (uint32_t)res_headerSize();    /* _resourceHeaderSize */
        scriptType = WIO_GLOBAL;
        if (g.trace) {
            sprintf(tbuf, "runScript(Global-%d) from %u-%d", script, number, g.roomResource);
            plat_trace(tbuf);
        }
    } else {
        scriptOffs = g.localScriptOffsets[script - NUM_GLOBAL_SCRIPTS];
        if (scriptOffs == 0)
            plat_error("Local script is not in this room");
        scriptType = WIO_LOCAL;
        if (g.trace) {
            sprintf(tbuf, "runScript(%d) from %u-%d", script, number, g.roomResource);
            plat_trace(tbuf);
        }
    }

    slot = getScriptSlot();
    s = &g.slot[slot];
    s->number = (uint16_t)script;
    s->offs = scriptOffs;
    s->status = SS_RUNNING;
    s->where = scriptType;
    s->freezeResistant = (uint8_t)freezeResistant;
    s->recursive = (uint8_t)recursive;
    s->freezeCount = 0;
    s->delayFrameCount = 0;
    s->cycle = 1;
    initializeLocals(slot, lvarptr);
    runScriptNested(slot);
}

/* getVerbEntrypoint: the verb table sits 19 bytes into the OBCD block (GF_SMALL_HEADER) or
 * is its VERB block (v5, the offsets from the VERB block's start) */
int getVerbEntrypoint(int obj, int entry)
{
    const uint8_t *objptr, *verbptr;
    int verboffs, small = (g.game->features & GF_SMALL_HEADER) != 0;
    if (whereIsObject(obj) == WIO_NOT_FOUND)
        return 0;
    objptr = getOBCDFromObject(obj);
    if (!objptr)
        return 0;
    verbptr = small ? objptr + 19 : findResource(MKTAG('V','E','R','B'), objptr);
    if (!verbptr)
        plat_error("getVerbEntrypoint: no VERB block");
    verboffs = (int)(verbptr - objptr);
    if (!small)
        verbptr += res_headerSize();
    for (;;) {
        if (!*verbptr)
            return 0;
        if (*verbptr == entry || *verbptr == 0xFF)
            break;
        verbptr += 3;
    }
    return small ? rd16(verbptr + 1) : verboffs + rd16(verbptr + 1);
}

void runObjectScript(int object, int entry, int freezeResistant, int recursive, const int32_t *vars)
{
    ScriptSlot *s;
    uint32_t obcd;
    int where, offs, slot;

    if (!object)
        return;
    if (!recursive)
        stopObjectScript(object);
    where = whereIsObject(object);
    if (where == WIO_NOT_FOUND)
        return;
    obcd = getOBCDOffs(object);
    slot = getScriptSlot();
    offs = getVerbEntrypoint(object, entry);
    if (offs == 0)
        return;
    s = &g.slot[slot];
    s->number = (uint16_t)object;
    s->offs = obcd + offs;
    s->status = SS_RUNNING;
    s->where = (uint8_t)where;
    s->freezeResistant = (uint8_t)freezeResistant;
    s->recursive = (uint8_t)recursive;
    s->freezeCount = 0;
    s->delayFrameCount = 0;
    s->cycle = 1;
    initializeLocals(slot, vars);
    runScriptNested(slot);
}

static void stopIn(int script, int global)
{
    ScriptSlot *ss = g.slot;
    int i;
    if (script == 0)
        return;
    for (i = 0; i < slotsTop; i++, ss++) {
        int isGlobal = (ss->where == WIO_GLOBAL || ss->where == WIO_LOCAL);
        int isObject = (ss->where == WIO_ROOM || ss->where == WIO_INVENTORY || ss->where == WIO_FLOBJECT);
        if (script == ss->number && ss->status != SS_DEAD && (global ? isGlobal : isObject)) {
            ss->number = 0;
            ss->status = SS_DEAD;
            if (g.currentScript == i)
                g.currentScript = 0xFF;
        }
    }
    for (i = 0; i < g.numNestedScripts; ++i) {
        NestedScript *n = &g.nest[i];
        int isGlobal = (n->where == WIO_GLOBAL || n->where == WIO_LOCAL);
        int isObject = (n->where == WIO_ROOM || n->where == WIO_INVENTORY || n->where == WIO_FLOBJECT);
        if (n->number == script && (global ? isGlobal : isObject)) {
            n->number = 0;
            n->slot = 0xFF;
            n->where = 0xFF;
        }
    }
}

void stopScript(int script)       { stopIn(script, 1); }
void stopObjectScript(int script) { stopIn(script, 0); }

/* stopObjectCode, the v3-v5 branch */
void stopObjectCode(void)
{
    ScriptSlot *ss = &g.slot[g.currentScript];
    if (g.game->version >= 6) {
        /* v6: only this slot ends (ScummVM script.cpp).  The v4/v5 way below stopped every
         * script of the object: in Bumpusville's VR (room 49) the key's verb 91 script, run
         * nested from global 54 while the key's pick-up script waited, took that one with it,
         * and its loadRoom(48) never came (session 11, the user's play 7 and 8) */
        if (ss->cutsceneOverride)
            plat_error("Script ending with active cutscene/override");
        ss->number = 0;
        ss->status = SS_DEAD;
    } else if (ss->where != WIO_GLOBAL && ss->where != WIO_LOCAL) {
        stopObjectScript(ss->number);
    } else {
        if (ss->cutsceneOverride)
            plat_error("Script ending with active cutscene/override");
        ss->number = 0;
        ss->status = SS_DEAD;
    }
    g.currentScript = 0xFF;
}

void freezeScripts(int flag)
{
    int i;
    for (i = 0; i < slotsTop; i++) {
        if (g.currentScript != i && g.slot[i].status != SS_DEAD &&
            (!g.slot[i].freezeResistant || flag >= 0x80)) {
            g.slot[i].status |= 0x80;
            g.slot[i].freezeCount++;
        }
    }
    for (i = 0; i < NUM_SENTENCE; i++)
        g.sentence[i].freezeCount++;
    if (g.cutSceneScriptIndex != 0xFF) {
        g.slot[g.cutSceneScriptIndex].status &= 0x7F;
        g.slot[g.cutSceneScriptIndex].freezeCount = 0;
    }
}

void unfreezeScripts(void)
{
    int i;
    for (i = 0; i < slotsTop; i++) {
        if (g.slot[i].status & 0x80) {
            if (!--g.slot[i].freezeCount)
                g.slot[i].status &= 0x7F;
        }
    }
    for (i = 0; i < NUM_SENTENCE; i++)
        if (g.sentence[i].freezeCount > 0)
            g.sentence[i].freezeCount--;
}

void runAllScripts(void)
{
    int i;
    while (slotsTop > 1 && g.slot[slotsTop - 1].status == SS_DEAD)
        slotsTop--;
    for (i = 0; i < slotsTop; i++)
        g.slot[i].didexec = 0;
    g.currentScript = 0xFF;
    for (i = 0; i < slotsTop && !g.halted; i++) {
        if (g.slot[i].cycle == 1 && g.slot[i].status == SS_RUNNING && !g.slot[i].didexec) {
            g.currentScript = (uint8_t)i;
            getScriptBaseAddress();
            resetScriptPointer();
            executeScript();
        }
    }
}

static void runRoomCode(int number, uint32_t offs)
{
    int slot = getScriptSlot();
    ScriptSlot *s = &g.slot[slot];
    s->status = SS_RUNNING;
    s->number = (uint16_t)number;
    s->where = WIO_ROOM;
    s->offs = offs;
    s->freezeResistant = 0;
    s->recursive = 0;
    s->freezeCount = 0;
    s->delayFrameCount = 0;
    s->cycle = 1;
    initializeLocals(slot, 0);
    runScriptNested(slot);
}

void runExitScript(void)
{
    if (VAR(VAR_EXIT_SCRIPT))
        runScript(VAR(VAR_EXIT_SCRIPT), 0, 0, 0);
    if (g.EXCD_offs)
        runRoomCode(SCRIPT_NUM_EXCD, g.EXCD_offs);
    if (VAR(VAR_EXIT_SCRIPT2))
        runScript(VAR(VAR_EXIT_SCRIPT2), 0, 0, 0);
}

void runEntryScript(void)
{
    if (VAR(VAR_ENTRY_SCRIPT))
        runScript(VAR(VAR_ENTRY_SCRIPT), 0, 0, 0);
    if (g.ENCD_offs)
        runRoomCode(SCRIPT_NUM_ENCD, g.ENCD_offs);
    if (VAR(VAR_ENTRY_SCRIPT2))
        runScript(VAR(VAR_ENTRY_SCRIPT2), 0, 0, 0);
}

void killScriptsAndResources(void)
{
    ScriptSlot *ss = g.slot;
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++, ss++) {
        if (ss->where == WIO_ROOM || ss->where == WIO_FLOBJECT || ss->where == WIO_LOCAL) {
            ss->cutsceneOverride = 0;
            ss->status = SS_DEAD;
        }
    }
    nukeLocalObjectNames();
}

void decreaseScriptDelay(int amount)
{
    ScriptSlot *ss = g.slot;
    int i;
    for (i = 0; i < slotsTop; i++, ss++) {
        if (ss->status == SS_PAUSED) {
            ss->delay -= amount;
            if (ss->delay < 0) {
                ss->status = SS_RUNNING;
                ss->delay = 0;
            }
        }
    }
}

int isScriptInUse(int script)
{
    int i;
    for (i = 0; i < NUM_SCRIPT_SLOT; i++)
        if (g.slot[i].number == script)
            return 1;
    return 0;
}

int isScriptRunning(int script)
{
    int i;
    for (i = 0; i < slotsTop; i++) {
        ScriptSlot *ss = &g.slot[i];
        if (ss->number == script && (ss->where == WIO_GLOBAL || ss->where == WIO_LOCAL) && ss->status != SS_DEAD)
            return 1;
    }
    return 0;
}

int isRoomScriptRunning(int script)
{
    int i;
    for (i = 0; i < slotsTop; i++) {
        ScriptSlot *ss = &g.slot[i];
        if (ss->number == script && ss->where == WIO_ROOM && ss->status != SS_DEAD)
            return 1;
    }
    return 0;
}

void doSentence(int verb, int objectA, int objectB)
{
    SentenceTab *st;
    if (g.sentenceNum >= NUM_SENTENCE)
        plat_error("doSentence: too many sentences");
    st = &g.sentence[g.sentenceNum++];
    st->verb = (uint8_t)verb;
    st->objectA = (uint16_t)objectA;
    st->objectB = (uint16_t)objectB;
    st->preposition = (objectB != 0);
    st->freezeCount = 0;
}

void checkAndRunSentenceScript(void)
{
    int32_t localParamList[NUM_SCRIPT_LOCAL];
    int i, sentenceScript = VAR(VAR_SENTENCE_SCRIPT);
    SentenceTab *st;

    memset(localParamList, 0, sizeof(localParamList));
    if (isScriptInUse(sentenceScript)) {
        for (i = 0; i < slotsTop; i++) {
            ScriptSlot *ss = &g.slot[i];
            if (ss->number == sentenceScript && ss->status != SS_DEAD && ss->freezeCount == 0)
                return;
        }
    }
    if (!g.sentenceNum || g.sentence[g.sentenceNum - 1].freezeCount)
        return;
    g.sentenceNum--;
    st = &g.sentence[g.sentenceNum];
    if (st->preposition && st->objectB == st->objectA)
        return;
    localParamList[0] = st->verb;
    localParamList[1] = st->objectA;
    localParamList[2] = st->objectB;
    g.currentScript = 0xFF;
    if (sentenceScript)
        runScript(sentenceScript, 0, 0, localParamList);
}

void beginCutscene(const int32_t *args)
{
    int scr = g.currentScript;
    g.slot[scr].cutsceneOverride++;
    ++g.cutSceneStackPointer;
    if (g.cutSceneStackPointer >= MAX_CUTSCENE)
        plat_error("Cutscene stack overflow");
    g.cutSceneData[g.cutSceneStackPointer] = (int16_t)args[0];
    g.cutSceneScript[g.cutSceneStackPointer] = 0;
    g.cutScenePtr[g.cutSceneStackPointer] = 0;
    g.cutSceneScriptIndex = (uint8_t)scr;
    if (VAR(VAR_CUTSCENE_START_SCRIPT))
        runScript(VAR(VAR_CUTSCENE_START_SCRIPT), 0, 0, args);
    g.cutSceneScriptIndex = 0xFF;
}

/* abortCutscene (script.cpp): the cutscene's override point, if it set one, runs now */
void abortCutscene(void)
{
    const int idx = g.cutSceneStackPointer;
    uint32_t offs = g.cutScenePtr[idx];
    if (offs) {
        ScriptSlot *ss = &g.slot[g.cutSceneScript[idx]];
        slot_live(g.cutSceneScript[idx]);
        ss->offs = offs;
        ss->status = SS_RUNNING;
        ss->freezeCount = 0;
        if (ss->cutsceneOverride > 0)
            ss->cutsceneOverride--;
        VAR(VAR_OVERRIDE) = 1;
        g.cutScenePtr[idx] = 0;
    }
}

void endCutscene(void)
{
    ScriptSlot *ss = &g.slot[g.currentScript];
    int32_t args[NUM_SCRIPT_LOCAL];

    if (ss->cutsceneOverride > 0)
        ss->cutsceneOverride--;
    memset(args, 0, sizeof(args));
    args[0] = g.cutSceneData[g.cutSceneStackPointer];
    VAR(VAR_OVERRIDE) = 0;
    if (g.cutScenePtr[g.cutSceneStackPointer] && ss->cutsceneOverride > 0)
        ss->cutsceneOverride--;
    g.cutSceneScript[g.cutSceneStackPointer] = 0;
    g.cutScenePtr[g.cutSceneStackPointer] = 0;
    if (g.cutSceneStackPointer == 0)
        plat_error("Cutscene stack underflow");
    g.cutSceneStackPointer--;
    if (VAR(VAR_CUTSCENE_END_SCRIPT))
        runScript(VAR(VAR_CUTSCENE_END_SCRIPT), 0, 0, args);
}

void beginOverride(void)
{
    int idx = g.cutSceneStackPointer;
    g.cutScenePtr[idx] = (uint32_t)(g.scriptPointer - g.scriptOrgPointer);
    g.cutSceneScript[idx] = g.currentScript;
    fetchScriptByte();
    fetchScriptWord();
}

void endOverride(void)
{
    int idx = g.cutSceneStackPointer;
    g.cutScenePtr[idx] = 0;
    g.cutSceneScript[idx] = 0;
    VAR(VAR_OVERRIDE) = 0;
}

uint8_t fetchScriptByte(void)
{
    return *g.scriptPointer++;
}

unsigned fetchScriptWord(void)
{
    unsigned a = rd16(g.scriptPointer);
    g.scriptPointer += 2;
    return a;
}

int fetchScriptWordSigned(void)
{
    return (int16_t)fetchScriptWord();
}

int readVar(unsigned var)
{
    if ((var & 0x2000) && g.game->version <= 5) {   /* ScummVM script.cpp: v5 and older */
        int a = (int)fetchScriptWord();
        if (a & 0x2000)
            var += readVar(a & ~0x2000);
        else
            var += a & 0xFFF;
        var &= ~0x2000u;
    }
    if (!(var & 0xF000)) {
        if (var >= NUM_VARIABLES) { plat_error("readVar: variable out of range"); return 0; }
        return g.vars[var];
    }
    if (var & 0x8000) {
        var &= 0x7FFF;
        if (var >= NUM_BITVARIABLES) { plat_error("readVar: bit variable out of range"); return 0; }
        return (g.bitVars[var >> 3] & (1 << (var & 7))) ? 1 : 0;
    }
    if (var & 0x4000) {
        var &= 0xFFF;
        if (var > 20) { plat_error("readVar: local variable out of range"); return 0; }
        return g.localvar[g.currentScript][var];
    }
    plat_error("Illegal varbits (r)");
    return -1;
}

void writeVar(unsigned var, int value)
{
    if (g.trace) {                               /* ScummVM's DEBUG_VARS line */
        sprintf(tbuf, "writeVar(%d, %d)", (int)var, value);
        plat_trace(tbuf);
    }
    if (!(var & 0xF000)) {
        if (var >= NUM_VARIABLES) { plat_error("writeVar: variable out of range"); return; }
        g.vars[var] = value;
        return;
    }
    if (var & 0x8000) {
        var &= 0x7FFF;
        if (var >= NUM_BITVARIABLES) { plat_error("writeVar: bit variable out of range"); return; }
        if (value)
            g.bitVars[var >> 3] |= (uint8_t)(1 << (var & 7));
        else
            g.bitVars[var >> 3] &= (uint8_t)~(1 << (var & 7));
        return;
    }
    if (var & 0x4000) {
        var &= 0xFFF;
        if (var > 20) { plat_error("writeVar: local variable out of range"); return; }
        g.localvar[g.currentScript][var] = value;
        return;
    }
    plat_error("Illegal varbits (w)");
}

#define VM_STACK_SIZE ((int)(sizeof(g.vmStack) / sizeof(g.vmStack[0])))

void push(int a)
{
    if (g.stackPos < 0 || g.stackPos >= VM_STACK_SIZE) {
        plat_error("push: stack overflow");     /* ScummVM's assert */
        return;
    }
    g.vmStack[g.stackPos++] = a;
}

int pop(void)
{
    if (g.stackPos < 1 || g.stackPos > VM_STACK_SIZE) {
        plat_error("pop: no items on stack");   /* ScummVM: error("No items on stack to pop()") */
        return 0;
    }
    return g.vmStack[--g.stackPos];
}

/* resStrLen: the length of a SCUMM string, whose escape codes (0xFF + code + 2 bytes,
 * except codes 1, 2, 3 and 8) may contain zero bytes. */
int resStrLen(const uint8_t *src)
{
    int num = 0;
    uint8_t chr;
    if (!src)
        src = g.scriptPointer;
    while ((chr = *src++) != 0) {
        num++;
        if (chr == 0xFF) {
            chr = *src++;
            num++;
            if (chr != 1 && chr != 2 && chr != 3 && chr != 8) {
                src += 2;
                num += 2;
            }
        }
    }
    return num;
}

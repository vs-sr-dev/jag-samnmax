/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * imuse.c - ScummVM's IMuseInternal (engines/scumm/imuse/imuse.cpp), its instruments
 * (instrument.cpp: the program and AdLib kinds) and the SCUMM sysex handler
 * (sysex_scumm.cpp), in C.  See imuse.h for the modules and what the port leaves out.
 *
 * One configuration: music_driver=adlib.  The AdLib driver (adlib.c) is _midi_adlib, there
 * is no native driver, and the sound resource iMUSE reads is the ADL chunk readSoundResource
 * picks for the AdLib (sound.c, sound_resource).  The game-specific workarounds of
 * startSound_internal (Monkey Island 2, Sam & Max) wait for those games.
 *
 * The mutex: ScummVM's public methods take _mutex (the mixer's), the timer callback runs
 * under it too.  Here the public functions take plat_ad_lock, the internal ones do not.
 *
 * With IMUSE_TRACE (the PC build) and imuse_trace set, the public calls print the oracle's
 * lines ("IMUSE cb start N = r", ...; tools/scummvm_oracle.patch prints the same in ScummVM).
 */
#include "imuse.h"
#include <string.h>
#ifdef IMUSE_TRACE
#include <stdio.h>
int imuse_trace;
#define TRACE(...) do { if (imuse_trace) { char b_[160]; snprintf(b_, sizeof(b_), __VA_ARGS__); plat_trace(b_); } } while (0)
#else
#define TRACE(...) do { } while (0)
#endif

IMuseInternal g_imuse;
uint32_t g_imuse_cb;

#define ARRAYSIZE(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define TAG(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

static int32_t doCommand_internal(int numargs, const int *args);
static int32_t doCommand_internal8(int a, int b, int c, int d, int e, int f, int g, int h);
static int startSound_internal(int sound, int offset);
static int getSoundStatus_internal(int sound, int ignoreFadeouts);
static int stopAllSounds_internal(void);
static int clear_queue(void);
static void update_volumes(void);
static Player *findActivePlayer(int id);
static int32_t ImSetTrigger(int sound, int id, int a, int b, int c, int d, int e, int f, int g, int h);
static int32_t ImClearTrigger(int sound, int id);
static void addDeferredCommand(int time, int a, int b, int c, int d, int e, int f);

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t rd_be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

/* ==== Instrument (instrument.cpp) ========================================================== */

void instrument_clear(Instrument *ins)
{
    ins->_type = itNone;
    memset(&ins->u, 0, sizeof(ins->u));
}

/* Instrument::program: Instrument_Program's constructor keeps 255 for an invalid program */
void instrument_program(Instrument *ins, uint8_t prog, uint8_t bank, int mt32SoundType)
{
    instrument_clear(ins);
    if (prog > 127)
        return;
    ins->_type = itProgram;
    ins->u.prog._program = prog;
    ins->u.prog._bank = bank;
    ins->u.prog._soundTypeMT32 = (uint8_t)(mt32SoundType != 0);
    ins->u.prog._nativeMT32Device = ins->_nativeMT32Device;
}

void instrument_adlib(Instrument *ins, const uint8_t *instrument)
{
    instrument_clear(ins);
    if (!instrument)
        return;
    ins->_type = itAdLib;
    memcpy(ins->u.adlib, instrument, ADLIB_INSTRUMENT_SIZE);
}

/* Instrument::copy_to -> InstrumentInternal::copy_to (or dest->clear() without one) */
void instrument_copy_to(const Instrument *ins, Instrument *dest)
{
    switch (ins->_type) {
    case itProgram:
        instrument_program(dest, ins->u.prog._program, ins->u.prog._bank,
                           ins->u.prog._soundTypeMT32);
        break;
    case itAdLib:
        instrument_adlib(dest, ins->u.adlib);
        break;
    default:
        instrument_clear(dest);
        break;
    }
}

/* Instrument::isValid -> is_valid */
int instrument_isValid(const Instrument *ins)
{
    switch (ins->_type) {
    case itProgram: {
        uint8_t prog = ins->u.prog._program;
        return (prog < 128) &&
               ((ins->u.prog._nativeMT32Device == ins->u.prog._soundTypeMT32) ||
                (ins->u.prog._nativeMT32Device ? (mididrv_gmToMt32[prog] < 128)
                                               : (mididrv_mt32ToGm[prog] < 128)));
    }
    case itAdLib:
        return 1;
    default:
        return 0;
    }
}

/* Instrument::send -> Instrument_Program::send / Instrument_AdLib::send */
void instrument_send(const Instrument *ins, AdlPart *mc)
{
    if (ins->_type == itProgram) {
        uint8_t program = ins->u.prog._program;
        uint8_t bank = ins->u.prog._bank;
        if (program > 127)
            return;
        if (!ins->u.prog._nativeMT32Device && ins->u.prog._soundTypeMT32)
            program = mididrv_mt32ToGm[program];
        if (bank)
            adl_bankSelect(mc, bank);
        if (program < 128)
            adl_programChange(mc, program);
        if (bank)
            adl_bankSelect(mc, 0);
    } else if (ins->_type == itAdLib) {
        adl_sysEx_customInstrument(mc, TAG('A', 'D', 'L', ' '), ins->u.adlib,
                                   ADLIB_INSTRUMENT_SIZE);
    }
}

/* Instrument::saveLoadWithSerializer: the type, then the kind's bytes */
void instrument_saveLoad(Ser *s, Instrument *ins)
{
    SER(s, ins->_type);
    switch (ins->_type) {
    case itProgram:
        SER(s, ins->u.prog._program);
        SER(s, ins->u.prog._bank);
        SER(s, ins->u.prog._soundTypeMT32);
        SER(s, ins->u.prog._nativeMT32Device);
        break;
    case itAdLib:
        ser_bytes(s, ins->u.adlib, ADLIB_INSTRUMENT_SIZE);
        break;
    default:
        ins->_type = itNone;
        break;
    }
}

/* ==== HookDatas (imuse.cpp) ================================================================ */

int hook_query_param(HookDatas *h, int param, uint8_t chan)
{
    switch (param) {
    case 18: return h->_jump[0];
    case 19: return h->_transpose;
    case 20: return h->_part_onoff[chan];
    case 21: return h->_part_volume[chan];
    case 22: return h->_part_program[chan];
    case 23: return h->_part_transpose[chan];
    default: return -1;
    }
}

int hook_set(HookDatas *h, uint8_t cls, uint8_t value, uint8_t chan)
{
    switch (cls) {
    case 0:
        if (value != h->_jump[0]) {
            h->_jump[1] = h->_jump[0];
            h->_jump[0] = value;
        }
        break;
    case 1:
        h->_transpose = value;
        break;
    case 2:
        if (chan < 16)
            h->_part_onoff[chan] = value;
        else if (chan == 16)
            memset(h->_part_onoff, value, 16);
        break;
    case 3:
        if (chan < 16)
            h->_part_volume[chan] = value;
        else if (chan == 16)
            memset(h->_part_volume, value, 16);
        break;
    case 4:
        if (chan < 16)
            h->_part_program[chan] = value;
        else if (chan == 16)
            memset(h->_part_program, value, 16);
        break;
    case 5:
        if (chan < 16)
            h->_part_transpose[chan] = value;
        else if (chan == 16)
            memset(h->_part_transpose, value, 16);
        break;
    default:
        return -1;
    }
    return 0;
}

/* Player::setHook (inline in imuse_internal.h) */
int player_setHook(Player *p, uint8_t cls, uint8_t value, uint8_t chan)
{
    return hook_set(&p->_hook, cls, value, chan);
}

/* ==== IMuseInternal: the sound resource ===================================================== */

/* IMuseInternal::findStartOfSound (ct 0 = the default kMThd | kFORM) */
const uint8_t *imuse_findStartOfSound(int sound, int ct)
{
    static const uint32_t id[] = {
        TAG('M', 'T', 'h', 'd'), TAG('F', 'O', 'R', 'M'),
        TAG('M', 'D', 'h', 'd'), TAG('M', 'D', 'p', 'g')
    };
    const uint8_t *ptr = sound_resource(sound);
    int32_t size, pos;
    int i, trFlag = (kMThd | kFORM);

    if (!ct)
        ct = trFlag;
    if (!ptr)
        return 0;
    /* old-style headers first, like 'RO' */
    if (ptr[0] == 'R' && ptr[1] == 'O' && ptr[2] != 'L')
        return ct == trFlag ? ptr : 0;
    if (ptr[4] == 'S' && ptr[5] == 'O')
        return ct == trFlag ? ptr + 4 : 0;

    ptr += 8;
    size = 48;           /* arbitrary: the tag is within the first 48 bytes of the resource */
    pos = 0;
    while (pos < size) {
        for (i = 0; i < ARRAYSIZE(id); ++i) {
            if ((ct & (1 << i)) && rd_be32(ptr + pos) == id[i])
                return ptr + pos;
        }
        ++pos;
    }
    return 0;
}

/* IMuseInternal::isMT32 / isMIDI / supportsPercussion: by the chunk's tag */
static int tag_property(int sound, int which)
{
    const uint8_t *ptr = sound_resource(sound);
    uint32_t tag;
    if (!ptr)
        return 0;
    tag = rd_be32(ptr);
    switch (tag) {
    case TAG('A', 'D', 'L', ' '):
    case TAG('A', 'S', 'F', 'X'):
    case TAG('S', 'P', 'K', ' '):
        return 0;
    case TAG('A', 'M', 'I', ' '):
        return which == 1;                    /* MIDI yes, MT-32 no, percussion no */
    case TAG('R', 'O', 'L', ' '):
        return 1;                             /* (the Amiga/Mac exceptions are not ours) */
    case TAG('M', 'A', 'C', ' '):
        return which == 1;
    case TAG('G', 'M', 'D', ' '):
        return which != 0;
    case TAG('M', 'I', 'D', 'I'):
        if (which == 0)
            return ptr[8] == 'H' && ptr[9] == 'S';
        return 1;
    default:
        break;
    }
    if (ptr[0] == 'R' && ptr[1] == 'O')
        return 1;
    if (ptr[4] == 'S' && ptr[5] == 'O')
        return which != 0;
    plat_error("iMUSE: unknown music type");
    return 0;
}

int imuse_isMT32(int sound)             { return tag_property(sound, 0); }
int imuse_isMIDI(int sound)             { return tag_property(sound, 1); }
int imuse_supportsPercussion(int sound) { return tag_property(sound, 2); }

/* IMuseInternal::getBestMidiDriver: a MIDI track goes to the native driver, or through the
 * AdLib one when there is none; everything else to the AdLib driver */
int imuse_getBestMidiDriver(int sound)
{
    if (imuse_isMIDI(sound))
        return g_imuse._midi_native ? 0 : g_imuse._midi_adlib;
    return g_imuse._midi_adlib;
}

int imuse_isNativeMT32(void)
{
    return g_imuse._native_mt32;
}

/* ==== IMuseInternal: players and parts ===================================================== */

static Player *allocate_player(uint8_t priority)
{
    Player *player = g_imuse._players, *best = 0;
    int i;
    uint8_t bestpri = 255;

    for (i = g_imuse._player_limit; i != 0; i--, player++) {
        if (!player->_active)
            return player;
        if (player->_priority < bestpri) {
            best = player;
            bestpri = player->_priority;
        }
    }
    if (bestpri < priority || g_imuse._recycle_players)
        return best;
    return 0;                                  /* "Denying player request" */
}

static void init_players(void)
{
    int i;
    for (i = 0; i < IMUSE_PLAYERS; i++)
        player_clear(&g_imuse._players[i]);
}

static void init_parts(void)
{
    int i;
    for (i = 0; i < IMUSE_PARTS; i++) {
        part_init(&g_imuse._parts[i], g_imuse._native_mt32);
        g_imuse._parts[i]._slot = i;
    }
}

static Player *findActivePlayer(int id)
{
    Player *player = g_imuse._players;
    int i;
    for (i = IMUSE_PLAYERS; i != 0; i--, player++) {
        if (player->_active && player->_id == (uint16_t)id)
            return player;
    }
    return 0;
}

Part *imuse_allocate_part(uint8_t pri)
{
    Part *part, *best = 0;
    int i;

    for (i = IMUSE_PARTS, part = g_imuse._parts; i != 0; i--, part++) {
        if (!part->_player)
            return part;
        if (pri >= part->_pri_eff) {
            pri = part->_pri_eff;
            best = part;
        }
    }
    if (best) {
        part_uninit(best);
        imuse_reallocateMidiChannels();
    }                                          /* else "Denying part request" */
    return best;
}

/* IMuseInternal::allocateChannel: a free channel, or the lowest-priority non-percussion part's
 * (switched off and put in the waiting queue) */
AdlPart *imuse_allocateChannel(uint8_t prio)
{
    AdlPart *mc = adl_allocateChannel();
    Part *part, *best = 0;
    if (mc)
        return mc;
    for (part = g_imuse._parts; part < &g_imuse._parts[IMUSE_PARTS]; ++part) {
        if (!part->_percussion && part->_mc && part->_pri_eff <= prio) {
            prio = part->_pri_eff;
            best = part;
        }
    }
    if (best) {
        part_off(best, 1);
        imuse_suspendPart(best);
        mc = adl_allocateChannel();
    }
    return mc;
}

int imuse_reassignChannelAndResumePart(AdlPart *mc)
{
    while (g_imuse._waitingPartsCount) {
        Part *part = g_imuse._waitingPartsQueue[0];
        int i;
        for (i = 1; i < g_imuse._waitingPartsCount; i++)       /* remove_at(0) */
            g_imuse._waitingPartsQueue[i - 1] = g_imuse._waitingPartsQueue[i];
        g_imuse._waitingPartsCount--;
        if (part->_player) {
            part->_mc = mc;
            part_sendAll(part);
            return 1;
        }
    }
    return 0;
}

static void waiting_insert(int at, Part *part)
{
    int i;
    if (g_imuse._waitingPartsCount >= IMUSE_PARTS) {
        plat_error("iMUSE: the waiting parts queue is full");
        return;
    }
    for (i = g_imuse._waitingPartsCount; i > at; i--)
        g_imuse._waitingPartsQueue[i] = g_imuse._waitingPartsQueue[i - 1];
    g_imuse._waitingPartsQueue[at] = part;
    g_imuse._waitingPartsCount++;
}

/* IMuseInternal::suspendPart: the queue is kept in descending priority, a part goes before the
 * first one whose priority is not higher */
void imuse_suspendPart(Part *part)
{
    int i;
    for (i = 0; i < g_imuse._waitingPartsCount; i++) {
        if (g_imuse._waitingPartsQueue[i]->_pri_eff > part->_pri_eff)
            continue;
        waiting_insert(i, part);
        return;
    }
    waiting_insert(g_imuse._waitingPartsCount, part);
}

void imuse_removeSuspendedPart(Part *part)
{
    int i;
    for (i = 0; i < g_imuse._waitingPartsCount; i++) {
        if (g_imuse._waitingPartsQueue[i] != part)
            continue;
        for (; i + 1 < g_imuse._waitingPartsCount; i++)
            g_imuse._waitingPartsQueue[i] = g_imuse._waitingPartsQueue[i + 1];
        g_imuse._waitingPartsCount--;
        return;
    }
}

/* IMuseInternal::reallocateMidiChannels (dynamic allocation: not FOA's, nor MI2's) */
void imuse_reallocateMidiChannels(void)
{
    Part *part, *hipart, *lopart;
    int i;
    uint8_t hipri, lopri;

    if (!g_imuse._dynamicChanAllocation)
        return;
    for (;;) {
        hipri = 0;
        hipart = 0;
        for (i = 32, part = g_imuse._parts; i; i--, part++) {
            if (part->_player && part->_player->_midi && !part->_percussion && part->_on &&
                !part->_mc && part->_pri_eff >= hipri) {
                hipri = part->_pri_eff;
                hipart = part;
            }
        }
        if (!hipart)
            return;
        if ((hipart->_mc = adl_allocateChannel()) == 0) {
            lopri = 255;
            lopart = 0;
            for (i = 32, part = g_imuse._parts; i; i--, part++) {
                if (part->_mc && part->_pri_eff <= lopri) {
                    lopri = part->_pri_eff;
                    lopart = part;
                }
            }
            if (lopart == 0 || lopri >= hipri)
                return;
            part_off(lopart, 1);
            if ((hipart->_mc = adl_allocateChannel()) == 0)
                return;
        }
        part_sendAll(hipart);
    }
}

void imuse_setGlobalInstrument(uint8_t slot, const uint8_t *data)
{
    if (slot < 32)
        instrument_adlib(&g_imuse._global_instruments[slot], data);   /* (PC speaker: pcspk) */
}

void imuse_copyGlobalInstrument(uint8_t slot, Instrument *dest)
{
    static const uint8_t defaultInstr[30] = { 0 };
    if (slot >= 32)
        return;
    if (instrument_isValid(&g_imuse._global_instruments[slot]))
        instrument_copy_to(&g_imuse._global_instruments[slot], dest);
    else                    /* "Trying to use non-existent global AdLib instrument %d" */
        instrument_adlib(dest, defaultInstr);
}

/* ==== IMuseInternal: volumes ================================================================ */

int imuse_get_channel_volume(unsigned a)
{
    if (a < 8)
        return g_imuse._channel_volume_eff[a];
    return (g_imuse._master_volume * g_imuse._music_volume_eff / 255) / 2;
}

/* musicVolumeReduction's last inputs, master << 8 | effective; MVR_STALE after any other write
 * of the channels' effective volumes (they may use another rounding: set_channel_volume) */
#define MVR_STALE 0xFFFFFFFFu
static uint32_t mvrKey = MVR_STALE;

static void update_volumes(void)
{
    Player *player;
    int i;
    for (i = IMUSE_PLAYERS, player = g_imuse._players; i != 0; i--, player++) {
        if (player->_active)
            player_setVolume(player, player->_volume);
    }
}

static int setImuseMasterVolume(unsigned vol)
{
    unsigned i;
    if (vol > 255)
        vol = 255;
    if (g_imuse._master_volume == vol)
        return 0;
    g_imuse._master_volume = (uint8_t)vol;
    vol = g_imuse._master_volume * g_imuse._music_volume_eff / 255;
    for (i = 0; i < 8; i++)
        g_imuse._channel_volume_eff[i] = (uint16_t)(g_imuse._channel_volume[i] * vol / 255);
    mvrKey = MVR_STALE;
    if (!g_imuse._paused)
        update_volumes();
    return 0;
}

static int set_channel_volume(unsigned chan, unsigned vol)
{
    if (chan >= 8 || vol > 127)
        return -1;
    g_imuse._channel_volume[chan] = (uint16_t)vol;
    g_imuse._channel_volume_eff[chan] =
        (uint16_t)(g_imuse._master_volume * g_imuse._music_volume_eff * vol / 255 / 255);
    mvrKey = MVR_STALE;
    update_volumes();
    return 0;
}

static int get_volchan_entry(unsigned a)
{
    if (a < 8)
        return g_imuse._volchan_table[a];
    return -1;
}

static int set_volchan_entry(unsigned a, unsigned b)
{
    if (a >= 8)
        return -1;
    g_imuse._volchan_table[a] = (uint16_t)b;
    return 0;
}

static int set_volchan(int sound, int volchan)
{
    int r, i, num;
    Player *player, *best, *sameid;

    r = get_volchan_entry((unsigned)volchan);
    if (r == -1)
        return -1;
    if (r >= 8) {
        player = findActivePlayer(sound);
        if (player && player->_vol_chan != (uint16_t)volchan) {
            player->_vol_chan = (unsigned)volchan;
            player_setVolume(player, player->_volume);
            return 0;
        }
        return -1;
    }
    best = 0;
    num = 0;
    sameid = 0;
    for (i = IMUSE_PLAYERS, player = g_imuse._players; i != 0; i--, player++) {
        if (player->_active) {
            if (player->_vol_chan == (uint16_t)volchan) {
                num++;
                if (!best || player->_priority <= best->_priority)
                    best = player;
            } else if (player->_id == (uint16_t)sound) {
                sameid = player;
            }
        }
    }
    if (sameid == 0)
        return -1;
    if (best != 0 && num >= r)
        player_clear(best);
    sameid->_vol_chan = (unsigned)volchan;
    player_setVolume(sameid, sameid->_volume);
    return 0;
}

/* ==== IMuseInternal: the command queue, the markers ======================================== */

#define CMDQ ARRAYSIZE(g_imuse._cmd_queue)

static void init_queue(void)
{
    g_imuse._queue_adding = 0;
    g_imuse._queue_pos = 0;
    g_imuse._queue_end = 0;
    g_imuse._trigger_count = 0;
}

static int clear_queue(void)
{
    g_imuse._queue_adding = 0;
    g_imuse._queue_cleared = 1;
    g_imuse._queue_pos = 0;
    g_imuse._queue_end = 0;
    g_imuse._trigger_count = 0;
    return 0;
}

static int enqueue_command(int a, int b, int c, int d, int e, int f, int g)
{
    uint16_t *p;
    unsigned i = g_imuse._queue_pos;

    if (i == g_imuse._queue_end)
        return -1;
    if (a == -1) {
        g_imuse._queue_adding = 0;
        g_imuse._trigger_count++;
        return 0;
    }
    p = g_imuse._cmd_queue[g_imuse._queue_pos].array;
    p[0] = COMMAND_ID;
    p[1] = (uint16_t)a;
    p[2] = (uint16_t)b;
    p[3] = (uint16_t)c;
    p[4] = (uint16_t)d;
    p[5] = (uint16_t)e;
    p[6] = (uint16_t)f;
    p[7] = (uint16_t)g;
    i = (i + 1) % CMDQ;
    if (g_imuse._queue_end != i) {
        g_imuse._queue_pos = i;
        return 0;
    }
    g_imuse._queue_pos = (i - 1) % CMDQ;
    return -1;
}

static int enqueue_trigger(int sound, int marker)
{
    uint16_t *p;
    unsigned pos = g_imuse._queue_pos;

    p = g_imuse._cmd_queue[pos].array;
    p[0] = TRIGGER_ID;
    p[1] = (uint16_t)sound;
    p[2] = (uint16_t)marker;
    pos = (pos + 1) % CMDQ;
    if (g_imuse._queue_end == pos) {
        g_imuse._queue_pos = (pos - 1) % CMDQ;
        return -1;
    }
    g_imuse._queue_pos = pos;
    g_imuse._queue_adding = 1;
    g_imuse._queue_sound = (unsigned)sound;
    g_imuse._queue_marker = (uint8_t)marker;
    return 0;
}

static int query_queue(int param)
{
    switch (param) {
    case 0:                                    /* the trigger count */
        return g_imuse._trigger_count;
    case 1:                                    /* the trigger type */
        if (g_imuse._queue_end == g_imuse._queue_pos)
            return -1;
        return g_imuse._cmd_queue[g_imuse._queue_end].array[1];
    case 2:                                    /* the trigger sound */
        if (g_imuse._queue_end == g_imuse._queue_pos)
            return 0xFF;
        return g_imuse._cmd_queue[g_imuse._queue_end].array[2];
    default:
        return -1;
    }
}

static int get_queue_sound_status(int sound)
{
    const uint16_t *a;
    int i, j;

    j = (int)g_imuse._queue_pos;
    i = (int)g_imuse._queue_end;
    while (i != j) {
        a = g_imuse._cmd_queue[i].array;
        if (a[0] == COMMAND_ID && a[1] == 8 && a[2] == (uint16_t)sound)
            return 2;
        i = (i + 1) % CMDQ;
    }
    for (i = 0; i < ARRAYSIZE(g_imuse._deferredCommands); ++i) {
        if (g_imuse._deferredCommands[i].time_left && g_imuse._deferredCommands[i].a == 8 &&
            g_imuse._deferredCommands[i].b == sound)
            return 2;
    }
    return 0;
}

/* IMuseInternal::handle_marker: a marker of the sound at the head of the queue runs the
 * commands queued after its trigger */
void imuse_handle_marker(unsigned id, uint8_t data)
{
    uint16_t *p;

    if ((g_imuse._queue_end == g_imuse._queue_pos) ||
        (g_imuse._queue_adding && g_imuse._queue_sound == id && data == g_imuse._queue_marker))
        return;
    p = g_imuse._cmd_queue[g_imuse._queue_end].array;
    if (p[0] != TRIGGER_ID || id != p[1] || data != p[2])
        return;
    g_imuse._trigger_count--;
    g_imuse._queue_cleared = 0;
    g_imuse._queue_end = (g_imuse._queue_end + 1) % CMDQ;
    while (g_imuse._queue_end != g_imuse._queue_pos &&
           g_imuse._cmd_queue[g_imuse._queue_end].array[0] == COMMAND_ID &&
           !g_imuse._queue_cleared) {
        p = g_imuse._cmd_queue[g_imuse._queue_end].array;
        doCommand_internal8(p[1], p[2], p[3], p[4], p[5], p[6], p[7], 0);
        g_imuse._queue_end = (g_imuse._queue_end + 1) % CMDQ;
    }
}

/* ==== IMuseInternal: Sam & Max's triggers, the deferred commands ============================ */

static int32_t ImSetTrigger(int sound, int id, int a, int b, int c, int d, int e, int f, int g, int h)
{
    uint16_t oldest_trigger = 0;
    ImTrigger *oldest_ptr = 0;
    ImTrigger *trig = g_imuse._snm_triggers;
    int i;

    for (i = ARRAYSIZE(g_imuse._snm_triggers); i; --i, ++trig) {
        uint16_t diff;
        if (!trig->id)
            break;
        if (trig->id == id && trig->sound == sound && trig->command[0] == a)
            break;
        diff = (uint16_t)(g_imuse._snm_trigger_index - trig->expire);  /* wraps on purpose */
        if (!oldest_ptr || oldest_trigger < diff) {
            oldest_ptr = trig;
            oldest_trigger = diff;
        }
    }
    if (!i) {
        if (!oldest_ptr)
            return -1;
        trig = oldest_ptr;
    }
    trig->id = (uint8_t)id;
    trig->sound = sound;
    trig->expire = (uint16_t)(++g_imuse._snm_trigger_index & 0xFFFF);
    trig->command[0] = a;
    trig->command[1] = b;
    trig->command[2] = c;
    trig->command[3] = d;
    trig->command[4] = e;
    trig->command[5] = f;
    trig->command[6] = g;
    trig->command[7] = h;
    if (trig->command[0] == 8 && getSoundStatus_internal(trig->command[1], 1) &&
        getSoundStatus_internal(sound, 1))
        imuse_stopSound_internal(trig->command[1]);
    return 0;
}

static int32_t ImClearTrigger(int sound, int id)
{
    int count = 0, i;
    ImTrigger *trig = g_imuse._snm_triggers;
    for (i = ARRAYSIZE(g_imuse._snm_triggers); i; --i, ++trig) {
        if ((sound == -1 || trig->sound == sound) && trig->id && (id == -1 || trig->id == id)) {
            trig->sound = trig->id = 0;
            ++count;
        }
    }
    return (count > 0) ? 0 : -1;
}

int32_t imuse_ImFireAllTriggers(int sound)
{
    int count = 0, i;
    if (!sound)
        return 0;
    for (i = 0; i < ARRAYSIZE(g_imuse._snm_triggers); ++i) {
        if (g_imuse._snm_triggers[i].sound == sound) {
            g_imuse._snm_triggers[i].sound = g_imuse._snm_triggers[i].id = 0;
            doCommand_internal(8, g_imuse._snm_triggers[i].command);
            ++count;
        }
    }
    return (count > 0) ? 0 : -1;
}

/* (the port's: out of line, so that its argument array does not put imuse_on_timer's loop
 * on the stack frame; and nothing to do, the usual case, seen at once: the profiler found
 * the two loops a tenth of iMUSE's tick on the 68000) */
static void __attribute__((noinline)) handleDeferredCommands(void)
{
    uint32_t advance = ADL_BASE_TEMPO;
    DeferredCommand *ptr = &g_imuse._deferredCommands[0];
    int i;
    if (!(ptr[0].time_left | ptr[1].time_left | ptr[2].time_left | ptr[3].time_left))
        return;
    for (i = ARRAYSIZE(g_imuse._deferredCommands); i; --i, ++ptr) {
        if (!ptr->time_left)
            continue;
        if (ptr->time_left <= advance) {
            doCommand_internal8(ptr->a, ptr->b, ptr->c, ptr->d, ptr->e, ptr->f, 0, 0);
            ptr->time_left = advance;
        }
        ptr->time_left -= advance;
    }
}

/* "time" in hundredths of a second, kept in microseconds */
static void addDeferredCommand(int time, int a, int b, int c, int d, int e, int f)
{
    DeferredCommand *ptr = &g_imuse._deferredCommands[0];
    int i;
    for (i = ARRAYSIZE(g_imuse._deferredCommands); i; --i, ++ptr) {
        if (!ptr->time_left)
            break;
    }
    if (i) {
        ptr->time_left = (uint32_t)(time * 10000);
        ptr->a = a;
        ptr->b = b;
        ptr->c = c;
        ptr->d = d;
        ptr->e = e;
        ptr->f = f;
    }
}

/* ==== IMuseInternal: start, stop, status, doCommand ========================================= */

static int startSound_internal(int sound, int offset)
{
    int i;
    const uint8_t *ptr;
    Player *player;
    ImTrigger *trigger = g_imuse._snm_triggers;

    /* a sound set to start on an ImTrigger of a playing sound does not start now */
    for (i = ARRAYSIZE(g_imuse._snm_triggers); i; --i, ++trigger) {
        if (trigger->sound && trigger->id && trigger->command[0] == 8 &&
            trigger->command[1] == sound && getSoundStatus_internal(trigger->sound, 1))
            return 0;
    }
    ptr = imuse_findStartOfSound(sound, 0);
    if (!ptr)
        return 0;                              /* "Couldn't find sound" */
    if (!imuse_getBestMidiDriver(sound))
        return 0;
    /* the requested sound already playing starts over from scratch */
    player = findActivePlayer(sound);
    if (!player) {
        ptr = imuse_findStartOfSound(sound, kMDhd);
        player = allocate_player(ptr ? (rd_be32(&ptr[4]) && ptr[10] ? ptr[10] : 128) : 128);
    }
    if (!player)
        return 0;
    /* Sam & Max: Rex or Wally (82) while tune 81 plays drops 81's trigger (ScummVM's
     * workaround, without an enhancement flag: kept, as the oracle) */
    if (g_imuse._game_id == GID_SAMNMAX && sound == 82 && getSoundStatus_internal(81, 0))
        ImClearTrigger(81, 1);
    /* (Monkey Island 2's workaround: with that game) */
    player_clear(player);
    player_setOffsetNote(player, offset);
    return player_startSound(player, sound);
}

int imuse_stopSound_internal(int sound)
{
    int r = -1;
    Player *player = findActivePlayer(sound);
    if (player) {
        player_clear(player);
        r = 0;
    }
    return r;
}

static int stopAllSounds_internal(void)
{
    Player *player = g_imuse._players;
    int i;
    clear_queue();
    for (i = IMUSE_PLAYERS; i; i--, player++) {
        if (player->_active)
            player_clear(player);
    }
    return 0;
}

/* the fade-out exception is Monkey Island 2's workaround only: elsewhere ignoreFadeouts is off */
static int getSoundStatus_internal(int sound, int ignoreFadeouts)
{
    const Player *player = g_imuse._players;
    int i;
    ignoreFadeouts = 0;                        /* _game_id != GID_MONKEY2 */
    for (i = IMUSE_PLAYERS; i; i--, player++) {
        if (player->_active && (!ignoreFadeouts || !player_isFadingOut(player))) {
            if (sound == -1)
                return player->_id;
            else if (player->_id == (uint16_t)sound)
                return 1;
        }
    }
    return (sound == -1) ? 0 : get_queue_sound_status(sound);
}

static int32_t doCommand_internal8(int a, int b, int c, int d, int e, int f, int g, int h)
{
    int args[8];
    args[0] = a; args[1] = b; args[2] = c; args[3] = d;
    args[4] = e; args[5] = f; args[6] = g; args[7] = h;
    return doCommand_internal(8, args);
}

/* IMuseInternal::doCommand_internal(numargs, a[]): the arguments past numargs read as 0, as
 * the callers' arrays are zero-filled (processSoundQueues' data[16]) */
static int32_t doCommand_internal(int numargs, const int *args)
{
    int a[16];
    int i;
    uint8_t cmd, param;
    Player *player = 0;

    if (numargs < 1)
        return -1;
    for (i = 0; i < 16; i++)
        a[i] = i < numargs ? args[i] : 0;
    cmd = (uint8_t)(a[0] & 0xFF);
    param = (uint8_t)(a[0] >> 8);
    if (!g_imuse._initialized && (cmd || param))
        return -1;

    if (param == 0) {
        switch (cmd) {
        case 6:
            if (a[1] > 127)
                return -1;
            return setImuseMasterVolume((unsigned)((a[1] << 1) | (a[1] ? 0 : 1)));
        case 7:
            return g_imuse._master_volume / 2;
        case 8:
            return startSound_internal(a[1], 0) ? 0 : -1;
        case 9:
            return imuse_stopSound_internal(a[1]);
        case 10:
            return stopAllSounds_internal();
        case 11:
            return stopAllSounds_internal();
        case 12:                               /* Sam & Max: player-scope commands */
            player = findActivePlayer(a[1]);
            if (player == 0)
                return -1;
            if (a[3] == 6)
                return player_setVolume(player, (uint8_t)a[4]);
            plat_error("iMUSE doCommand(12): unsupported sub-command");
            return -1;
        case 13:
            return getSoundStatus_internal(a[1], 1);
        case 14:                               /* Sam & Max: parameter fade */
            player = findActivePlayer(a[1]);
            if (player)
                return player_addParameterFader(player, a[3], a[4], a[5]);
            return -1;
        case 15:                               /* Sam & Max: hook for a "maybe" jump */
            player = findActivePlayer(a[1]);
            if (player) {
                player_setHook(player, 0, (uint8_t)a[3], 0);
                return 0;
            }
            return -1;
        case 16:
            return set_volchan(a[1], a[2]);
        case 17:
            if (g_imuse._game_id != GID_SAMNMAX)
                return set_channel_volume((unsigned)a[1], (unsigned)a[2]);
            if (a[4]) {                        /* the arguments past numargs read as 0 */
                int b[16], i;
                for (i = 0; i < 16; i++)
                    b[i] = i < numargs ? a[i] : 0;
                return ImSetTrigger(b[1], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11]);
            }
            return ImClearTrigger(a[1], a[3]);
        case 18:
            if (g_imuse._game_id != GID_SAMNMAX)
                return set_volchan_entry((unsigned)a[1], (unsigned)a[2]);
            {   /* Sam & Max: ImCheckTrigger, the triggers of that sound (and id, -1 any) */
                int i, n = 0;
                for (i = 0; i < (int)ARRAYSIZE(g_imuse._snm_triggers); ++i)
                    if (g_imuse._snm_triggers[i].sound == a[1] && g_imuse._snm_triggers[i].id &&
                        (a[3] == -1 || g_imuse._snm_triggers[i].id == a[3]))
                        ++n;
                return n;
            }
        case 19:
            return ImClearTrigger(a[1], a[3]);
        case 20:
            addDeferredCommand(a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
            return 0;
        case 2:
        case 3:
            return 0;
        default:
            plat_error("iMUSE doCommand: unsupported command");
            return -1;
        }
    } else if (param == 1) {
        Part *part = 0;
        if ((1 << cmd) & 0x783FFF) {
            player = findActivePlayer(a[1]);
            if (!player)
                return -1;
            if (g_imuse._newSystem && cmd == 5) {
                if (a[3] >= 0 && a[3] <= 15)
                    part = player_getPart(player, (uint8_t)a[3]);
                if (!part)
                    return -1;
            } else if ((1 << cmd) & (1 << 11 | 1 << 22)) {
                if (a[2] < 0 || a[2] > 15)
                    plat_error("iMUSE doCommand: part out of range");
                part = player_getPart(player, (uint8_t)a[2]);
                if (!part)
                    return -1;
            }
        }
        switch (cmd) {
        case 0:
            if (g_imuse._game_id == GID_SAMNMAX) {   /* the measure, or the beat */
                if (a[3] == 1)
                    return (int)((player_getBeatIndex(player) - 1) >> 2) + 1;
                if (a[3] == 2)
                    return (int)player_getBeatIndex(player);
                return -1;
            }
            return player_getParam(player, a[2], (uint8_t)a[3]);
        case 1:
            if (g_imuse._game_id == GID_SAMNMAX)     /* Sam & Max: a jump */
                player_jump(player, (unsigned)(a[3] - 1), (unsigned)((a[4] - 1) * 4 + a[5]),
                            (unsigned)(a[6] + ((a[7] * TICKS_PER_BEAT) >> 2)));
            else
                player_setPriority(player, a[2]);
            return 0;
        case 2:
            return player_setVolume(player, (uint8_t)a[2]);
        case 3:
            if (g_imuse._newSystem)
                player_setSpeed(player, (uint8_t)a[3]);
            else
                player_setPan(player, a[2]);
            return 0;
        case 4:
            return player_setTranspose(player, (uint8_t)a[2], a[3]);
        case 5:
            if (g_imuse._newSystem)
                part_volControlSensitivity(part, (uint8_t)a[4]);
            else
                player_setDetune(player, a[2]);
            return 0;
        case 6:
            player_setSpeed(player, (uint8_t)a[2]);   /* (Monkey Island 2's sound 183: with it) */
            return 0;
        case 7:
            return player_jump(player, (unsigned)a[2], (unsigned)a[3], (unsigned)a[4]) ? 0 : -1;
        case 8:
            return player_scan(player, (unsigned)a[2], (unsigned)a[3], (unsigned)a[4]);
        case 9:
            return player_setLoop(player, (unsigned)a[2], (unsigned)a[3], (unsigned)a[4],
                                  (unsigned)a[5], (unsigned)a[6]) ? 0 : -1;
        case 10:
            player_clearLoop(player);
            return 0;
        case 11:
            part_set_onoff(part, a[3] != 0);
            return 0;
        case 12:
            return player_setHook(player, (uint8_t)a[2], (uint8_t)a[3], (uint8_t)a[4]);
        case 13:
            return player_addParameterFader(player, pfVolume, a[2], a[3]);
        case 14:
            return enqueue_trigger(a[1], a[2]);
        case 15:
            return enqueue_command(a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
        case 16:
            return clear_queue();
        case 19:
            return player_getParam(player, a[2], (uint8_t)a[3]);
        case 20:
            return player_setHook(player, (uint8_t)a[2], (uint8_t)a[3], (uint8_t)a[4]);
        case 21:
            return -1;
        case 22:
            part_volume(part, (uint8_t)a[3]);
            return 0;
        case 23:
            return query_queue(a[1]);
        case 24:
            return 0;
        default:
            plat_error("iMUSE doCommand: unsupported command");
            return -1;
        }
    }
    return -1;
}

/* ==== the SCUMM sysex handler (sysex_scumm.cpp) ============================================= */

void sysexHandler_Scumm(Player *player, const uint8_t *msg, uint16_t len)
{
    Part *part;
    uint8_t a;
    uint8_t buf[128];
    const uint8_t *p = msg;
    uint8_t code;

    switch (code = *p++) {
    case 0:     /* allocate a new part: channel, on/reverb, priority, volume, pan, percussion
                   and transpose, detune, pitchbend factor, program */
        part = player_getPart(player, p[0] & 0x0F);
        player_decode_sysex_bytes(p + 1, buf + 1, len - 1);
        if (part) {
            part_set_onoff(part, buf[1] & 0x01);
            part_effectLevel(part, (buf[1] & 0x02) ? 127 : 0);
            part_set_pri(part, (int8_t)buf[2]);
            part_volume(part, buf[3]);
            part_set_pan(part, (int8_t)buf[4]);
            part->_percussion = player->_supportsPercussion ? ((buf[5] & 0x80) > 0) : 0;
            /* MI2 and INDY4's drivers use -12/12 here, even for the AdLib */
            part_set_transpose(part, (int8_t)buf[5], -12, 12);
            part_set_detune(part, (int8_t)buf[6]);
            part_pitchBendFactor(part, buf[7]);
            if (part->_percussion) {
                if (part->_mc)
                    part_off(part, 1);
            } else {
                if (player->_isMIDI)
                    instrument_program(&part->_instrument, buf[8], 0, player->_isMT32);
                else
                    imuse_copyGlobalInstrument(buf[8], &part->_instrument);
                /* the early drivers' less dynamic allocation (bug #14618) */
                if (!part->_mc) {
                    part->_mc = imuse_allocateChannel(part->_pri_eff);
                    if (!part->_mc)
                        imuse_suspendPart(part);
                }
                part_sendAll(part);
            }
        }
        break;

    case 1:     /* shut down a part */
        part = player_getPart(player, p[0]);
        if (part != 0)
            part_uninit(part);
        break;

    case 2:     /* start of song */
        if (!g_imuse._dynamicChanAllocation)
            player_uninit_parts(player);
        break;

    case 16:    /* AdLib instrument definition (part) */
        a = *p++ & 0x0F;
        ++p;                                   /* the hardware type */
        part = player_getPart(player, a);
        if (part) {
            if (len == 62 || len == 48) {
                player_decode_sysex_bytes(p, buf, len - 2);
                part_set_instrument_data(part, buf);
            } else {
                part_programChange(part, 254); /* invalid, but not 255 (reserved) */
            }
        }
        break;

    case 17:    /* AdLib instrument definition (global) */
        p += 2;
        a = *p++;
        player_decode_sysex_bytes(p, buf, len - 3);
        if (len == 63 || len == 49)
            imuse_setGlobalInstrument(a, buf);
        break;

    case 33:    /* parameter adjust: Part::set_param is empty in ScummVM */
        a = *p++ & 0x0F;
        ++p;
        player_decode_sysex_bytes(p, buf, len - 2);
        (void)player_getPart(player, a);
        break;

    case 48:    /* hook: jump */
        if (player->_scanning)
            break;
        player_decode_sysex_bytes(p + 1, buf, len - 1);
        player_maybe_jump(player, buf[0], rd_be16(buf + 1), rd_be16(buf + 3), rd_be16(buf + 5));
        break;

    case 49:    /* hook: global transpose */
        player_decode_sysex_bytes(p + 1, buf, len - 1);
        player_maybe_set_transpose(player, buf);
        break;

    case 50:    /* hook: part on/off */
        buf[0] = *p++ & 0x0F;
        player_decode_sysex_bytes(p, buf + 1, len - 1);
        player_maybe_part_onoff(player, buf);
        break;

    case 51:    /* hook: set volume */
        buf[0] = *p++ & 0x0F;
        player_decode_sysex_bytes(p, buf + 1, len - 1);
        player_maybe_set_volume(player, buf);
        break;

    case 52:    /* hook: set program */
        buf[0] = *p++ & 0x0F;
        player_decode_sysex_bytes(p, buf + 1, len - 1);
        player_maybe_set_program(player, buf);
        break;

    case 53:    /* hook: set transpose */
        buf[0] = *p++ & 0x0F;
        player_decode_sysex_bytes(p, buf + 1, len - 1);
        player_maybe_set_transpose_part(player, buf);
        break;

    case 64:    /* marker */
        p++;
        len--;
        while (len--)
            imuse_handle_marker((unsigned)player->_id, *p++);
        break;

    case 80:    /* loop */
        player_decode_sysex_bytes(p + 1, buf, len - 1);
        player_setLoop(player, rd_be16(buf), rd_be16(buf + 2), rd_be16(buf + 4),
                       rd_be16(buf + 6), rd_be16(buf + 8));
        break;

    case 81:    /* end loop */
        player_clearLoop(player);
        break;

    case 96: {  /* set instrument */
        unsigned b;
        part = player_getPart(player, p[0] & 0x0F);
        b = (unsigned)((p[1] & 0x0F) << 12 | (p[2] & 0x0F) << 8 | (p[3] & 0x0F) << 4 |
                       (p[4] & 0x0F));
        if (part)
            part_set_instrument_b(part, (uint8_t)b);    /* `a` is a byte in ScummVM */
        break;
    }

    default:
        plat_error("iMUSE: unknown SysEx command");
    }
}

/* ==== the Sam & Max sysex handler (sysex_samnmax.cpp) ======================================= */

/* 0: a trigger (ImSetTrigger) fires its command; 1: maybe_jump, its bytes as they are (not
 * the SCUMM handler's 7-bit pairs); the rest: the SCUMM handler */
void sysexHandler_SamNMax(Player *player, const uint8_t *msg, uint16_t len)
{
    const uint8_t *p = msg;
    int a;
    switch (*p++) {
    case 0:
        for (a = 0; a < (int)ARRAYSIZE(g_imuse._snm_triggers); ++a) {
            ImTrigger *t = &g_imuse._snm_triggers[a];
            if (t->sound == player->_id && t->id == *p) {
                t->sound = t->id = 0;
                doCommand_internal(8, t->command);
                break;
            }
        }
        break;
    case 1:
        if (player->_scanning)
            break;
        player_maybe_jump(player, p[0], (unsigned)(p[1] - 1),
                          (unsigned)((rd_be16(p + 2) - 1) * 4 + p[4]),
                          (unsigned)(((p[5] * TICKS_PER_BEAT) >> 2) + p[6]));
        break;
    default:
        sysexHandler_Scumm(player, msg, len);
    }
}

/* ==== the engine's side: IMuse / MusicEngine, under the mutex =============================== */

/* the driver's timer callback: IMuseInternal::midiTimerCallback -> on_timer.  The count
 * matches the oracle's (tools/scummvm_oracle.patch: g_oracle_cb++ first in onTimer). */
static void timer_proc(void)
{
    g_imuse_cb++;
    imuse_on_timer();
}

/* musicVolumeReduction (Sam & Max CD): the music's effective volume walks, one step at 60 Hz,
 * towards the volume, lowered to 90/128 while a voice plays */
#define MUS_REDUCTION_TIMER_TICKS 16667
static inline unsigned div255(uint32_t x)        /* x / 255 for x <= 65534 */
{
    return (unsigned)((x + 1 + (x >> 8)) >> 8);
}

static void musicVolumeReduction(void)
{
    int curVol, curEffVol, i, changed = 0;
    unsigned mv;
    uint32_t key;
    const int factor = 2;
    if (g_imuse._paused)
        return;
    g_imuse._musicVolumeReductionTimer += ADL_BASE_TEMPO;
    while (g_imuse._musicVolumeReductionTimer >= MUS_REDUCTION_TIMER_TICKS) {
        g_imuse._musicVolumeReductionTimer -= MUS_REDUCTION_TIMER_TICKS;
        curVol = g_imuse._music_volume / factor;
        if (sound_speechIsPlaying())
            curVol = (90 * curVol) >> 7;
        curEffVol = g_imuse._music_volume_eff / factor;
        if (curEffVol > curVol)
            g_imuse._music_volume_eff = (uint8_t)((curEffVol - 1) * factor);
        if (curEffVol < curVol)
            g_imuse._music_volume_eff = (uint8_t)((curEffVol + 1) * factor);
    }
    /* every tick: the divisions by 255 without a division (session 11: with its 16 libgcc
     * divisions and multiplications this loop was ~half of the music driver's time on the
     * 68000).  x / 255 == (x + 1 + (x >> 8)) >> 8 for every x <= 65534 (checked for all of
     * them); the products are 16 x 16 (mulu.w): mv <= 255 * 255 / 255, a channel's volume
     * <= 127 (set_channel_volume), the C operators otherwise.  And only when an input
     * changed: the master volume, the effective one (the key), or anything that writes the
     * channels' volumes (mvrKey reset); otherwise the loop would find nothing to change */
    key = (uint32_t)g_imuse._master_volume << 8 | g_imuse._music_volume_eff;
    if (key == mvrKey)
        return;
    mv = div255((uint32_t)(uint16_t)g_imuse._master_volume * (uint16_t)g_imuse._music_volume_eff);
    for (i = 0; i < 8; i++) {
        const unsigned cv = g_imuse._channel_volume[i];
        uint16_t v = (uint16_t)(cv <= 255 ? div255((uint32_t)(uint16_t)cv * (uint16_t)mv)
                                          : cv * mv / 255);
        if (g_imuse._channel_volume_eff[i] != v) {
            g_imuse._channel_volume_eff[i] = v;
            changed = 1;
        }
    }
    mvrKey = key;
    if (changed)
        update_volumes();
}

void imuse_on_timer(void)
{
    if (g_imuse._paused || !g_imuse._initialized)
        return;
    if (g_imuse._game_id == GID_SAMNMAX)       /* CD version only */
        musicVolumeReduction();
    if (!g_imuse._midi_native) {
        APUSH(AP_DEFERRED);
        handleDeferredCommands();
        APOP();
    }
    {   /* sequencer_timers */
        Player *player = g_imuse._players;
        int i;
        for (i = IMUSE_PLAYERS; i != 0; i--, player++) {
            if (player->_active && player->_midi)
                player_onTimer(player);
        }
    }
}

/* ScummEngine::setupMusic (the AdLib branch) + IMuseInternal's constructor and initialize +
 * addSysexHandler; then syncSoundSettings' setMusicVolume (255: the original has no volume
 * control, and the oracle runs with music_volume=255) */
void imuse_init(void)
{
    int i;
    memset(&g_imuse, 0, sizeof(g_imuse));
    g_imuse._native_mt32 = 0;
    g_imuse._newSystem = g.game->id == GID_SAMNMAX;
    g_imuse._dynamicChanAllocation = !(g.game->id == GID_INDY4);   /* not MI2, not INDY4 */
    g_imuse._soundType = MDT_ADLIB;
    g_imuse._game_id = (uint32_t)g.game->id;
    g_imuse._player_limit = IMUSE_PLAYERS;
    g_imuse._lowLevelVolumeControl = 0;        /* MDT_MACINTOSH only */
    g_imuse._rhyState.vol = 127;               /* RhyState() : RhyState(127, 1, 0) */
    g_imuse._rhyState.poly = 1;
    g_imuse._rhyState.prio = 0;
    for (i = 0; i < IMUSE_PLAYERS; i++)
        player_ctor(&g_imuse._players[i]);
    for (i = 0; i < IMUSE_PARTS; i++)
        part_ctor(&g_imuse._parts[i]);
    g_imuse_cb = 0;

    /* the driver: MidiDriver::createMidi(adlib) (a new object: the Jaguar's time phase starts
     * the engine again over the trace phase's, whose driver still had its voices on the old
     * parts: one instrument at a time, a note stuck), PROP_OLD_ADLIB, PROP_SCUMM_OPL3 */
    adl_create();
    adl_open();
    adl_property(ADL_PROP_OLD_ADLIB, (g.game->features & GF_SMALL_HEADER) ? 1 : 0);
    adl_property(ADL_PROP_SCUMM_OPL3, 0);
    adl_setTimerCallback(timer_proc);
    g_imuse._midi_adlib = 1;

    /* initialize */
    if (!g_imuse._tempoFactor)
        g_imuse._tempoFactor = 100;
    g_imuse._master_volume = 255;
    for (i = 0; i != 8; i++)
        g_imuse._channel_volume[i] = g_imuse._channel_volume_eff[i] = g_imuse._volchan_table[i] = 127;
    mvrKey = MVR_STALE;
    init_players();
    init_queue();
    init_parts();
    g_imuse._initialized = 1;
    g_imuse._sysex = g.game->id == GID_SAMNMAX ? sysexHandler_SamNMax : sysexHandler_Scumm;
    {   /* syncSoundSettings' setMusicVolume(255), without the trace line: the oracle prints
           ScummVM's when it comes (some callbacks later), and --imuse-replay replays it */
        int t = 0;
#ifdef IMUSE_TRACE
        t = imuse_trace;
        imuse_trace = 0;
#endif
        imuse_setMusicVolume(255);
#ifdef IMUSE_TRACE
        imuse_trace = t;
#endif
        (void)t;
    }
}

void imuse_pause(int paused)
{
    int vol;
    plat_ad_lock(1);
    if ((g_imuse._paused != 0) != (paused != 0)) {
        vol = g_imuse._music_volume_eff;
        if (paused)
            g_imuse._music_volume_eff = 0;
        update_volumes();
        g_imuse._music_volume_eff = (uint8_t)vol;
        g_imuse._paused = (uint8_t)(paused != 0);
    }
    plat_ad_lock(0);
}

void imuse_setMusicVolume(int vol)
{
    unsigned i;
    plat_ad_lock(1);
    TRACE("IMUSE %u musicVolume %d", (unsigned)g_imuse_cb, vol);
    if (vol > 255)
        vol = 255;
    if (g_imuse._music_volume != vol) {
        g_imuse._music_volume = (uint8_t)vol;
        g_imuse._music_volume_eff = g_imuse._music_volume;
        vol = g_imuse._master_volume * g_imuse._music_volume_eff / 255;
        for (i = 0; i < 8; i++)
            g_imuse._channel_volume_eff[i] = (uint16_t)(g_imuse._channel_volume[i] * vol / 255);
        mvrKey = MVR_STALE;
        if (!g_imuse._paused)
            update_volumes();
    }
    plat_ad_lock(0);
}

void imuse_startSound(int sound)
{
    int r;
    plat_ad_lock(1);
    r = startSound_internal(sound, 0);
    TRACE("IMUSE %u start %d = %d", (unsigned)g_imuse_cb, sound, r);
    (void)r;
    plat_ad_lock(0);
}

void imuse_stopSound(int sound)
{
    int r;
    plat_ad_lock(1);
    r = imuse_stopSound_internal(sound);
    TRACE("IMUSE %u stop %d = %d", (unsigned)g_imuse_cb, sound, r);
    (void)r;
    plat_ad_lock(0);
}

void imuse_stopAllSounds(void)
{
    plat_ad_lock(1);
    stopAllSounds_internal();
    TRACE("IMUSE %u stopAll", (unsigned)g_imuse_cb);
    plat_ad_lock(0);
}

int imuse_getSoundStatus(int sound)
{
    int r;
    plat_ad_lock(1);
    r = getSoundStatus_internal(sound, 1);
    TRACE("IMUSE %u status %d = %d", (unsigned)g_imuse_cb, sound, r);
    plat_ad_lock(0);
    return r;
}

/* the port's: the cache's question (Sound::isSoundInUse), untraced */
int imuse_soundInUse(int sound)
{
    int r;
    plat_ad_lock(1);
    r = getSoundStatus_internal(sound, 1) || getSoundStatus_internal(sound, 0);
    plat_ad_lock(0);
    return r;
}

int imuse_get_sound_active(int sound)
{
    int r;
    plat_ad_lock(1);
    r = getSoundStatus_internal(sound, 0) != 0;
    TRACE("IMUSE %u active %d = %d", (unsigned)g_imuse_cb, sound, r);
    plat_ad_lock(0);
    return r;
}

int32_t imuse_doCommand(int numargs, const int *args)
{
    int32_t r;
    plat_ad_lock(1);
    r = doCommand_internal(numargs, args);
#ifdef IMUSE_TRACE
    if (imuse_trace) {
        char b[160];
        int i, n = snprintf(b, sizeof(b), "IMUSE %u command %d", (unsigned)g_imuse_cb, numargs);
        for (i = 0; i < numargs && n < 140; i++)
            n += snprintf(b + n, sizeof(b) - n, " %d", args[i]);
        snprintf(b + n, sizeof(b) - n, " = %d", (int)r);
        plat_trace(b);
    }
#endif
    plat_ad_lock(0);
    return r;
}

int imuse_getMusicTimer(void)
{
    int best_time = 0, i;
    plat_ad_lock(1);
    for (i = 0; i < IMUSE_PLAYERS; i++) {
        const Player *player = &g_imuse._players[i];
        if (player->_active) {
            int timer = player_getMusicTimer(player);
            if (timer > best_time)
                best_time = timer;
        }
    }
    TRACE("IMUSE %u timer = %d", (unsigned)g_imuse_cb, best_time);
    plat_ad_lock(0);
    return best_time;
}

/* ==== save and load (IMuseInternal::saveLoadIMuse) ========================================== */

void imuse_saveLoad(Ser *s)
{
    int i;
    uint8_t q8;
    uint16_t q16;
    plat_ad_lock(1);
    /* the widths of ScummVM's saveLoadIMuse, field for field: this block is ScummVM's own
     * (csrc/pc/svm_import.c reads a ScummVM save's with this function) */
    q8 = (uint8_t)g_imuse._queue_end; SER(s, q8); g_imuse._queue_end = q8;
    q8 = (uint8_t)g_imuse._queue_pos; SER(s, q8); g_imuse._queue_pos = q8;
    q16 = (uint16_t)g_imuse._queue_sound; SER(s, q16); g_imuse._queue_sound = q16;
    SER(s, g_imuse._queue_adding);
    SER(s, g_imuse._queue_marker);
    SER(s, g_imuse._queue_cleared);
    SER(s, g_imuse._master_volume);
    SER(s, g_imuse._trigger_count);
    SER(s, g_imuse._snm_trigger_index);
    SER_ARR(s, g_imuse._channel_volume);
    SER_ARR(s, g_imuse._volchan_table);
    for (i = 0; i < ARRAYSIZE(g_imuse._cmd_queue); i++)
        SER_ARR(s, g_imuse._cmd_queue[i].array);
    for (i = 0; i < ARRAYSIZE(g_imuse._snm_triggers); i++) {
        ImTrigger *it = &g_imuse._snm_triggers[i];
        int16_t snd = (int16_t)it->sound;
        int k;
        SER(s, snd);                            /* syncAsSint16LE */
        it->sound = snd;
        SER(s, it->id);
        SER(s, it->expire);
        for (k = 0; k < 8; k++) {               /* Uint16LE */
            q16 = (uint16_t)it->command[k];
            SER(s, q16);
            it->command[k] = q16;
        }
    }
    for (i = 0; i < IMUSE_PLAYERS; ++i)
        player_saveLoad(s, &g_imuse._players[i]);
    for (i = 0; i < IMUSE_PARTS; ++i)
        part_saveLoad(s, &g_imuse._parts[i]);
    for (i = 0; i < IMUSE_PARTS; ++i)
        instrument_saveLoad(s, &g_imuse._parts[i]._instrument);
    if (s->loading) {
        Player *player;
        unsigned m = g_imuse._master_volume;
        for (i = IMUSE_PLAYERS, player = g_imuse._players; i != 0; i--, player++) {
            if (player->_active)                    /* fix_players_after_load */
                player_fixAfterLoad(player);
        }
        for (i = 0; i < IMUSE_PARTS; i++)           /* fix_parts_after_load */
            if (g_imuse._parts[i]._player)
                part_fix_after_load(&g_imuse._parts[i]);
        g_imuse._master_volume = (uint8_t)(m ^ 1);  /* setImuseMasterVolume(_master_volume): */
        setImuseMasterVolume(m);                    /* it returns early on an equal value */
        imuse_reallocateMidiChannels();
    }
    plat_ad_lock(0);
}

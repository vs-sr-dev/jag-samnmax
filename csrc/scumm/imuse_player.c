/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * imuse_player.c - ScummVM's iMUSE Player (engines/scumm/imuse/imuse_player.cpp) and Part
 * (imuse_part.cpp), plus HookDatas::reset (imuse_internal.h; query_param and set are in
 * imuse.c, where ScummVM has them).  The interface is imuse.h's.
 *
 * What it leaves out, with the port's one configuration (the AdLib driver, the SMF parser):
 *   - Player::_midi is a flag; getBaseTempo() is ADL_BASE_TEMPO and getPercussionChannel()
 *     adl_getPercussionChannel();
 *   - the "RO" and XMIDI parsers, the Roland and PC speaker instruments: their branches stay
 *     where ScummVM has them, guarded by the same tests, and stop with plat_error();
 *   - the debug prints (the "[NN] SysEx: ..." line of Player::sysEx among them).
 */
#include <string.h>
#include "imuse.h"

#define YM2612_SYSEX_ID 0x7C
#define ROLAND_SYSEX_ID 0x41
#define PERCUSSION_CHANNEL 9

/* MidiDriverFlags (audio/mididrv.h) the code tests, beside imuse.h's MDT_NONE and MDT_ADLIB */
#define MDT_PCSPK     (1 << 0)
#define MDT_AMIGA     (1 << 5)
#define MDT_MACINTOSH (1 << 14)

/* ScummVM's game ids the code tests: GID_INDY4 is scumm.h's; the others are not games of this
 * engine, so any value that no GameDesc uses makes their tests false, as in FOA. */
#define GID_TENTACLE_NOT_HERE 0x7F01
#define GID_MONKEY2_NOT_HERE  0x7F02

/* Instrument::_gmRhythmMap (instrument.cpp) */
static const uint8_t gmRhythmMap[35] = {
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,
    0,  0,  0,  0,  0,  0,  0,  0, 36, 37, 38, 39, 40, 41, 66, 47,
    65, 48, 56
};

/* Player::_active_notes, static: used by one player at a time (scan) */
static uint16_t _active_notes[128];

static int iabs(int v) { return v < 0 ? -v : v; }

/* ---------------------------------------------------------------------------------------- */
/* HookDatas (imuse_internal.h)                                                              */
/* ---------------------------------------------------------------------------------------- */

void hook_reset(HookDatas *h)
{
    h->_transpose = 0;
    memset(h->_jump, 0, sizeof(h->_jump));
    memset(h->_part_onoff, 0, sizeof(h->_part_onoff));
    memset(h->_part_volume, 0, sizeof(h->_part_volume));
    memset(h->_part_program, 0, sizeof(h->_part_program));
    memset(h->_part_transpose, 0, sizeof(h->_part_transpose));
}

/* ---------------------------------------------------------------------------------------- */
/* Player                                                                                    */
/* ---------------------------------------------------------------------------------------- */

void player_ctor(Player *p)
{
    memset(p, 0, sizeof(*p));
    p->_midi = 0;
    p->_parser = 0;
    p->_parts = 0;
    p->_active = 0;
    p->_scanning = 0;
    p->_id = 0;
    p->_priority = 0;
    p->_volume = 0;
    p->_pan = 0;
    p->_transpose = 0;
    p->_detune = 0;
    p->_note_offset = 0;
    p->_vol_eff = 0;
    p->_track_index = 0;
    p->_loop_to_beat = 0;
    p->_loop_from_beat = 0;
    p->_loop_counter = 0;
    p->_loop_to_tick = 0;
    p->_loop_from_tick = 0;
    p->_speed = 128;
    p->_isMT32 = 0;
    p->_isMIDI = 0;
    p->_supportsPercussion = 0;
    p->_vol_chan = 0;
    p->_abort = 0;
    p->_music_tick = 0;
    p->_parserType = kParserTypeNone;
    p->_transitionTimer = 0;
    hook_reset(&p->_hook);
}

/* ParameterFader::init */
static void fader_init(ParameterFader *f) { f->param = 0; }

int player_startSound(Player *p, int sound)
{
    const uint8_t *ptr;
    int i;

    /* Not sure what the old code was doing, but we'll go ahead and do a similar check. */
    ptr = imuse_findStartOfSound(sound, 0);
    if (!ptr) {
        plat_error("Player::startSound(): Couldn't find start of sound");
        return 0;
    }

    p->_isMT32 = (uint8_t)(imuse_isMT32(sound) != 0);
    p->_isMIDI = (uint8_t)(imuse_isMIDI(sound) != 0);
    p->_supportsPercussion = (uint8_t)(imuse_supportsPercussion(sound) != 0);

    p->_parts = 0;
    p->_active = 1;
    p->_midi = 1;
    p->_id = sound;

    player_loadStartParameters(p, sound);

    for (i = 0; i < 4; ++i)
        fader_init(&p->_parameterFaders[i]);
    player_hook_clear(p);

    if (player_start_seq_sound(p, sound, 1) != 0) {
        p->_active = 0;
        p->_midi = 0;
        return 0;
    }
    return 1;
}

int player_getMusicTimer(const Player *p)
{
    return p->_parser ? (int)(mp_getTick(p->_parser) * 2 / mp_getPPQN(p->_parser)) : 0;
}

int player_isFadingOut(const Player *p)
{
    int i;
    for (i = 0; i < 4; ++i) {
        const ParameterFader *f = &p->_parameterFaders[i];
        if (f->param == pfVolume &&
            p->_volume + f->cntdwn * f->incr + ((f->irem + f->cntdwn * f->ifrac) / f->ttime) * f->dir == 0)
            return 1;
    }
    return 0;
}

void player_clear(Player *p)
{
    if (!p->_active)
        return;

    if (p->_parser) {
        mp_unloadMusic(p->_parser);
        mp_setMidiDriver(p->_parser, 0);
    }

    player_uninit_parts(p);
    imuse_ImFireAllTriggers(p->_id);
    p->_active = 0;
    p->_midi = 0;
    p->_id = 0;
    p->_note_offset = 0;
    p->_speed = g_imuse._newSystem ? 64 : 128;
}

void player_hook_clear(Player *p)
{
    hook_reset(&p->_hook);
}

int player_start_seq_sound(Player *p, int sound, int reset_vars)
{
    const uint8_t *ptr;
    int defSpeed;

    if (reset_vars) {
        p->_loop_to_beat = 1;
        p->_loop_from_beat = 1;
        p->_track_index = 0;
        p->_loop_counter = 0;
        p->_loop_to_tick = 0;
        p->_loop_from_tick = 0;
    }

    ptr = imuse_findStartOfSound(sound, 0);
    if (ptr == 0)
        return -1;

    if (!memcmp(ptr, "RO", 2)) {
        /* Old style 'RO' resource: MidiParser_createRO, not in the port */
        plat_error("Player::start_seq_sound: an 'RO' resource (no RO parser here)");
        return -1;
    } else if (!memcmp(ptr, "FORM", 4)) {
        /* Humongous Games XMIDI resource: not in the port */
        plat_error("Player::start_seq_sound: an XMIDI resource (no XMIDI parser here)");
        return -1;
    } else {
        /* SCUMM SMF resource */
        if (p->_parserType != kParserTypeSMF) {
            if (p->_parser)
                mp_destroy(p->_parser);
            p->_parser = mp_createParser_SMF();
            p->_parserType = kParserTypeSMF;
        }
    }

    mp_setMidiDriver(p->_parser, p);
    mp_property(p->_parser, mpSmartJump, 1);
    mp_loadMusic(p->_parser, ptr, 0);
    mp_setTrack(p->_parser, (int)p->_track_index);

    ptr = imuse_findStartOfSound(sound, kMDhd);

    defSpeed = g_imuse._newSystem ? 64 : 128;
    player_setSpeed(p, (uint8_t)(reset_vars ? (ptr ? (rd32be(ptr + 4) && ptr[15] ? ptr[15] : defSpeed)
                                                   : defSpeed)
                                            : p->_speed));
    return 0;
}

void player_loadStartParameters(Player *p, int sound)
{
    const uint8_t *ptr;
    uint32_t size = 0;

    p->_priority = g_imuse._newSystem ? 0x40 : 0x80;
    p->_volume = 0x7F;
    p->_vol_chan = 0xFFFF;
    p->_vol_eff = (uint8_t)((imuse_get_channel_volume(0xFFFF) << 7) >> 7);
    p->_pan = 0;
    p->_transpose = 0;
    p->_detune = 0;

    ptr = imuse_findStartOfSound(sound, kMDhd);
    if (ptr) {
        ptr += 4;
        size = rd32be(ptr);
        ptr += 4;

        /* MDhd chunks don't get used in MI1 and contain only zeroes.
         * We check for volume, priority and speed settings of zero here. */
        if (size && (ptr[2] | ptr[3] | ptr[7])) {
            p->_priority = ptr[2];
            p->_volume = ptr[3];
            p->_pan = (int8_t)ptr[4];
            p->_transpose = (int8_t)ptr[5];
            p->_detune = (int8_t)ptr[6];
            player_setSpeed(p, ptr[7]);
        }
    }
}

void player_uninit_parts(Player *p)
{
    while (p->_parts)
        part_uninit(p->_parts);

    /* In case another player is waiting to allocate parts */
    if (p->_midi)
        imuse_reallocateMidiChannels();
}

void player_setSpeed(Player *p, uint8_t speed)
{
    /* While the old system (MI1, MI2, DOTT) uses 128 as the default, making anything below
     * slower and anything above faster, the new system centers on 64. Consequently, the new
     * system does not accept values above 127, while the old one accepts anything. */
    int shift = 7;

    if (g_imuse._newSystem) {
        shift = 6;
        if (speed > 127)
            return;
    }

    p->_speed = speed;
    if (p->_parser)
        mp_setTimerRate(p->_parser, (((uint32_t)ADL_BASE_TEMPO * speed) >> shift)
                                    * (uint32_t)g_imuse._tempoFactor / 100);
}

void player_send(Player *p, uint32_t b)
{
    uint8_t cmd = (uint8_t)(b & 0xF0);
    uint8_t chan = (uint8_t)(b & 0x0F);
    uint8_t param1 = (uint8_t)((b >> 8) & 0xFF);
    uint8_t param2 = (uint8_t)((b >> 16) & 0xFF);
    Part *part;

    switch (cmd >> 4) {
    case 0x8: /* Key Off */
        if (!p->_scanning) {
            if ((part = player_getPart(p, chan)) != 0)
                part_noteOff(part, param1);
        } else {
            _active_notes[param1] &= (uint16_t)~(1 << chan);
        }
        break;

    case 0x9: /* Key On */
        param1 = (uint8_t)(param1 + p->_note_offset);
        if (!p->_scanning) {
            if (p->_isMT32 && !imuse_isNativeMT32())
                param2 = (uint8_t)((((param2 * 3) >> 2) + 32) & 0x7F);
            if ((part = player_getPart(p, chan)) != 0)
                part_noteOn(part, param1, param2);
        } else {
            _active_notes[param1] |= (uint16_t)(1 << chan);
        }
        break;

    case 0xB: /* Control Change */
        part = (param1 == 123 ? player_getActivePart(p, chan) : player_getPart(p, chan));
        if (!part)
            break;

        switch (param1) {
        case 0: /* Bank select. Not supported */
            break;
        case 1: /* Modulation Wheel */
            part_modulationWheel(part, param2);
            break;
        case 7: /* Volume */
            part_volume(part, param2);
            break;
        case 10: /* Pan Position */
            part_set_pan(part, (int8_t)(param2 - 0x40));
            break;
        case 16: /* Pitchbend Factor (non-standard) */
            part_pitchBendFactor(part, param2);
            break;
        case 17: /* GP Slider 2 */
            if (g_imuse._newSystem)
                part_set_polyphony(part, param2);
            else
                part_set_detune(part, (int8_t)(param2 - 0x40));
            break;
        case 18: /* GP Slider 3 */
            if (!g_imuse._newSystem)
                param2 = (uint8_t)(param2 - 0x40);
            part_set_pri(part, (int8_t)param2);
            imuse_reallocateMidiChannels();
            break;
        case 64: /* Sustain Pedal */
            part_sustain(part, param2 != 0);
            break;
        case 91: /* Effects Level */
            part_effectLevel(part, param2);
            break;
        case 93: /* Chorus Level */
            part_chorusLevel(part, param2);
            break;
        case 116: /* XMIDI For Loop. Not supported */
            break;
        case 117: /* XMIDI Next/Break. Not supported */
            break;
        case 123: /* All Notes Off */
            part_allNotesOff(part);
            break;
        default:
            plat_error("Player::send(): Invalid control change");
        }
        break;

    case 0xC: /* Program Change */
        part = player_getPart(p, chan);
        if (part) {
            if (p->_isMIDI) {
                if (param1 < 128)
                    part_programChange(part, param1);
            } else {
                if (param1 < 32)
                    part_load_global_instrument(part, param1);
            }
        }
        break;

    case 0xE: /* Pitch Bend (or also volume fade for Samnmax) */
        part = player_getPart(p, chan);
        if (part)
            part_pitchBend(part, (int16_t)(((param2 << 7) | param1) - 0x2000));
        break;

    case 0xA: /* Aftertouch */
    case 0xD: /* Channel Pressure */
    case 0xF: /* Sequence Controls */
        break;

    default:
        if (!p->_scanning) {
            plat_error("Player::send(): Invalid command");
            player_clear(p);
        }
    }
}

void player_sysEx(Player *p, const uint8_t *msg, uint16_t len)
{
    uint8_t a;

    /* Check SysEx manufacturer. */
    a = *msg++;
    --len;
    if (a != IMUSE_SYSEX_ID) {
        if (a == ROLAND_SYSEX_ID) {
            /* Roland custom instrument definition. */
            if ((p->_isMIDI && g_imuse._soundType != MDT_AMIGA) || p->_isMT32) {
                Part *part = player_getPart(p, msg[0] & 0x0F);
                if (part)
                    plat_error("Player::sysEx: a Roland instrument (not in the port)");
            }
        }
        /* else: an unknown manufacturer, a warning in ScummVM (MI2's 0x97, bug #2595) */
        return;
    }
    --len;

    /* Too big? (ScummVM's buffer for the debug print, 128 bytes) */
    if (len >= 128)
        return;

    if (g_imuse._sysex)
        (*g_imuse._sysex)(p, msg, len);
}

uint16_t player_sysExNoDelay(Player *p, const uint8_t *msg, uint16_t length)
{
    player_sysEx(p, msg, length);

    /* The delays of the original DOTT MT-32 driver's sysex function, for real MT-32 hardware
     * (ScummVM's comment in imuse_player.cpp): only for MT-32 sounds. */
    if (p->_isMT32 && !p->_scanning &&
        ((msg[0] == IMUSE_SYSEX_ID && msg[1] == 0) || msg[0] == ROLAND_SYSEX_ID))
        return length >= 25 ? 70 : 20;

    return 0;
}

void player_decode_sysex_bytes(const uint8_t *src, uint8_t *dst, int len)
{
    while (len >= 0) {
        *dst++ = (uint8_t)(((src[0] << 4) & 0xFF) | (src[1] & 0xF));
        src += 2;
        len -= 2;
    }
}

void player_maybe_jump(Player *p, uint8_t cmd, unsigned track, unsigned beat, unsigned tick)
{
    /* Is this the hook I'm waiting for? */
    if (cmd && p->_hook._jump[0] != cmd)
        return;

    /* Reset hook? */
    if (cmd != 0 && cmd < 0x80) {
        p->_hook._jump[0] = p->_hook._jump[1];
        p->_hook._jump[1] = 0;
    }

    player_jump(p, track, beat, tick);
}

void player_maybe_set_transpose(Player *p, const uint8_t *data)
{
    uint8_t cmd;

    cmd = data[0];

    /* Is this the hook I'm waiting for? */
    if (cmd && p->_hook._transpose != cmd)
        return;

    /* Reset hook? */
    if (cmd != 0 && cmd < 0x80)
        p->_hook._transpose = 0;

    player_setTranspose(p, data[1], (int8_t)data[2]);
}

void player_maybe_part_onoff(Player *p, const uint8_t *data)
{
    uint8_t cmd, *hp;
    unsigned chan;
    Part *part;

    cmd = data[1];
    chan = data[0];

    hp = &p->_hook._part_onoff[chan];

    /* Is this the hook I'm waiting for? */
    if (cmd && *hp != cmd)
        return;

    if (cmd != 0 && cmd < 0x80)
        *hp = 0;

    part = player_getPart(p, (uint8_t)chan);
    if (part)
        part_set_onoff(part, data[2] != 0);
}

void player_maybe_set_volume(Player *p, const uint8_t *data)
{
    uint8_t cmd, *hp;
    unsigned chan;
    Part *part;

    cmd = data[1];
    chan = data[0];

    hp = &p->_hook._part_volume[chan];

    /* Is this the hook I'm waiting for? */
    if (cmd && *hp != cmd)
        return;

    /* Reset hook? */
    if (cmd != 0 && cmd < 0x80)
        *hp = 0;

    part = player_getPart(p, (uint8_t)chan);
    if (part)
        part_volume(part, data[2]);
}

void player_maybe_set_program(Player *p, const uint8_t *data)
{
    uint8_t cmd, *hp;
    unsigned chan;
    Part *part;

    cmd = data[1];
    chan = data[0];

    /* Is this the hook I'm waiting for? */
    hp = &p->_hook._part_program[chan];

    if (cmd && *hp != cmd)
        return;

    if (cmd != 0 && cmd < 0x80)
        *hp = 0;

    part = player_getPart(p, (uint8_t)chan);
    if (part)
        part_programChange(part, data[2]);
}

void player_maybe_set_transpose_part(Player *p, const uint8_t *data)
{
    uint8_t cmd, *hp;
    unsigned chan;

    cmd = data[1];
    chan = data[0];

    /* Is this the hook I'm waiting for? */
    hp = &p->_hook._part_transpose[chan];

    if (cmd && *hp != cmd)
        return;

    /* Reset hook? */
    if (cmd != 0 && cmd < 0x80)
        *hp = 0;

    player_part_set_transpose(p, (uint8_t)chan, data[2], (int8_t)data[3]);
}

/* MI2 and INDY4 use boundaries of -12/12 for MT-32 and -24/24 for AdLib and PC Speaker, DOTT
 * uses -12/12 for everything. */
static int transpose_limit(void)
{
    return (g_imuse._game_id == GID_TENTACLE_NOT_HERE || imuse_isNativeMT32()) ? 12 : 24;
}

int player_setTranspose(Player *p, uint8_t relative, int b)
{
    Part *part;
    int lim;

    if (b > 24 || b < -24 || relative > 1)
        return -1;
    if (relative)
        b = transpose_clamp(p->_transpose + b, -7, 7);

    p->_transpose = (int8_t)b;

    lim = transpose_limit();
    for (part = p->_parts; part; part = part->_next)
        part_set_transpose(part, part->_transpose, (int8_t)-lim, (int8_t)lim);

    return 0;
}

void player_part_set_transpose(Player *p, uint8_t chan, uint8_t relative, int8_t b)
{
    Part *part;
    int lim;

    if (b > 24 || b < -24)
        return;

    part = player_getPart(p, chan);
    if (!part)
        return;
    if (relative)
        b = (int8_t)transpose_clamp(b + part->_transpose, -7, 7);

    lim = transpose_limit();
    part_set_transpose(part, b, (int8_t)-lim, (int8_t)lim);
}

int player_jump(Player *p, unsigned track, unsigned beat, unsigned tick)
{
    if (!p->_parser)
        return 0;
    if (mp_setTrack(p->_parser, (int)track))
        p->_track_index = track;
    if (!mp_jumpToTick(p->_parser, (uint32_t)((beat - 1) * TICKS_PER_BEAT + tick), 0, 1, 0))
        return 0;
    player_turn_off_pedals(p);
    return 1;
}

int player_setLoop(Player *p, unsigned count, unsigned tobeat, unsigned totick,
                   unsigned frombeat, unsigned fromtick)
{
    if (tobeat + 1 >= frombeat)
        return 0;

    if (tobeat == 0)
        tobeat = 1;

    p->_loop_counter = 0; /* Because of possible interrupts */
    p->_loop_to_beat = tobeat;
    p->_loop_to_tick = totick;
    p->_loop_from_beat = frombeat;
    p->_loop_from_tick = fromtick;
    p->_loop_counter = count;

    return 1;
}

void player_clearLoop(Player *p)
{
    p->_loop_counter = 0;
}

void player_turn_off_pedals(Player *p)
{
    Part *part;

    for (part = p->_parts; part; part = part->_next) {
        if (part->_pedal)
            part_sustain(part, 0);
    }
}

Part *player_getActivePart(Player *p, uint8_t chan)
{
    Part *part = p->_parts;
    while (part) {
        if (part->_chan == chan)
            return part;
        part = part->_next;
    }
    return 0;
}

Part *player_getPart(Player *p, uint8_t chan)
{
    Part *part = player_getActivePart(p, chan);
    if (part)
        return part;

    part = imuse_allocate_part(p->_priority);
    if (!part)
        return 0;                     /* "No parts available" */

    /* Insert part into front of parts list */
    part->_prev = 0;
    part->_next = p->_parts;
    if (p->_parts)
        p->_parts->_prev = part;
    p->_parts = part;

    part->_chan = chan;
    part_setup(part, p);

    return part;
}

void player_setPriority(Player *p, int pri)
{
    Part *part;

    p->_priority = (uint8_t)pri;
    for (part = p->_parts; part; part = part->_next)
        part_set_pri(part, part->_pri);
    imuse_reallocateMidiChannels();
}

void player_setPan(Player *p, int pan)
{
    Part *part;

    p->_pan = (int8_t)pan;
    for (part = p->_parts; part; part = part->_next)
        part_set_pan(part, part->_pan);
}

void player_setDetune(Player *p, int detune)
{
    Part *part;

    p->_detune = (int16_t)detune;
    for (part = p->_parts; part; part = part->_next)
        part_set_detune(part, part->_detune);
}

void player_setOffsetNote(Player *p, int offset)
{
    p->_note_offset = offset;
}

int player_scan(Player *p, unsigned totrack, unsigned tobeat, unsigned totick)
{
    if (!p->_active || !p->_parser)
        return -1;

    if (tobeat == 0)
        tobeat++;

    player_turn_off_parts(p);
    memset(_active_notes, 0, sizeof(_active_notes));
    p->_scanning = 1;

    /* If the scan involves a track switch, scan to the end of the current track so that our
     * state when starting the new track is fully up to date. */
    if (totrack != p->_track_index)
        mp_jumpToTick(p->_parser, (uint32_t)-1, 1, 1, 0);
    mp_setTrack(p->_parser, (int)totrack);
    if (!mp_jumpToTick(p->_parser, (uint32_t)((tobeat - 1) * TICKS_PER_BEAT + totick), 1, 1, 0)) {
        p->_scanning = 0;
        return -1;
    }

    p->_scanning = 0;
    imuse_reallocateMidiChannels();
    player_play_active_notes(p);

    if (p->_track_index != totrack) {
        p->_track_index = totrack;
        p->_loop_counter = 0;
    }
    return 0;
}

void player_turn_off_parts(Player *p)
{
    Part *part;
    for (part = p->_parts; part; part = part->_next)
        part_off(part, g_imuse._dynamicChanAllocation);
    imuse_reallocateMidiChannels();
}

void player_play_active_notes(Player *p)
{
    int i, j;
    unsigned mask;
    Part *part;

    for (i = 0; i < 16; ++i) {
        part = player_getPart(p, (uint8_t)i);
        if (part) {
            mask = 1u << i;
            for (j = 0; j < 128; ++j) {
                if (_active_notes[j] & mask)
                    part_noteOn(part, (uint8_t)j, 80);
            }
        }
    }
}

int player_setVolume(Player *p, uint8_t vol)
{
    Part *part;

    if (vol > 127)
        return -1;

    p->_volume = vol;
    p->_vol_eff = (uint8_t)(imuse_get_channel_volume(p->_vol_chan) * (vol + 1) >> 7);

    for (part = p->_parts; part; part = part->_next)
        part_volume(part, part->_vol);

    return 0;
}

int player_getParam(Player *p, int param, uint8_t chan)
{
    switch (param) {
    case 0:
        return (uint8_t)p->_priority;
    case 1:
        return (uint8_t)p->_volume;
    case 2:
        return (uint8_t)p->_pan;
    case 3:
        return (uint8_t)p->_transpose;
    case 4:
        return (uint8_t)p->_detune;
    case 5:
        return p->_speed;
    case 6:
        return (int)p->_track_index;
    case 7:
        return (int)player_getBeatIndex(p);
    case 8:
        return (p->_parser ? (int)(mp_getTick(p->_parser) % TICKS_PER_BEAT) : 0); /* _tick_index */
    case 9:
        return (int)p->_loop_counter;
    case 10:
        return (int)p->_loop_to_beat;
    case 11:
        return (int)p->_loop_to_tick;
    case 12:
        return (int)p->_loop_from_beat;
    case 13:
        return (int)p->_loop_from_tick;
    case 14:
    case 15:
    case 16:
    case 17:
        return player_query_part_param(p, param, chan);
    case 18:
    case 19:
    case 20:
    case 21:
    case 22:
    case 23:
        return hook_query_param(&p->_hook, param, chan);
    default:
        return -1;
    }
}

int player_query_part_param(Player *p, int param, uint8_t chan)
{
    Part *part;

    part = p->_parts;
    while (part) {
        if (part->_chan == chan) {
            switch (param) {
            case 14:
                return part->_on;
            case 15:
                return part->_vol;
            case 16:
                plat_error("Trying to cast instrument (query_part_param 16)");
                return -1;
            case 17:
                return part->_transpose;
            default:
                return -1;
            }
        }
        part = part->_next;
    }
    return 129;
}

void player_onTimer(Player *p)
{
    uint32_t target_tick;
    unsigned beat_index, tick_index;

    /* First handle any parameter transitions that are occurring. */
    APUSH(AP_FADERS);
    player_transitionParameters(p);
    APOP();

    /* Since the volume parameter can cause the player to be deactivated, check to make sure
     * we're still active. */
    if (!p->_active || !p->_parser)
        return;

    /* The beat and tick only matter with a loop pending: computed only then (the port's: a
     * 32-bit division and modulo are two libgcc calls on the 68000, every tick, every player;
     * ScummVM computes them first, with nothing else depending on them) */
    if (p->_loop_counter) {
        target_tick = mp_getTick(p->_parser);
        beat_index = target_tick / TICKS_PER_BEAT + 1;
        tick_index = target_tick % TICKS_PER_BEAT;
        if (beat_index > p->_loop_from_beat ||
            (beat_index == p->_loop_from_beat && tick_index >= p->_loop_from_tick)) {
            p->_loop_counter--;
            player_jump(p, p->_track_index, p->_loop_to_beat, p->_loop_to_tick);
        }
    }
    APUSH(AP_PARSER);
    mp_onTimer(p->_parser);
    APOP();
}

int player_addParameterFader(Player *p, int param, int target, int time)
{
    int start, i, diff;
    ParameterFader *ptr, *best;

    switch (param) {
    case pfVolume:
        if (!time) {
            player_setVolume(p, (uint8_t)target);
            return 0;
        }
        start = p->_volume;
        break;

    case pfTranspose:
        /* It's set to fade to -2400 in the tunnel of love. */
        if (!time) {
            player_setDetune(p, target);
            return 0;
        }
        start = p->_detune;
        break;

    case pfSpeed: /* impSpeed */
        start = p->_speed;
        break;

    case 127:
        /* FIXME? I *think* this clears all parameter faders. */
        ptr = &p->_parameterFaders[0];
        for (i = 4; i; --i, ++ptr)
            ptr->param = 0;
        return 0;

    default:
        return 0; /* Should be -1, but we'll let the script think it worked. */
    }

    ptr = &p->_parameterFaders[0];
    best = 0;
    for (i = 4; i; --i, ++ptr) {
        if (ptr->param == param) {
            best = ptr;
            break;
        } else if (!ptr->param) {
            best = ptr;
        }
    }

    if (best) {
        best->param = param;
        best->state = (int16_t)start;
        best->ttime = best->cntdwn = (uint16_t)time;
        diff = target - start;
        best->dir = (int8_t)((diff >= 0) ? 1 : -1);
        best->incr = (int16_t)(diff / time);
        best->ifrac = (uint16_t)(iabs(diff) % time);
        best->irem = 0;
    } else {
        return -1;                    /* "Out of parameter faders" */
    }

    return 0;
}

void player_transitionParameters(Player *p)
{
    uint32_t advance = ADL_BASE_TEMPO;
    int i;

    p->_transitionTimer += advance;
    while (p->_transitionTimer >= 16667) {
        ParameterFader *ptr = &p->_parameterFaders[0];
        p->_transitionTimer -= 16667;

        for (i = 4; i; --i, ++ptr) {
            int32_t mod;
            if (!ptr->param)
                continue;

            mod = ptr->incr;
            ptr->irem = (uint16_t)(ptr->irem + ptr->ifrac);
            if (ptr->irem >= ptr->ttime) {
                ptr->irem = (uint16_t)(ptr->irem - ptr->ttime);
                mod += ptr->dir;
            }
            if (!mod) {
                if (!ptr->cntdwn || !--ptr->cntdwn)
                    ptr->param = 0;
                continue;
            }

            ptr->state = (int16_t)(ptr->state + mod);

            switch (ptr->param) {
            case pfVolume:
                /* Volume */
                if (ptr->state >= 0 && ptr->state <= 127) {
                    player_setVolume(p, (uint8_t)ptr->state);
                    if (ptr->state == 0) {
                        player_clear(p);
                        return;
                    }
                }
                break;

            case pfTranspose:
                if (ptr->state >= -9216 && ptr->state <= 9216)
                    player_setDetune(p, ptr->state);
                break;

            case pfSpeed:
                /* Speed. */
                if (ptr->state >= 0 && ptr->state <= 127)
                    player_setSpeed(p, (uint8_t)ptr->state);
                break;

            default:
                ptr->param = 0;
            }

            if (!ptr->cntdwn || !--ptr->cntdwn)
                ptr->param = 0;
        }
    }
}

unsigned player_getBeatIndex(Player *p)
{
    return (p->_parser ? (mp_getTick(p->_parser) / TICKS_PER_BEAT + 1) : 0);
}

void player_removePart(Player *p, Part *part)
{
    /* Unlink */
    if (part->_next)
        part->_next->_prev = part->_prev;
    if (part->_prev)
        part->_prev->_next = part->_next;
    else
        p->_parts = part->_next;
    part->_next = part->_prev = 0;
}

void player_fixAfterLoad(Player *p)
{
    p->_midi = (uint8_t)(imuse_getBestMidiDriver(p->_id) != 0);
    if (!p->_midi) {
        player_clear(p);
    } else {
        player_start_seq_sound(p, p->_id, 0);
        player_setSpeed(p, p->_speed);
        if (p->_parser)
            mp_jumpToTick(p->_parser, p->_music_tick, 0, 1, 0); /* start_seq_sound already switched tracks */
        p->_isMT32 = (uint8_t)(imuse_isMT32(p->_id) != 0);
        p->_isMIDI = (uint8_t)(imuse_isMIDI(p->_id) != 0);
        p->_supportsPercussion = (uint8_t)(imuse_supportsPercussion(p->_id) != 0);
    }
}

void player_metaEvent(Player *p, uint8_t type, const uint8_t *data, uint16_t length)
{
    (void)data; (void)length;
    if (type == 0x2F)
        player_clear(p);
}

/* MidiDriver_BASE::stopAllNotes (audio/mididrv.cpp), through Player::send */
void player_stopAllNotes(Player *p, int stopSustainedNotes)
{
    int i;
    for (i = 0; i < 16; ++i) {
        player_send(p, (uint32_t)(0xB0 | i) | ((uint32_t)MIDI_CONTROLLER_ALL_NOTES_OFF << 8));
        if (stopSustainedNotes)    /* Also send a sustain off event (bug #5524) */
            player_send(p, (uint32_t)(0xB0 | i) | ((uint32_t)MIDI_CONTROLLER_SUSTAIN << 8));
    }
}

/* --- Player save / load (Player::saveLoadWithSerializer, the current version) ------------- */

static void fader_saveLoad(Ser *s, ParameterFader *pf)
{
    int16_t param = (int16_t)pf->param;   /* syncAsSint16LE */
    SER(s, param);
    pf->param = param;
    SER(s, pf->dir);
    SER(s, pf->incr);
    SER(s, pf->ifrac);
    SER(s, pf->irem);
    SER(s, pf->ttime);
    SER(s, pf->cntdwn);
    SER(s, pf->state);
}

void player_saveLoad(Ser *s, Player *p)
{
    uint16_t num, u16;
    int i;

    if (s->loading && p->_parser) {
        mp_destroy(p->_parser);
        p->_parser = 0;
        p->_parserType = kParserTypeNone;
    }
    p->_music_tick = p->_parser ? mp_getTick(p->_parser) : 0;

    num = (uint16_t)(p->_parts ? (p->_parts - g_imuse._parts + 1) : 0);
    SER(s, num);
    if (s->loading)
        p->_parts = (num ? &g_imuse._parts[num - 1] : 0);

    SER(s, p->_active);
    u16 = (uint16_t)p->_id; SER(s, u16); p->_id = u16;
    SER(s, p->_priority);
    SER(s, p->_volume);
    SER(s, p->_pan);
    SER(s, p->_transpose);
    SER(s, p->_detune);
    u16 = (uint16_t)p->_vol_chan; SER(s, u16); p->_vol_chan = u16;
    SER(s, p->_vol_eff);
    SER(s, p->_speed);
    u16 = (uint16_t)p->_track_index; SER(s, u16); p->_track_index = u16;
    u16 = (uint16_t)p->_loop_to_beat; SER(s, u16); p->_loop_to_beat = u16;
    u16 = (uint16_t)p->_loop_from_beat; SER(s, u16); p->_loop_from_beat = u16;
    u16 = (uint16_t)p->_loop_counter; SER(s, u16); p->_loop_counter = u16;
    u16 = (uint16_t)p->_loop_to_tick; SER(s, u16); p->_loop_to_tick = u16;
    u16 = (uint16_t)p->_loop_from_tick; SER(s, u16); p->_loop_from_tick = u16;
    SER(s, p->_music_tick);
    SER(s, p->_hook._jump[0]);
    SER(s, p->_hook._transpose);
    ser_bytes(s, p->_hook._part_onoff, 16);
    ser_bytes(s, p->_hook._part_volume, 16);
    ser_bytes(s, p->_hook._part_program, 16);
    ser_bytes(s, p->_hook._part_transpose, 16);
    for (i = 0; i < 4; i++)
        fader_saveLoad(s, &p->_parameterFaders[i]);
}

/* ---------------------------------------------------------------------------------------- */
/* Part                                                                                      */
/* ---------------------------------------------------------------------------------------- */

void part_ctor(Part *pt)
{
    memset(pt, 0, sizeof(*pt));
    pt->_slot = 0;
    pt->_next = 0;
    pt->_prev = 0;
    pt->_mc = 0;
    pt->_player = 0;
    pt->_pitchbend = 0;
    pt->_pitchbend_factor = 0;
    pt->_volControlSensitivity = 127;
    pt->_transpose = 0;
    pt->_transpose_eff = 0;
    pt->_vol = 0;
    pt->_vol_eff = 0;
    pt->_detune = 0;
    pt->_detune_eff = 0;
    pt->_pan = 0;
    pt->_pan_eff = 0;
    pt->_polyphony = 0;
    pt->_on = 0;
    pt->_modwheel = 0;
    pt->_pedal = 0;
    pt->_pri = 0;
    pt->_pri_eff = 0;
    pt->_chan = 0;
    pt->_effect_level = 0;
    pt->_chorus = 0;
    pt->_percussion = 0;
    pt->_bank = 0;
    pt->_unassigned_instrument = 0;
    pt->_instrument._type = itNone;
    pt->_instrument._nativeMT32Device = 0;
}

void part_saveLoad(Ser *s, Part *pt)
{
    uint16_t num;

    num = (uint16_t)(pt->_next ? (pt->_next - g_imuse._parts + 1) : 0);
    SER(s, num);
    if (s->loading)
        pt->_next = (num ? &g_imuse._parts[num - 1] : 0);

    num = (uint16_t)(pt->_prev ? (pt->_prev - g_imuse._parts + 1) : 0);
    SER(s, num);
    if (s->loading)
        pt->_prev = (num ? &g_imuse._parts[num - 1] : 0);

    num = (uint16_t)(pt->_player ? (pt->_player - g_imuse._players + 1) : 0);
    SER(s, num);
    if (s->loading)
        pt->_player = (num ? &g_imuse._players[num - 1] : 0);

    SER(s, pt->_pitchbend);
    SER(s, pt->_pitchbend_factor);
    SER(s, pt->_transpose);
    SER(s, pt->_vol);
    SER(s, pt->_detune);
    SER(s, pt->_pan);
    SER(s, pt->_on);
    SER(s, pt->_modwheel);
    SER(s, pt->_pedal);
    SER(s, pt->_pri);
    SER(s, pt->_chan);
    SER(s, pt->_effect_level);
    SER(s, pt->_chorus);
    SER(s, pt->_percussion);
    SER(s, pt->_bank);
    SER(s, pt->_polyphony);
    SER(s, pt->_volControlSensitivity);
}

static void part_sendPitchBend(Part *pt);
static void part_sendVolume(Part *pt, int8_t fadeModifier);
static void part_sendVolumeFade(Part *pt);
static void part_sendTranspose(Part *pt);
static void part_sendDetune(Part *pt);
static void part_sendPanPosition(Part *pt, uint8_t value);
static void part_sendEffectLevel(Part *pt, uint8_t value);
static void part_sendPolyphony(Part *pt);

void part_set_detune(Part *pt, int8_t detune)
{
    /* Sam&Max does not have detune except for the parameter faders, so the argument here will
     * always be 0 and the only relevant part will be the detune from the player. */
    if (g_imuse._newSystem) {
        pt->_detune_eff = pt->_player->_detune;
    } else {
        pt->_detune = detune;
        pt->_detune_eff = (int16_t)imuse_clamp(detune + pt->_player->_detune, -128, 127);
    }
    part_sendDetune(pt);
}

void part_pitchBend(Part *pt, int16_t value)
{
    pt->_pitchbend = value;
    part_sendPitchBend(pt);
}

void part_volume(Part *pt, uint8_t value)
{
    pt->_vol = value;
    part_sendVolume(pt, 0);
}

void part_volControlSensitivity(Part *pt, uint8_t value)
{
    if (value > 127)
        return;
    pt->_volControlSensitivity = value;
    part_sendVolume(pt, 0);
}

void part_set_pri(Part *pt, int8_t pri)
{
    pt->_pri = pri;
    pt->_pri_eff = (uint8_t)imuse_clamp(pri + pt->_player->_priority, 0, 255);
    if (pt->_mc)
        adl_priority(pt->_mc, pt->_pri_eff);
}

void part_set_pan(Part *pt, int8_t pan)
{
    pt->_pan = pan;
    pt->_pan_eff = (int8_t)imuse_clamp(pan + pt->_player->_pan, -64, 63);
    part_sendPanPosition(pt, (uint8_t)(pt->_pan_eff + 0x40));
}

void part_set_polyphony(Part *pt, uint8_t val)
{
    if (!g_imuse._newSystem)
        return;
    pt->_polyphony = val;
    if (pt->_mc)
        adl_controlChange(pt->_mc, 17, val);
}

void part_set_transpose(Part *pt, int8_t transpose, int8_t clipRangeLow, int8_t clipRangeHi)
{
    if (g_imuse._game_id == GID_TENTACLE_NOT_HERE && (transpose > 24 || transpose < -24))
        return;

    pt->_transpose = transpose;
    /* The Amiga versions have a signed/unsigned bug (ScummVM's comment); the DOS versions
     * check for -128. */
    pt->_transpose_eff = (int8_t)((g_imuse._soundType != MDT_AMIGA && pt->_transpose == -128) ? 0
        : transpose_clamp(pt->_transpose + pt->_player->_transpose, clipRangeLow, clipRangeHi));
    part_sendTranspose(pt);
}

void part_sustain(Part *pt, int value)
{
    pt->_pedal = (uint8_t)(value != 0);
    if (pt->_mc)
        adl_sustain(pt->_mc, value != 0);
}

void part_modulationWheel(Part *pt, uint8_t value)
{
    pt->_modwheel = value;
    if (pt->_mc)
        adl_modulationWheel(pt->_mc, value);
}

void part_chorusLevel(Part *pt, uint8_t value)
{
    pt->_chorus = value;
    if (pt->_mc)
        adl_chorusLevel(pt->_mc, value);
}

void part_effectLevel(Part *pt, uint8_t value)
{
    pt->_effect_level = value;
    part_sendEffectLevel(pt, value);
}

void part_fix_after_load(Part *pt)
{
    int lim = (g_imuse._game_id == GID_TENTACLE_NOT_HERE || g_imuse._soundType == MDT_AMIGA ||
               imuse_isNativeMT32()) ? 12 : 24;
    part_set_transpose(pt, pt->_transpose, (int8_t)-lim, (int8_t)lim);
    part_volume(pt, pt->_vol);
    part_set_detune(pt, pt->_detune);
    part_set_pri(pt, pt->_pri);
    part_set_pan(pt, pt->_pan);

    if (!g_imuse._dynamicChanAllocation && !pt->_mc && !pt->_percussion) {
        pt->_mc = imuse_allocateChannel(pt->_pri_eff);
        if (!pt->_mc)
            imuse_suspendPart(pt);
    }

    part_sendAll(pt);
}

void part_pitchBendFactor(Part *pt, uint8_t value)
{
    if (value > 12)
        return;
    part_pitchBend(pt, 0);
    pt->_pitchbend_factor = value;
    if (pt->_mc)
        adl_pitchBendFactor(pt->_mc, value);
}

void part_set_onoff(Part *pt, int on)
{
    on = (on != 0);
    if (pt->_on != on) {
        pt->_on = (uint8_t)on;
        if (!on)
            part_off(pt, g_imuse._dynamicChanAllocation);
        if (!pt->_percussion)
            imuse_reallocateMidiChannels();
    }
}

void part_set_instrument_data(Part *pt, const uint8_t *data)
{
    if (g_imuse._soundType == MDT_PCSPK)
        plat_error("Part::set_instrument: a PC speaker instrument (not in the port)");
    else
        instrument_adlib(&pt->_instrument, data);

    if (part_clearToTransmit(pt))
        instrument_send(&pt->_instrument, pt->_mc);
}

void part_load_global_instrument(Part *pt, uint8_t slot)
{
    imuse_copyGlobalInstrument(slot, &pt->_instrument);
    if (part_clearToTransmit(pt))
        instrument_send(&pt->_instrument, pt->_mc);
}

void part_noteOn(Part *pt, uint8_t note, uint8_t velocity)
{
    AdlPart *mc;

    if (!pt->_on)
        return;

    mc = pt->_mc;

    /* DEBUG */
    if (pt->_unassigned_instrument && !pt->_percussion) {
        pt->_unassigned_instrument = 0;
        if (!instrument_isValid(&pt->_instrument))
            return;                   /* "[NN] No instrument specified" */
    }

    if (mc && instrument_isValid(&pt->_instrument)) {
        adl_noteOn(mc, note, velocity);
    } else if (pt->_percussion) {
        mc = adl_getPercussionChannel();
        if (!mc)
            return;

        if (pt->_vol_eff != g_imuse._rhyState.vol)
            adl_volume(mc, pt->_vol_eff);

        if (g_imuse._newSystem) {
            if (pt->_pri_eff != g_imuse._rhyState.prio)
                adl_priority(mc, pt->_pri_eff);
            if (pt->_polyphony != g_imuse._rhyState.poly)
                adl_controlChange(mc, 17, pt->_polyphony);

        } else if ((note < 35) && (!imuse_isNativeMT32())) {
            note = gmRhythmMap[note];
        }

        g_imuse._rhyState.vol = pt->_vol_eff;
        g_imuse._rhyState.poly = pt->_polyphony;
        g_imuse._rhyState.prio = pt->_pri_eff;

        adl_noteOn(mc, note, velocity);
    }
}

void part_noteOff(Part *pt, uint8_t note)
{
    AdlPart *mc;

    if (!pt->_on)
        return;

    mc = pt->_mc;
    if (mc) {
        adl_noteOff(mc, note);
    } else if (pt->_percussion) {
        mc = adl_getPercussionChannel();
        if (mc)
            adl_noteOff(mc, note);
    }
}

void part_init(Part *pt, int useNativeMT32)
{
    pt->_player = 0;
    pt->_next = 0;
    pt->_prev = 0;
    pt->_mc = 0;
    pt->_instrument._nativeMT32Device = (uint8_t)(useNativeMT32 != 0);   /* setNativeMT32Mode */
}

void part_setup(Part *pt, Player *player)
{
    pt->_player = player;

    pt->_percussion = (uint8_t)(player->_isMIDI && pt->_chan == 9);
    pt->_on = 1;
    pt->_pri_eff = player->_priority;
    pt->_pri = 0;
    pt->_vol = 127;
    pt->_vol_eff = player->_vol_eff;
    pt->_pan = (int8_t)imuse_clamp(player->_pan, -64, 63);
    pt->_transpose_eff = player->_transpose;
    pt->_transpose = 0;
    pt->_detune = 0;
    pt->_detune_eff = player->_detune;
    pt->_pitchbend_factor = 2;
    pt->_volControlSensitivity = 127;
    pt->_polyphony = 1;
    pt->_pitchbend = 0;
    pt->_effect_level = imuse_isNativeMT32() ? 127 : 64;
    instrument_clear(&pt->_instrument);
    pt->_unassigned_instrument = 1;
    pt->_chorus = 0;
    pt->_modwheel = 0;
    pt->_bank = 0;
    pt->_pedal = 0;
    pt->_mc = 0;
}

void part_uninit(Part *pt)
{
    if (!pt->_player)
        return;
    part_off(pt, 0);
    if (pt->_mc && !imuse_reassignChannelAndResumePart(pt->_mc))
        adl_release(pt->_mc);
    pt->_mc = 0;
    player_removePart(pt->_player, pt);
    imuse_removeSuspendedPart(pt);
    pt->_player = 0;
}

void part_off(Part *pt, int releaseChannel)
{
    if (pt->_mc) {
        adl_sustain(pt->_mc, 0);
        adl_allNotesOff(pt->_mc);
        if (!releaseChannel)
            return;
        adl_release(pt->_mc);
        pt->_mc = 0;
    }
}

int part_clearToTransmit(Part *pt)
{
    if (pt->_mc)
        return 1;
    if (instrument_isValid(&pt->_instrument))
        imuse_reallocateMidiChannels();
    return 0;
}

void part_sendAll(Part *pt)
{
    if (!part_clearToTransmit(pt))
        return;

    adl_pitchBendFactor(pt->_mc, pt->_pitchbend_factor);
    part_sendTranspose(pt);
    part_sendDetune(pt);
    part_sendPitchBend(pt);
    adl_volume(pt->_mc, pt->_vol_eff);
    adl_sustain(pt->_mc, pt->_pedal);
    adl_modulationWheel(pt->_mc, pt->_modwheel);
    part_sendPanPosition(pt, (uint8_t)(pt->_pan_eff + 0x40));
    part_sendPolyphony(pt);

    if (instrument_isValid(&pt->_instrument))
        instrument_send(&pt->_instrument, pt->_mc);

    /* We need to send the effect level after setting up the instrument otherwise the reverb
     * setting for MT-32 will be overwritten. */
    part_sendEffectLevel(pt, pt->_effect_level);

    adl_chorusLevel(pt->_mc, pt->_chorus);
    adl_priority(pt->_mc, pt->_pri_eff);
}

static void part_sendPitchBend(Part *pt)
{
    if (g_imuse._newSystem && !pt->_pitchbend_factor) {
        part_sendVolumeFade(pt);
        return;
    }

    if (pt->_mc)
        adl_pitchBend(pt->_mc, pt->_pitchbend);
}

static void part_sendVolume(Part *pt, int8_t fadeModifier)
{
    uint16_t vol = (uint16_t)((pt->_vol + fadeModifier + 1) * pt->_player->_vol_eff);

    if (g_imuse._newSystem)
        vol = (uint16_t)((vol * (pt->_volControlSensitivity + 1)) >> 7);

    pt->_vol_eff = (uint8_t)(vol >> 7);

    if (pt->_mc)
        adl_volume(pt->_mc, pt->_vol_eff);
}

static void part_sendVolumeFade(Part *pt)
{
    int16_t fadeModifier = (int16_t)(((((pt->_pitchbend >= 0) ? 127 - pt->_vol : pt->_vol) + 1)
                                      * pt->_pitchbend) >> 7);
    part_sendVolume(pt, (int8_t)fadeModifier);
}

static void part_sendTranspose(Part *pt)
{
    if (!pt->_mc)
        return;

    adl_transpose(pt->_mc, pt->_transpose_eff);
}

static void part_sendDetune(Part *pt)
{
    if (!pt->_mc)
        return;

    adl_detune(pt->_mc, pt->_detune_eff);
}

void part_programChange(Part *pt, uint8_t value)
{
    pt->_bank = 0;
    instrument_program(&pt->_instrument, value, 0, pt->_player->_isMT32);
    if (part_clearToTransmit(pt))
        instrument_send(&pt->_instrument, pt->_mc);
}

void part_set_instrument_b(Part *pt, unsigned b)
{
    pt->_bank = (uint8_t)(b >> 8);

    /* Indy4 and Monkey2 Macintosh versions always use the second bank for sound effects here. */
    if (g_imuse._soundType == MDT_MACINTOSH &&
        (g_imuse._game_id == GID_MONKEY2_NOT_HERE || g_imuse._game_id == GID_INDY4))
        pt->_bank = 1;

    instrument_program(&pt->_instrument, (uint8_t)b, pt->_bank, pt->_player->_isMT32);

    if (part_clearToTransmit(pt))
        instrument_send(&pt->_instrument, pt->_mc);
}

void part_allNotesOff(Part *pt)
{
    if (!pt->_mc)
        return;
    adl_allNotesOff(pt->_mc);
}

static void part_sendPanPosition(Part *pt, uint8_t value)
{
    if (!pt->_mc)
        return;

    /* As described in bug report #1849 "MI2: Minor problems in native MT-32 mode" the original
     * iMuse MT-32 driver did revert the panning. */
    if (imuse_isNativeMT32())
        value = (uint8_t)(127 - value);

    adl_panPosition(pt->_mc, value);
}

static void part_sendEffectLevel(Part *pt, uint8_t value)
{
    if (!pt->_mc)
        return;
    adl_effectLevel(pt->_mc, value);
}

static void part_sendPolyphony(Part *pt)
{
    if (!pt->_mc || !g_imuse._newSystem)
        return;
    adl_controlChange(pt->_mc, 17, pt->_polyphony);
}

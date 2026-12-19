/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * imuse.h - ScummVM's iMUSE (engines/scumm/imuse/imuse_internal.h, imuse.h, instrument.h),
 * the MIDI parser (audio/midiparser.h, midiparser_smf.h) and the AdLib MIDI driver
 * (audio/adlib.cpp, MidiDriver_ADLIB, OPL2 mode), in C.
 *
 * Four modules, one per ScummVM file group:
 *   imuse.c         IMuseInternal (imuse.cpp), Instrument (instrument.cpp: program and AdLib
 *                   instruments), the SCUMM sysex handler (sysex_scumm.cpp)
 *   imuse_player.c  Player (imuse_player.cpp), Part (imuse_part.cpp)
 *   midiparser.c    MidiParser + MidiParser_SMF (audio/midiparser.cpp, midiparser_smf.cpp)
 *   adlib.c         MidiDriver_ADLIB, AdLibPart, AdLibPercussionChannel (audio/adlib.cpp)
 *
 * What the C leaves out, because the port has one configuration:
 *   - one MIDI driver, the AdLib one (ScummVM: _midi_adlib; _midi_native is null with
 *     music_driver=adlib), so a "MidiDriver *" becomes implicit: functions that took one
 *     drop the argument, and comparisons of drivers are always true;
 *   - the OPL2 mode of the driver only (OPL3 is Sam & Max's choice in ScummVM, and the
 *     Jaguar's chip is an OPL2), the SMF parser only (every FOA ADL chunk is SMF format 2);
 *   - the Roland, PC speaker and Mac instrument kinds, the Amiga/Towns/Mac drivers.
 * Method names stay ScummVM's, prefixed by the class: Player::setVolume -> player_setVolume,
 * Part::set_pan -> part_set_pan, IMuseInternal::allocate_part -> imuse_allocate_part,
 * MidiParser::jumpToTick -> mp_jumpToTick, AdLibPart::noteOn -> adl_noteOn.
 * Struct members keep ScummVM's names, underscores included, so the C reads against the C++.
 */
#ifndef IMUSE_H
#define IMUSE_H

#include "scumm.h"                       /* Ser, plat_error, the resources */

typedef struct Player Player;
typedef struct Part Part;
typedef struct Instrument Instrument;
typedef struct MidiParser MidiParser;   /* private to midiparser.c */
typedef struct AdlPart AdlPart;         /* MidiChannel: private to adlib.c */


/* --- constants (imuse_internal.h) ---------------------------------------------------------- */
#define TICKS_PER_BEAT 480

/* The port's: the music driver's per-tick arithmetic takes the 68000's short multiplies and
 * divides whenever they give the same result (arith.h). */
#include "arith.h"

#define TRIGGER_ID 0
#define COMMAND_ID 1
#define MUS_REDUCTION_TIMER_TICKS 16667 /* 60 Hz */
#define IMUSE_SYSEX_ID 0x7D
#define IMUSE_PLAYERS 8
#define IMUSE_PARTS 32

/* MidiDriver flags (audio/mididrv.h), for _soundType */
#define MDT_NONE   0
#define MDT_ADLIB  (1 << 3)

/* MidiDriver controller numbers (audio/mididrv.h) */
#define MIDI_CONTROLLER_BANK_SELECT_MSB 0x00
#define MIDI_CONTROLLER_MODULATION      0x01
#define MIDI_CONTROLLER_DATA_ENTRY_MSB  0x06
#define MIDI_CONTROLLER_VOLUME          0x07
#define MIDI_CONTROLLER_PANNING         0x0A
#define MIDI_CONTROLLER_EXPRESSION      0x0B
#define MIDI_CONTROLLER_BANK_SELECT_LSB 0x20
#define MIDI_CONTROLLER_DATA_ENTRY_LSB  0x26
#define MIDI_CONTROLLER_SUSTAIN         0x40
#define MIDI_CONTROLLER_REVERB          0x5B
#define MIDI_CONTROLLER_CHORUS          0x5D
#define MIDI_CONTROLLER_RPN_LSB         0x64
#define MIDI_CONTROLLER_RPN_MSB         0x65
#define MIDI_CONTROLLER_ALL_SOUND_OFF   0x78
#define MIDI_CONTROLLER_RESET_ALL_CONTROLLERS 0x79
#define MIDI_CONTROLLER_ALL_NOTES_OFF   0x7B
#define MIDI_RHYTHM_CHANNEL 9

/* the GM <-> MT-32 program maps (audio/mididrv.cpp) */
extern const uint8_t mididrv_mt32ToGm[128];
extern const uint8_t mididrv_gmToMt32[128];

/* helpers (imuse_internal.h) */
static inline int imuse_clamp(int val, int min, int max)
{
    if (val < min)
        return min;
    if (val > max)
        return max;
    return val;
}
static inline int transpose_clamp(int a, int b, int c)
{
    if (b > a)
        a += (b - a + 11) / 12 * 12;
    if (c < a)
        a -= (a - c + 11) / 12 * 12;
    return a;
}

/* --- Instrument (instrument.h / instrument.cpp), in imuse.c -------------------------------- */
enum { itNone = 0, itProgram = 1, itAdLib = 2, itRoland = 3, itPcSpk = 4, itMacDeprecated = 5 };
#define ADLIB_INSTRUMENT_SIZE 30         /* Instrument_AdLib::AdLibInstrument, packed */
struct Instrument {
    uint8_t _type;
    uint8_t _nativeMT32Device;
    union {
        struct { uint8_t _program, _bank, _soundTypeMT32, _nativeMT32Device; } prog;
        uint8_t adlib[ADLIB_INSTRUMENT_SIZE];
    } u;
};
void instrument_clear(Instrument *ins);
void instrument_copy_to(const Instrument *ins, Instrument *dest);
void instrument_program(Instrument *ins, uint8_t program, uint8_t bank, int mt32SoundType);
void instrument_adlib(Instrument *ins, const uint8_t *instrument);
int  instrument_isValid(const Instrument *ins);
void instrument_send(const Instrument *ins, AdlPart *mc);
void instrument_saveLoad(Ser *s, Instrument *ins);

/* --- small structs (imuse_internal.h) ------------------------------------------------------ */
typedef struct HookDatas {
    uint8_t _jump[2];
    uint8_t _transpose;
    uint8_t _part_onoff[16];
    uint8_t _part_volume[16];
    uint8_t _part_program[16];
    uint8_t _part_transpose[16];
} HookDatas;
void hook_reset(HookDatas *h);
int  hook_query_param(HookDatas *h, int param, uint8_t chan);
int  hook_set(HookDatas *h, uint8_t cls, uint8_t value, uint8_t chan);

enum { pfVolume = 1, pfTranspose = 3, pfSpeed = 4 };
typedef struct ParameterFader {
    int param;
    int8_t dir;
    int16_t incr;
    uint16_t ifrac;
    uint16_t irem;
    uint16_t ttime;
    uint16_t cntdwn;
    int16_t state;
} ParameterFader;

typedef struct DeferredCommand {
    uint32_t time_left;
    int a, b, c, d, e, f;
} DeferredCommand;

typedef struct ImTrigger {
    int sound;
    uint8_t id;
    uint16_t expire;
    int command[8];
} ImTrigger;

typedef struct CommandQueue {
    uint16_t array[8];
} CommandQueue;

/* --- Player (imuse_player.cpp), in imuse_player.c ------------------------------------------ */
enum { kParserTypeNone = 0, kParserTypeRO, kParserTypeXMI, kParserTypeSMF };
struct Player {
    MidiParser *_parser;        /* from midiparser.c's pool, as ScummVM's new / delete */
    int _parserType;
    Part *_parts;
    uint8_t _active;
    uint8_t _scanning;
    int _id;
    uint8_t _priority;
    uint8_t _volume;
    int8_t _pan;
    int8_t _transpose;
    int16_t _detune;
    int _note_offset;
    uint8_t _vol_eff;
    unsigned _track_index;
    unsigned _loop_to_beat;
    unsigned _loop_from_beat;
    unsigned _loop_counter;
    unsigned _loop_to_tick;
    unsigned _loop_from_tick;
    uint8_t _speed;
    uint8_t _abort;
    uint32_t _transitionTimer;
    uint32_t _music_tick;       /* only for save / load (fixAfterLoad) */
    HookDatas _hook;
    ParameterFader _parameterFaders[4];
    uint8_t _isMIDI;
    uint8_t _isMT32;
    uint8_t _supportsPercussion;
    unsigned _vol_chan;
    uint8_t _midi;              /* MidiDriver *_midi: nonzero = the AdLib driver */
};
/* Player::_active_notes (static, shared by all players) lives in imuse_player.c */
void player_ctor(Player *p);
int  player_addParameterFader(Player *p, int param, int target, int time);
void player_clear(Player *p);
void player_clearLoop(Player *p);
void player_fixAfterLoad(Player *p);
Part *player_getActivePart(Player *p, uint8_t part);
unsigned player_getBeatIndex(Player *p);
int  player_getParam(Player *p, int param, uint8_t chan);
Part *player_getPart(Player *p, uint8_t part);
int  player_isFadingOut(const Player *p);
int  player_jump(Player *p, unsigned track, unsigned beat, unsigned tick);
void player_onTimer(Player *p);
void player_removePart(Player *p, Part *part);
int  player_scan(Player *p, unsigned totrack, unsigned tobeat, unsigned totick);
void player_saveLoad(Ser *s, Player *p);
int  player_setHook(Player *p, uint8_t cls, uint8_t value, uint8_t chan);
void player_setDetune(Player *p, int detune);
void player_setOffsetNote(Player *p, int offset);
int  player_setLoop(Player *p, unsigned count, unsigned tobeat, unsigned totick,
                    unsigned frombeat, unsigned fromtick);
void player_setPan(Player *p, int pan);
void player_setPriority(Player *p, int pri);
void player_setSpeed(Player *p, uint8_t speed);
int  player_setTranspose(Player *p, uint8_t relative, int b);
int  player_setVolume(Player *p, uint8_t vol);
int  player_startSound(Player *p, int sound);
int  player_getMusicTimer(const Player *p);
/* the protected members the SCUMM sysex handler calls */
void player_hook_clear(Player *p);
void player_uninit_parts(Player *p);
void player_part_set_transpose(Player *p, uint8_t chan, uint8_t relative, int8_t b);
void player_maybe_jump(Player *p, uint8_t cmd, unsigned track, unsigned beat, unsigned tick);
void player_maybe_set_transpose(Player *p, const uint8_t *data);
void player_maybe_part_onoff(Player *p, const uint8_t *data);
void player_maybe_set_volume(Player *p, const uint8_t *data);
void player_maybe_set_program(Player *p, const uint8_t *data);
void player_maybe_set_transpose_part(Player *p, const uint8_t *data);
void player_turn_off_pedals(Player *p);
int  player_query_part_param(Player *p, int param, uint8_t chan);
void player_turn_off_parts(Player *p);
void player_play_active_notes(Player *p);
void player_transitionParameters(Player *p);
void player_decode_sysex_bytes(const uint8_t *src, uint8_t *dst, int len);
void sysexHandler_SamNMax(Player *player, const uint8_t *msg, uint16_t len);
int  player_start_seq_sound(Player *p, int sound, int reset_vars);
void player_loadStartParameters(Player *p, int sound);
/* the MidiDriver_BASE interface the parser drives (Player is the parser's driver) */
void     player_send(Player *p, uint32_t b);
void     player_sysEx(Player *p, const uint8_t *msg, uint16_t length);
uint16_t player_sysExNoDelay(Player *p, const uint8_t *msg, uint16_t length);
void     player_metaEvent(Player *p, uint8_t type, const uint8_t *data, uint16_t length);
/* MidiDriver_BASE::stopAllNotes: all notes off (and sustain off) on the 16 channels */
void     player_stopAllNotes(Player *p, int stopSustainedNotes);

/* --- Part (imuse_part.cpp), in imuse_player.c ---------------------------------------------- */
struct Part {
    int _slot;
    Part *_next, *_prev;
    AdlPart *_mc;
    Player *_player;
    int16_t _pitchbend;
    uint8_t _pitchbend_factor;
    uint8_t _volControlSensitivity;
    int8_t _transpose, _transpose_eff;
    uint8_t _vol, _vol_eff;
    int8_t _detune;
    int16_t _detune_eff;
    int8_t _pan, _pan_eff;
    uint8_t _polyphony;
    uint8_t _on;
    uint8_t _modwheel;
    uint8_t _pedal;
    int8_t _pri;
    uint8_t _pri_eff;
    uint8_t _chan;
    uint8_t _effect_level;
    uint8_t _chorus;
    uint8_t _percussion;
    uint8_t _bank;
    Instrument _instrument;
    uint8_t _unassigned_instrument;
};
void part_ctor(Part *pt);
void part_noteOff(Part *pt, uint8_t note);
void part_noteOn(Part *pt, uint8_t note, uint8_t velocity);
void part_programChange(Part *pt, uint8_t value);
void part_pitchBend(Part *pt, int16_t value);
void part_modulationWheel(Part *pt, uint8_t value);
void part_volume(Part *pt, uint8_t value);
void part_volControlSensitivity(Part *pt, uint8_t value);
void part_pitchBendFactor(Part *pt, uint8_t value);
void part_sustain(Part *pt, int value);
void part_effectLevel(Part *pt, uint8_t value);
void part_chorusLevel(Part *pt, uint8_t value);
void part_allNotesOff(Part *pt);
void part_init(Part *pt, int useNativeMT32);
void part_setup(Part *pt, Player *player);
void part_uninit(Part *pt);
void part_off(Part *pt, int releaseChannel);
void part_set_instrument_b(Part *pt, unsigned b);               /* set_instrument(uint) */
void part_set_instrument_data(Part *pt, const uint8_t *data);   /* set_instrument(byte *) */
void part_load_global_instrument(Part *pt, uint8_t b);
void part_set_transpose(Part *pt, int8_t transpose, int8_t clipRangeLow, int8_t clipRangeHi);
void part_set_detune(Part *pt, int8_t detune);
void part_set_pri(Part *pt, int8_t pri);
void part_set_pan(Part *pt, int8_t pan);
void part_set_polyphony(Part *pt, uint8_t val);
void part_set_onoff(Part *pt, int on);
void part_fix_after_load(Part *pt);
void part_sendAll(Part *pt);
int  part_clearToTransmit(Part *pt);
void part_saveLoad(Ser *s, Part *pt);

/* --- IMuseInternal (imuse.cpp), in imuse.c ------------------------------------------------- */
enum { kMThd = 1, kFORM = 2, kMDhd = 4, kMDpg = 8 };
typedef struct RhyState { uint8_t vol, poly, prio; } RhyState;
typedef void (*sysexfunc)(Player *, const uint8_t *, uint16_t);

typedef struct IMuseInternal {
    uint8_t _native_mt32;
    uint8_t _newSystem;
    uint8_t _dynamicChanAllocation;
    int _soundType;
    uint8_t _midi_adlib;            /* the drivers: nonzero = present */
    uint8_t _midi_native;
    uint32_t _game_id;
    sysexfunc _sysex;
    uint8_t _paused;
    uint8_t _initialized;
    int _tempoFactor;
    int _player_limit;
    uint8_t _recycle_players;
    int _musicVolumeReductionTimer;
    unsigned _queue_end, _queue_pos, _queue_sound;
    uint8_t _queue_adding;
    uint8_t _queue_marker;
    uint8_t _queue_cleared;
    uint8_t _master_volume;
    uint8_t _music_volume;
    uint8_t _music_volume_eff;
    uint16_t _trigger_count;
    ImTrigger _snm_triggers[16];
    uint16_t _snm_trigger_index;
    uint16_t _channel_volume[8];
    uint16_t _channel_volume_eff[8];
    uint16_t _volchan_table[8];
    Player _players[IMUSE_PLAYERS];
    Part _parts[IMUSE_PARTS];
    Instrument _global_instruments[32];
    CommandQueue _cmd_queue[64];
    DeferredCommand _deferredCommands[4];
    RhyState _rhyState;
    Part *_waitingPartsQueue[IMUSE_PARTS];  /* Common::Array<Part *> */
    int _waitingPartsCount;
    uint8_t _lowLevelVolumeControl;
} IMuseInternal;
extern IMuseInternal g_imuse;        /* "_se" in Player and Part */

/* what Player and Part call */
const uint8_t *imuse_findStartOfSound(int sound, int ct);   /* ct 0 = (kMThd | kFORM) */
int  imuse_isMT32(int sound);
int  imuse_isMIDI(int sound);
int  imuse_supportsPercussion(int sound);
int  imuse_getBestMidiDriver(int sound);                    /* nonzero = the AdLib driver */
void imuse_handle_marker(unsigned id, uint8_t data);
int  imuse_get_channel_volume(unsigned a);
Part *imuse_allocate_part(uint8_t pri);
int32_t imuse_ImFireAllTriggers(int sound);
AdlPart *imuse_allocateChannel(uint8_t prio);
int  imuse_reassignChannelAndResumePart(AdlPart *mc);
void imuse_suspendPart(Part *part);
void imuse_removeSuspendedPart(Part *part);
void imuse_reallocateMidiChannels(void);
void imuse_setGlobalInstrument(uint8_t slot, const uint8_t *data);
void imuse_copyGlobalInstrument(uint8_t slot, Instrument *dest);
int  imuse_isNativeMT32(void);
int  imuse_stopSound_internal(int sound);
/* the SCUMM sysex handler (sysex_scumm.cpp) */
void sysexHandler_Scumm(Player *player, const uint8_t *msg, uint16_t len);

/* the engine's side (IMuse / MusicEngine), the platform's timer */
void    imuse_init(void);                 /* IMuse::create + initialize, AdLib driver */
void    imuse_on_timer(void);             /* the driver's timer callback (midiTimerCallback) */
void    imuse_startSound(int sound);
void    imuse_stopSound(int sound);
void    imuse_stopAllSounds(void);
int     imuse_getSoundStatus(int sound);
int     imuse_get_sound_active(int sound);
int     imuse_soundInUse(int sound);       /* the cache's: playing or waiting, untraced */
int32_t imuse_doCommand(int numargs, const int *args);
int     imuse_getMusicTimer(void);
void    imuse_setMusicVolume(int vol);
void    imuse_pause(int paused);
void    imuse_saveLoad(Ser *s);
/* the count of the driver's timer callbacks: the clock of the oracle's "OPL cb reg val" and
 * "IMUSE cb ..." lines (tools/scummvm_oracle.patch counts MidiDriver_ADLIB::onTimer calls) */
extern uint32_t g_imuse_cb;
/* the sound's resource as ScummVM's _res->_types[rtSound][sound]._address: the chunk
 * readSoundResource picked for the AdLib (ADL ), or 0 when not loaded (sound.c) */
const uint8_t *sound_resource(int sound);

/* --- MidiParser + MidiParser_SMF (audio/midiparser*.cpp), in midiparser.c ------------------ */
enum {                                   /* MidiParser::property */
    mpAutoLoop = 2, mpSmartJump = 3, mpCenterPitchWheelOnUnload = 4,
    mpSendSustainOffOnNotesOff = 5, mpDisableAllNotesOffMidiEvents = 6,
    mpDisableAutoStartPlayback = 7
};
MidiParser *mp_createParser_SMF(void);   /* MidiParser::createParser_SMF (a pool of 8) */
void     mp_destroy(MidiParser *mp);     /* delete: the destructor's stopPlaying, then free */
int      mp_loadMusic(MidiParser *mp, const uint8_t *data, uint32_t size);
void     mp_unloadMusic(MidiParser *mp);
void     mp_property(MidiParser *mp, int prop, int value);
void     mp_setMidiDriver(MidiParser *mp, Player *driver);   /* 0 = none */
void     mp_setTimerRate(MidiParser *mp, uint32_t rate);
void     mp_setTempo(MidiParser *mp, uint32_t tempo);
void     mp_onTimer(MidiParser *mp);
int      mp_isPlaying(const MidiParser *mp);
int      mp_setTrack(MidiParser *mp, int track);
int      mp_jumpToTick(MidiParser *mp, uint32_t tick, int fireEvents, int stopNotes,
                       int dontSendNoteOn);
uint32_t mp_getPPQN(const MidiParser *mp);
uint32_t mp_getTick(const MidiParser *mp);

/* --- MidiDriver_ADLIB (audio/adlib.cpp), OPL2 mode, in adlib.c ----------------------------- */
#define ADL_CALLBACK_FREQUENCY 250       /* OPL::OPL::kDefaultCallbackFrequency */
#define ADL_BASE_TEMPO (1000000 / ADL_CALLBACK_FREQUENCY)   /* getBaseTempo(): 4000 us */
void     adl_create(void);               /* new MidiDriver_ADLIB: the constructor */
int      adl_open(void);                 /* open() (the constructor first if not yet) */
void     adl_close(void);
uint32_t adl_property(int prop, uint32_t param);
#define ADL_PROP_OLD_ADLIB 2             /* MidiDriver::PROP_OLD_ADLIB */
#define ADL_PROP_SCUMM_OPL3 4            /* MidiDriver::PROP_SCUMM_OPL3 (ignored: OPL2 only) */
void     adl_setTimerCallback(void (*proc)(void));
void     adl_onTimer(void);              /* the platform calls it ADL_CALLBACK_FREQUENCY a second */
AdlPart *adl_allocateChannel(void);
AdlPart *adl_getPercussionChannel(void);
void     adl_send(uint32_t b);           /* MidiDriver_ADLIB::send(uint32) */
/* MidiChannel, on an AdLibPart or the AdLibPercussionChannel */
uint8_t  adl_getNumber(AdlPart *mc);
void     adl_release(AdlPart *mc);
void     adl_noteOff(AdlPart *mc, uint8_t note);
void     adl_noteOn(AdlPart *mc, uint8_t note, uint8_t velocity);
void     adl_programChange(AdlPart *mc, uint8_t program);
void     adl_pitchBend(AdlPart *mc, int16_t bend);
void     adl_controlChange(AdlPart *mc, uint8_t control, uint8_t value);
void     adl_modulationWheel(AdlPart *mc, uint8_t value);
void     adl_volume(AdlPart *mc, uint8_t value);
void     adl_panPosition(AdlPart *mc, uint8_t value);
void     adl_pitchBendFactor(AdlPart *mc, uint8_t value);
void     adl_detune(AdlPart *mc, int16_t value);
void     adl_transpose(AdlPart *mc, int8_t value);
void     adl_priority(AdlPart *mc, uint8_t value);
void     adl_sustain(AdlPart *mc, int value);
void     adl_effectLevel(AdlPart *mc, uint8_t value);
void     adl_chorusLevel(AdlPart *mc, uint8_t value);
void     adl_bankSelect(AdlPart *mc, uint8_t bank);
void     adl_allNotesOff(AdlPart *mc);
void     adl_sysEx_customInstrument(AdlPart *mc, uint32_t type, const uint8_t *instr,
                                    uint32_t dataSize);

/* the platform: one OPL2 register write (scumm.h's plat_opl_write), the timer's mutex */
void plat_opl_write(int reg, int val);
void plat_ad_lock(int on);

#endif

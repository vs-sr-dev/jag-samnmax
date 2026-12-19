/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * midiparser.c - ScummVM's MidiParser (audio/midiparser.cpp, midiparser.h) and MidiParser_SMF
 * (audio/midiparser_smf.cpp), merged into one parser type: the SMF one, the only kind iMUSE
 * meets in FOA's ADL chunks (SMF format 2; formats 0 and 1 work too).  The virtuals resolve
 * as they do for a MidiParser_SMF: parseNextEvent and loadMusic are the SMF class's, the rest
 * the base's (onTrackStart is empty, readDelta is the standard VLQ).
 *
 * The parser's driver is an iMUSE Player (imuse.h): MidiDriver_BASE::send, sysExNoDelay,
 * metaEvent and stopAllNotes become player_send, player_sysExNoDelay, player_metaEvent and
 * player_stopAllNotes; isReady() is always true.  The parser is created with source -1, so
 * the "send with a source" branches reduce to the plain send, as in ScummVM.
 *
 * Left out: determineDataSize (streams), the other parser formats (XMIDI, QT, HMP).
 * Sizes: ScummVM keeps _tracks[120][35]; here MP_MAX_TRACKS x MP_MAX_SUBTRACKS, and a file
 * that needs more stops with plat_error (never a silent truncation).  The parsers come from
 * a static pool of 8, one per iMUSE player (createParser_SMF / delete).
 * ScummVM's warning() calls are kept as MP_WARNING, which prints nothing: in ScummVM they go
 * to the console, not to the trace.
 */
#include <string.h>
#include "imuse.h"

#define MP_MAX_TRACKS 16
#define MP_MAX_SUBTRACKS 8
#define MP_POOL 8
#define MP_HANGING_NOTES 32
#define MP_WARNING(msg) ((void)0)


/* Tracker::SubtrackStatus */
typedef struct SubtrackStatus {
    const uint8_t *_playPos;
    uint32_t _lastEventTime;
    uint32_t _lastEventTick;
    uint8_t _runningStatus;
} SubtrackStatus;

/* Tracker */
typedef struct Tracker {
    uint32_t _playTime;
    uint32_t _playTick;
    uint32_t _lastEventTime;
    uint32_t _lastEventTick;
    SubtrackStatus _subtracks[MP_MAX_SUBTRACKS];
} Tracker;

/* EventInfo: the same union as ScummVM's (basic.param1 shares its byte with ext.type) */
typedef struct EventInfo {
    const uint8_t *start;
    uint8_t subtrack;
    uint32_t delta;
    uint8_t event;
    union {
        struct {
            uint8_t param1;
            uint8_t param2;
        } basic;
        struct {
            uint8_t type;
            const uint8_t *data;
        } ext;
    } u;
    uint32_t length;
    uint8_t loop;
    uint8_t noop;
} EventInfo;

/* NoteTimer */
typedef struct NoteTimer {
    uint8_t channel;
    uint8_t note;
    uint32_t timeLeft;
} NoteTimer;

struct MidiParser {
    uint8_t _inUse;                       /* the pool's slot */
    uint16_t _activeNotes[128];
    NoteTimer _hangingNotes[MP_HANGING_NOTES];
    uint8_t _hangingNotesCount;
    Player *_driver;
    uint32_t _timerRate;
    uint32_t _ppqn;
    uint32_t _tempo;
    uint32_t _psecPerTick;
    uint32_t _sysExDelay;
    uint8_t _autoLoop;
    uint32_t _loopStartPoint;
    uint32_t _loopEndPoint;
    uint32_t _loopStartPointMs;
    uint32_t _loopEndPointMs;
    uint8_t _smartJump;
    uint8_t _centerPitchWheelOnUnload;
    uint8_t _sendSustainOffOnNotesOff;
    uint8_t _disableAllNotesOffMidiEvents;
    uint8_t _disableAutoStartPlayback;
    const uint8_t *_tracks[MP_MAX_TRACKS][MP_MAX_SUBTRACKS];
    uint8_t _numTracks;
    uint8_t _numSubtracks[MP_MAX_TRACKS];
    uint8_t _activeTrack;
    Tracker _position;
    EventInfo *_nextEvent;
    EventInfo _nextSubtrackEvents[MP_MAX_SUBTRACKS];
    uint8_t _abortParse;
    uint8_t _jumpingToTick;
    uint8_t _doParse;
    uint8_t _pause;
    int8_t _source;
};

static MidiParser pool[MP_POOL];

/* --- Tracker, EventInfo helpers (midiparser.h) --------------------------------------------- */
static void tracker_clear(Tracker *t)
{
    int i;
    t->_playTime = 0;
    t->_playTick = 0;
    t->_lastEventTime = 0;
    t->_lastEventTick = 0;
    for (i = 0; i < MP_MAX_SUBTRACKS; i++) {
        t->_subtracks[i]._playPos = 0;
        t->_subtracks[i]._lastEventTime = 0;
        t->_subtracks[i]._lastEventTick = 0;
        t->_subtracks[i]._runningStatus = 0;
    }
}

static int tracker_isTrackingAny(const Tracker *t)
{
    int i;
    for (i = 0; i < MP_MAX_SUBTRACKS; i++)
        if (t->_subtracks[i]._playPos != 0)
            return 1;
    return 0;
}

static int tracker_isTracking(const Tracker *t, uint8_t subtrack)
{
    if (subtrack >= MP_MAX_SUBTRACKS)
        plat_error("MidiParser: subtrack out of range");
    return t->_subtracks[subtrack]._playPos != 0;
}

static void tracker_stopTrackingAll(Tracker *t)
{
    int i;
    for (i = 0; i < MP_MAX_SUBTRACKS; i++)
        t->_subtracks[i]._playPos = 0;
}

static void tracker_stopTracking(Tracker *t, uint8_t subtrack)
{
    if (subtrack >= MP_MAX_SUBTRACKS)
        plat_error("MidiParser: subtrack out of range");
    t->_subtracks[subtrack]._playPos = 0;
}

static void eventinfo_clear(EventInfo *e)
{
    e->start = 0;
    e->delta = 0;
    e->event = 0;
    e->u.basic.param1 = 0;
    e->u.basic.param2 = 0;
    e->u.ext.type = 0;
    e->u.ext.data = 0;
    e->length = 0;
    e->loop = 0;
    e->noop = 0;
}

static uint8_t ev_channel(const EventInfo *e) { return e->event & 0x0F; }
static uint8_t ev_command(const EventInfo *e) { return e->event >> 4; }

/* forward */
static void parseNextEvent(MidiParser *mp, EventInfo *info);
static void determineNextEvent(MidiParser *mp);
static int  processEvent(MidiParser *mp, const EventInfo *info, int fireEvents);
static void allNotesOff(MidiParser *mp);
static void hangAllActiveNotes(MidiParser *mp);
static void stopPlaying(MidiParser *mp);
static void clearLoopSection(MidiParser *mp);

/* --- MidiParser::MidiParser ---------------------------------------------------------------- */
static void mp_ctor(MidiParser *mp, int8_t source)
{
    int i;
    memset(mp, 0, sizeof(*mp));
    mp->_inUse = 1;
    mp->_source = source;
    mp->_hangingNotesCount = 0;
    mp->_driver = 0;
    mp->_timerRate = 0x4A0000;
    mp->_ppqn = 96;
    mp->_tempo = 500000;
    mp->_psecPerTick = 5208;            /* 500000 / 96 */
    mp->_sysExDelay = 0;
    mp->_autoLoop = 0;
    mp->_smartJump = 0;
    mp->_centerPitchWheelOnUnload = 0;
    mp->_sendSustainOffOnNotesOff = 0;
    mp->_disableAllNotesOffMidiEvents = 0;
    mp->_disableAutoStartPlayback = 0;
    mp->_loopStartPoint = 0xFFFFFFFF;
    mp->_loopEndPoint = 0xFFFFFFFF;
    mp->_loopStartPointMs = 0xFFFFFFFF;
    mp->_loopEndPointMs = 0xFFFFFFFF;
    mp->_numTracks = 0;
    mp->_activeTrack = 255;
    mp->_abortParse = 0;
    mp->_jumpingToTick = 0;
    mp->_doParse = 1;
    mp->_pause = 0;
    memset(mp->_activeNotes, 0, sizeof(mp->_activeNotes));
    memset(mp->_tracks, 0, sizeof(mp->_tracks));
    memset(mp->_numSubtracks, 1, sizeof(mp->_numSubtracks));
    for (i = 0; i < MP_HANGING_NOTES; i++) {
        mp->_hangingNotes[i].channel = 0;
        mp->_hangingNotes[i].note = 0;
        mp->_hangingNotes[i].timeLeft = 0;
    }
    tracker_clear(&mp->_position);
    for (i = 0; i < MP_MAX_SUBTRACKS; i++) {
        eventinfo_clear(&mp->_nextSubtrackEvents[i]);
        mp->_nextSubtrackEvents[i].subtrack = (uint8_t)i;
    }
    mp->_nextEvent = &mp->_nextSubtrackEvents[0];
}

/* MidiParser::createParser_SMF (source -1) */
MidiParser *mp_createParser_SMF(void)
{
    int i;
    for (i = 0; i < MP_POOL; i++) {
        if (!pool[i]._inUse) {
            mp_ctor(&pool[i], -1);
            return &pool[i];
        }
    }
    plat_error("MidiParser: no free parser in the pool");
    return 0;
}

/* delete parser: ~MidiParser() { stopPlaying(); } */
void mp_destroy(MidiParser *mp)
{
    if (!mp)
        return;
    stopPlaying(mp);
    mp->_inUse = 0;
}

void mp_property(MidiParser *mp, int prop, int value)
{
    switch (prop) {
    case mpAutoLoop:
        mp->_autoLoop = (value != 0);
        break;
    case mpSmartJump:
        mp->_smartJump = (value != 0);
        break;
    case mpCenterPitchWheelOnUnload:
        mp->_centerPitchWheelOnUnload = (value != 0);
        break;
    case mpSendSustainOffOnNotesOff:
        mp->_sendSustainOffOnNotesOff = (value != 0);
        break;
    case mpDisableAllNotesOffMidiEvents:
        mp->_disableAllNotesOffMidiEvents = (value != 0);
        break;
    case mpDisableAutoStartPlayback:
        mp->_disableAutoStartPlayback = (value != 0);
        break;
    default:
        break;
    }
}

void mp_setMidiDriver(MidiParser *mp, Player *driver)
{
    mp->_driver = driver;
}

void mp_setTimerRate(MidiParser *mp, uint32_t rate)
{
    mp->_timerRate = rate;
}

/* MidiParser::sendToDriver: _source is -1, so the plain send */
static void sendToDriver(MidiParser *mp, uint32_t b)
{
    APUSH(AP_EVENTS);
    player_send(mp->_driver, b);
    APOP();
}

static void sendToDriver3(MidiParser *mp, uint8_t status, uint8_t firstOp, uint8_t secondOp)
{
    sendToDriver(mp, status | ((uint32_t)firstOp << 8) | ((uint32_t)secondOp << 16));
}

static void sendMetaEventToDriver(MidiParser *mp, uint8_t type, const uint8_t *data,
                                  uint16_t length)
{
    player_metaEvent(mp->_driver, type, data, length);
}

void mp_setTempo(MidiParser *mp, uint32_t tempo)
{
    mp->_tempo = tempo;
    if (mp->_ppqn)
        mp->_psecPerTick = (tempo + (mp->_ppqn >> 2)) / mp->_ppqn;
}

/* MidiParser::readVLQ: the conventional (SMF) variable length quantity */
static uint32_t readVLQ(const uint8_t **data)
{
    uint8_t str;
    uint32_t value = 0;
    int i;

    for (i = 0; i < 4; ++i) {
        str = (*data)[0];
        ++*data;
        value = (value << 7) | (str & 0x7F);
        if (!(str & 0x80))
            break;
    }
    return value;
}

static void activeNote(MidiParser *mp, uint8_t channel, uint8_t note, int active)
{
    NoteTimer *ptr;
    int i;

    if (note >= 128 || channel >= 16)
        return;

    if (active)
        mp->_activeNotes[note] |= (uint16_t)(1 << channel);
    else
        mp->_activeNotes[note] &= (uint16_t)~(1 << channel);

    /* See if there are hanging notes that we can cancel */
    ptr = mp->_hangingNotes;
    for (i = MP_HANGING_NOTES; i; --i, ++ptr) {
        if (ptr->channel == channel && ptr->note == note && ptr->timeLeft) {
            ptr->timeLeft = 0;
            --mp->_hangingNotesCount;
            break;
        }
    }
}

static void hangingNote(MidiParser *mp, uint8_t channel, uint8_t note, uint32_t timeLeft,
                        int recycle)
{
    NoteTimer *best = 0;
    NoteTimer *ptr = mp->_hangingNotes;
    int i;

    if (mp->_hangingNotesCount >= MP_HANGING_NOTES) {
        MP_WARNING("MidiParser::hangingNote(): Exceeded polyphony");
        return;
    }

    for (i = MP_HANGING_NOTES; i; --i, ++ptr) {
        if (ptr->channel == channel && ptr->note == note) {
            if (ptr->timeLeft && ptr->timeLeft < timeLeft && recycle)
                return;
            best = ptr;
            if (ptr->timeLeft) {
                if (recycle)
                    sendToDriver3(mp, 0x80 | channel, note, 0);
                --mp->_hangingNotesCount;
            }
            break;
        } else if (!best && ptr->timeLeft == 0) {
            best = ptr;
        }
    }

    /* Occasionally we might get a zero or negative note length, if the note should be
     * turned on and off in the same iteration: set it to 1, turned off next cycle. */
    if (!timeLeft || (timeLeft & 0x80000000))
        timeLeft = 1;

    if (best) {
        best->channel = channel;
        best->note = note;
        best->timeLeft = timeLeft;
        ++mp->_hangingNotesCount;
    } else {
        MP_WARNING("MidiParser::hangingNote(): Internal error");
    }
}

static void rebaseTracking(MidiParser *mp)
{
    uint32_t earliestLastEventTick = 0xFFFFFFFF;
    int earliestLastEventTickSubtrack = -1;
    uint32_t earliestLastEventTime;
    Tracker *pos = &mp->_position;
    int i;

    for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++) {
        if (tracker_isTracking(pos, (uint8_t)i) &&
            pos->_subtracks[i]._lastEventTick < earliestLastEventTick) {
            earliestLastEventTick = pos->_subtracks[i]._lastEventTick;
            earliestLastEventTickSubtrack = i;
        }
    }
    if (earliestLastEventTickSubtrack == -1)
        return;                                     /* Shouldn't happen */
    earliestLastEventTime = pos->_subtracks[earliestLastEventTickSubtrack]._lastEventTime;

    /* Subtract the same value from all time and tick values to keep a common timebase. */
    for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++) {
        if (tracker_isTracking(pos, (uint8_t)i)) {
            if (pos->_subtracks[i]._lastEventTime >= earliestLastEventTime)
                pos->_subtracks[i]._lastEventTime -= earliestLastEventTime;
            else
                pos->_subtracks[i]._lastEventTime = 0;
            pos->_subtracks[i]._lastEventTick -= earliestLastEventTick;
        }
    }
    if (pos->_playTime >= earliestLastEventTime)
        pos->_playTime -= earliestLastEventTime;
    else
        pos->_playTime = 0;
    if (pos->_lastEventTime >= earliestLastEventTime)
        pos->_lastEventTime -= earliestLastEventTime;
    else
        pos->_lastEventTime = 0;
    pos->_playTick -= earliestLastEventTick;
    pos->_lastEventTick -= earliestLastEventTick;
}

static void mp_onTimerParse(MidiParser *mp) __attribute__((noinline));

/* MidiParser::onTimer.  The port's: the checks that end it at once are here, the parsing in
 * mp_onTimerParse: on the 68000 its prologue saves eleven registers, every tick, every
 * parser (session 4) */
void mp_onTimer(MidiParser *mp)
{
    /* The SysEx delay can be decreased whenever time passes, even if the parser does not
     * parse events. */
    mp->_sysExDelay -= (mp->_sysExDelay > mp->_timerRate) ? mp->_timerRate : mp->_sysExDelay;

    if (!tracker_isTrackingAny(&mp->_position) || !mp->_driver || !mp->_doParse || mp->_pause)
        return;                                     /* (isReady() is always true) */
    mp_onTimerParse(mp);
}

static void mp_onTimerParse(MidiParser *mp)
{
    uint32_t endTime;
    uint32_t eventTime;
    uint32_t eventTick;
    int loopEvent;

    mp->_abortParse = 0;
    endTime = mp->_position._playTime + mp->_timerRate;

    /* Scan our hanging notes for any that should be turned off. */
    if (mp->_hangingNotesCount) {
        NoteTimer *ptr = &mp->_hangingNotes[0];
        int i;
        for (i = MP_HANGING_NOTES; i; --i, ++ptr) {
            if (ptr->timeLeft) {
                if (ptr->timeLeft <= mp->_timerRate) {
                    sendToDriver3(mp, 0x80 | ptr->channel, ptr->note, 0);
                    ptr->timeLeft = 0;
                    --mp->_hangingNotesCount;
                } else {
                    ptr->timeLeft -= mp->_timerRate;
                }
            }
        }
    }

    loopEvent = 0;
    while (!mp->_abortParse) {
        EventInfo *info = mp->_nextEvent;
        uint8_t subtrack = info->subtrack;

        eventTick = mp->_position._subtracks[subtrack]._lastEventTick + info->delta;
        eventTime = mp->_position._lastEventTime +
                    ar_mulu(eventTick - mp->_position._lastEventTick, mp->_psecPerTick);

        if (mp->_loopStartPoint == 0xFFFFFFFF && mp->_loopStartPointMs != 0xFFFFFFFF &&
            eventTime >= mp->_loopStartPointMs) {
            mp->_loopStartPoint = eventTick;
        }

        if (mp->_loopStartPoint != 0xFFFFFFFF && mp->_loopEndPoint != 0) {
            uint32_t endTick = (endTime - mp->_position._lastEventTime) / mp->_psecPerTick +
                               mp->_position._lastEventTick;

            if ((mp->_loopEndPoint != 0xFFFFFFFF && eventTick > mp->_loopEndPoint &&
                 endTick > mp->_loopEndPoint) ||
                (eventTime > mp->_loopEndPointMs && endTime > mp->_loopEndPointMs)) {
                /* Loop */
                mp_jumpToTick(mp, mp->_loopStartPoint, 0, 1, 0);
                mp->_abortParse = 1;
                break;
            }
        }

        if (eventTime > endTime)
            break;

        if (!info->noop) {
            /* Process the next info. */
            if (info->event < 0x80) {
                MP_WARNING("Bad command or running status");
                tracker_stopTrackingAll(&mp->_position);
                return;
            }

            if (ev_command(info) == 0x8) {
                activeNote(mp, ev_channel(info), info->u.basic.param1, 0);
            } else if (ev_command(info) == 0x9) {
                if (info->length > 0)
                    hangingNote(mp, ev_channel(info), info->u.basic.param1,
                                info->length * mp->_psecPerTick - (endTime - eventTime), 1);
                else
                    activeNote(mp, ev_channel(info), info->u.basic.param1, 1);
            }

            /* Player::metaEvent() in SCUMM will delete the parser object, so return
             * immediately if that might have happened. */
            if (!processEvent(mp, info, 1))
                return;
        }

        loopEvent |= info->loop;

        if (!mp->_abortParse) {
            mp->_position._playTime = eventTime;
            mp->_position._lastEventTime = eventTime;
            mp->_position._subtracks[subtrack]._lastEventTime = eventTime;

            mp->_position._playTick = eventTick;
            mp->_position._lastEventTick = eventTick;
            mp->_position._subtracks[subtrack]._lastEventTick = eventTick;

            if (tracker_isTracking(&mp->_position, subtrack))
                parseNextEvent(mp, &mp->_nextSubtrackEvents[subtrack]);
            determineNextEvent(mp);
        }
    }

    if (!mp->_abortParse) {
        mp->_position._playTime = endTime;
        mp->_position._playTick = ar_divu(endTime - mp->_position._lastEventTime,
                                          mp->_psecPerTick) + mp->_position._lastEventTick;
        if (loopEvent) {
            /* One of the processed events has looped (part of) the MIDI data: reset the
             * tracker's time and tick values so that they never overflow. */
            rebaseTracking(mp);
        }
    }
}

static void determineNextEvent(MidiParser *mp)
{
    uint32_t lowestNextEventTick = 0xFFFFFFFF;
    int lowestNextEventTickSubtrack = -1;
    int i;
    for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++) {
        if (tracker_isTracking(&mp->_position, (uint8_t)i)) {
            uint32_t subtrackNextEventTick = mp->_position._subtracks[i]._lastEventTick +
                                             mp->_nextSubtrackEvents[i].delta;
            if (subtrackNextEventTick < lowestNextEventTick) {
                lowestNextEventTick = subtrackNextEventTick;
                lowestNextEventTickSubtrack = i;
            }
        }
    }
    mp->_nextEvent = &mp->_nextSubtrackEvents[lowestNextEventTickSubtrack >= 0 ?
                                              lowestNextEventTickSubtrack : 0];
}

/* MidiParser::processEvent (fireEvents defaults to true) */
static int processEvent(MidiParser *mp, const EventInfo *info, int fireEvents)
{
    if (info->event == 0xF0) {
        /* SysEx event: a trailing 0xF7 is removed */
        if (fireEvents) {
            uint16_t delay;
            if (mp->_sysExDelay > 0)
                /* Don't process this event if the delay from the previous SysEx hasn't
                 * passed yet. */
                return 0;

            if (info->u.ext.data[info->length - 1] == 0xF7)
                delay = player_sysExNoDelay(mp->_driver, info->u.ext.data,
                                            (uint16_t)((uint16_t)info->length - 1));
            else
                delay = player_sysExNoDelay(mp->_driver, info->u.ext.data,
                                            (uint16_t)info->length);

            /* the delay in microseconds, so that the next SysEx waits if necessary */
            mp->_sysExDelay = (uint32_t)delay * 1000;
        }
    } else if (info->event == 0xFF) {
        /* META event */
        int sendEventToDriver = 1;
        if (info->u.ext.type == 0x2F) {
            /* End of Track must be processed by us, as well as sending it to the output
             * device. */
            tracker_stopTracking(&mp->_position, info->subtrack);
            if (!tracker_isTrackingAny(&mp->_position)) {
                /* All subtracks have finished playing */
                if (mp->_loopStartPoint != 0xFFFFFFFF && mp->_loopEndPoint == 0) {
                    mp_jumpToTick(mp, mp->_loopStartPoint, 0, 1, 0);
                } else if (mp->_autoLoop) {
                    mp_jumpToTick(mp, 0, 0, 1, 0);
                } else {
                    stopPlaying(mp);
                    if (fireEvents)
                        sendMetaEventToDriver(mp, info->u.ext.type, info->u.ext.data,
                                              (uint16_t)info->length);
                }
                return 0;
            }
            /* Do not send End of Track to the driver while subtracks still play */
            sendEventToDriver = 0;
        } else if (info->u.ext.type == 0x51) {
            if (info->length >= 3) {
                mp_setTempo(mp, (uint32_t)(info->u.ext.data[0] << 16 | info->u.ext.data[1] << 8 |
                                           info->u.ext.data[2]));
            }
        }
        if (fireEvents && sendEventToDriver)
            sendMetaEventToDriver(mp, info->u.ext.type, info->u.ext.data,
                                  (uint16_t)info->length);
    } else {
        if (fireEvents)
            sendToDriver3(mp, info->event, info->u.basic.param1, info->u.basic.param2);
    }

    return 1;
}

static void allNotesOff(MidiParser *mp)
{
    int i, j;

    if (!mp->_driver)
        return;

    /* Turn off all active notes */
    for (i = 0; i < 128; ++i) {
        for (j = 0; j < 16; ++j) {
            if (mp->_activeNotes[i] & (1 << j))
                sendToDriver3(mp, (uint8_t)(0x80 | j), (uint8_t)i, 0);
        }
    }

    /* Turn off all hanging notes */
    for (i = 0; i < MP_HANGING_NOTES; i++) {
        if (mp->_hangingNotes[i].timeLeft) {
            sendToDriver3(mp, 0x80 | mp->_hangingNotes[i].channel, mp->_hangingNotes[i].note, 0);
            mp->_hangingNotes[i].timeLeft = 0;
        }
    }
    mp->_hangingNotesCount = 0;

    if (!mp->_disableAllNotesOffMidiEvents) {
        /* To be sure, send an "All Note Off" event */
        player_stopAllNotes(mp->_driver, mp->_sendSustainOffOnNotesOff);
    }

    memset(mp->_activeNotes, 0, sizeof(mp->_activeNotes));
}

static void resetTracking(MidiParser *mp)
{
    tracker_clear(&mp->_position);
}

/* MidiParser::setLoopSection: not used by iMUSE, kept with the loop logic it feeds */
void mp_setLoopSection(MidiParser *mp, uint32_t startPoint, uint32_t endPoint)
{
    if (endPoint != 0 && endPoint <= startPoint) {
        MP_WARNING("MidiParser::setLoopSection - Attempt to set loop end point before start point");
        return;
    }
    mp->_loopStartPoint = startPoint;
    mp->_loopEndPoint = endPoint;
}

static void clearLoopSection(MidiParser *mp)
{
    mp->_loopStartPoint = 0xFFFFFFFF;
    mp->_loopEndPoint = 0xFFFFFFFF;
    mp->_loopStartPointMs = 0xFFFFFFFF;
    mp->_loopEndPointMs = 0xFFFFFFFF;
}

int mp_isPlaying(const MidiParser *mp)
{
    return tracker_isTrackingAny(&mp->_position) && mp->_doParse;
}

int mp_setTrack(MidiParser *mp, int track)
{
    int i;
    if (track < 0 || track >= mp->_numTracks)
        return 0;
    /* restarting a track that has finished is allowed (ScummVM's comment) */
    else if (track == mp->_activeTrack && mp_isPlaying(mp))
        return 1;

    if (mp->_smartJump)
        hangAllActiveNotes(mp);
    else if (mp_isPlaying(mp))
        allNotesOff(mp);

    resetTracking(mp);
    mp->_pause = 0;
    memset(mp->_activeNotes, 0, sizeof(mp->_activeNotes));
    if (mp->_disableAutoStartPlayback)
        mp->_doParse = 0;
    for (i = 0; i < MP_MAX_SUBTRACKS; i++)
        eventinfo_clear(&mp->_nextSubtrackEvents[i]);
    mp->_nextEvent = &mp->_nextSubtrackEvents[0];

    /* onTrackStart(track): empty for MidiParser_SMF */

    mp->_activeTrack = (uint8_t)track;
    for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++) {
        mp->_position._subtracks[i]._playPos = mp->_tracks[mp->_activeTrack][i];
        parseNextEvent(mp, &mp->_nextSubtrackEvents[i]);
    }
    determineNextEvent(mp);

    return 1;
}

static void stopPlaying(MidiParser *mp)
{
    if (mp_isPlaying(mp))
        allNotesOff(mp);
    resetTracking(mp);
    mp->_pause = 0;
}

/* MidiParser::startPlaying, pausePlaying, resumePlaying: not used by iMUSE */
int mp_startPlaying(MidiParser *mp)
{
    int i;
    if (mp->_activeTrack >= mp->_numTracks || mp->_pause)
        return 0;
    if (!tracker_isTrackingAny(&mp->_position)) {
        for (i = 0; i < MP_MAX_SUBTRACKS; i++)
            eventinfo_clear(&mp->_nextSubtrackEvents[i]);
        mp->_nextEvent = &mp->_nextSubtrackEvents[0];
        for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++) {
            mp->_position._subtracks[i]._playPos = mp->_tracks[mp->_activeTrack][i];
            parseNextEvent(mp, &mp->_nextSubtrackEvents[i]);
        }
        determineNextEvent(mp);
    }
    mp->_doParse = 1;
    return 1;
}

void mp_pausePlaying(MidiParser *mp)
{
    if (mp_isPlaying(mp) && !mp->_pause) {
        mp->_pause = 1;
        allNotesOff(mp);
    }
}

void mp_resumePlaying(MidiParser *mp)
{
    mp->_pause = 0;
}

static void hangAllActiveNotes(MidiParser *mp)
{
    /* Search for note off events until every active note is accounted for. */
    uint16_t tempActive[128];
    Tracker currentPos;
    int i, j;

    memcpy(tempActive, mp->_activeNotes, sizeof(tempActive));
    currentPos = mp->_position;

    for (;;) {
        uint8_t subtrack;
        uint32_t eventTick;
        EventInfo *next;

        for (i = 0; i < 128; ++i)
            if (tempActive[i] != 0)
                break;
        if (i == 128)
            break;

        if (tracker_isTracking(&mp->_position, mp->_nextEvent->subtrack))
            parseNextEvent(mp, &mp->_nextSubtrackEvents[mp->_nextEvent->subtrack]);
        determineNextEvent(mp);

        next = mp->_nextEvent;
        subtrack = next->subtrack;
        eventTick = mp->_position._subtracks[subtrack]._lastEventTick + next->delta;
        if (ev_command(next) == 0x8) {
            if (tempActive[next->u.basic.param1] & (1 << ev_channel(next))) {
                hangingNote(mp, ev_channel(next), next->u.basic.param1,
                            (eventTick - currentPos._lastEventTick) * mp->_psecPerTick, 0);
                tempActive[next->u.basic.param1] &= (uint16_t)~(1 << ev_channel(next));
            }
        } else if (!tracker_isTrackingAny(&mp->_position) ||
                   (next->event == 0xFF && next->u.ext.type == 0x2F)) {
            tracker_stopTracking(&mp->_position, subtrack);
            if (!tracker_isTrackingAny(&mp->_position)) {
                for (i = 0; i < 128; ++i) {
                    for (j = 0; j < 16; ++j) {
                        if (tempActive[i] & (1 << j)) {
                            activeNote(mp, (uint8_t)j, (uint8_t)i, 0);
                            sendToDriver3(mp, (uint8_t)(0x80 | j), (uint8_t)i, 0);
                        }
                    }
                }
                break;
            }
        }

        mp->_position._lastEventTick = eventTick;
        mp->_position._subtracks[subtrack]._lastEventTick = eventTick;
    }

    mp->_position = currentPos;
}

/* MidiParser::jumpToTick (ScummVM's defaults: fireEvents false, stopNotes true,
 * dontSendNoteOn false) */
int mp_jumpToTick(MidiParser *mp, uint32_t tick, int fireEvents, int stopNotes,
                  int dontSendNoteOn)
{
    Tracker currentPos;
    EventInfo *currentEvent;
    EventInfo currentSubtrackEvents[MP_MAX_SUBTRACKS];
    int i;

    if (mp->_activeTrack >= mp->_numTracks || mp->_pause)
        return 0;

    if (mp->_jumpingToTick)
        plat_error("MidiParser::jumpToTick is not re-entrant");
    mp->_jumpingToTick = 1;

    currentPos = mp->_position;
    currentEvent = mp->_nextEvent;
    for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++)
        currentSubtrackEvents[i] = mp->_nextSubtrackEvents[i];

    resetTracking(mp);
    for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++) {
        mp->_position._subtracks[i]._playPos = mp->_tracks[mp->_activeTrack][i];
        parseNextEvent(mp, &mp->_nextSubtrackEvents[i]);
    }
    determineNextEvent(mp);
    if (tick > 0) {
        for (;;) {
            EventInfo *info = mp->_nextEvent;
            uint8_t subtrack = info->subtrack;
            uint32_t eventTick = mp->_position._subtracks[subtrack]._lastEventTick + info->delta;
            uint32_t eventTime;
            if (eventTick >= tick) {
                mp->_position._playTime += (tick - mp->_position._lastEventTick) * mp->_psecPerTick;
                mp->_position._playTick = tick;
                break;
            }

            /* Some special processing for the fast-forward case */
            if (ev_command(info) == 0x9 && dontSendNoteOn) {
                /* Don't send note on (ScummVM bug #9262, the MT-32 "warble") */
            } else if (info->event == 0xFF && info->u.ext.type == 0x2F) {
                /* End of track */
                tracker_stopTracking(&mp->_position, info->subtrack);
                if (!tracker_isTrackingAny(&mp->_position)) {
                    /* This means that we failed to find the right tick. */
                    mp->_position = currentPos;
                    mp->_nextEvent = currentEvent;
                    for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++)
                        mp->_nextSubtrackEvents[i] = currentSubtrackEvents[i];
                    mp->_jumpingToTick = 0;
                    return 0;
                }
            } else {
                processEvent(mp, info, fireEvents);
            }

            eventTime = mp->_position._lastEventTime +
                        (eventTick - mp->_position._lastEventTick) * mp->_psecPerTick;
            mp->_position._playTime = eventTime;
            mp->_position._lastEventTime = eventTime;
            mp->_position._subtracks[subtrack]._lastEventTime = eventTime;

            mp->_position._playTick = eventTick;
            mp->_position._lastEventTick = eventTick;
            mp->_position._subtracks[subtrack]._lastEventTick = eventTick;

            if (tracker_isTracking(&mp->_position, subtrack))
                parseNextEvent(mp, &mp->_nextSubtrackEvents[subtrack]);
            determineNextEvent(mp);
        }
    }

    if (stopNotes) {
        if (!mp->_smartJump || !tracker_isTrackingAny(&currentPos)) {
            allNotesOff(mp);
        } else {
            Tracker targetPosition = mp->_position;
            EventInfo *targetEvent = mp->_nextEvent;
            EventInfo targetSubtrackEvents[MP_MAX_SUBTRACKS];
            for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++)
                targetSubtrackEvents[i] = mp->_nextSubtrackEvents[i];

            mp->_position = currentPos;
            mp->_nextEvent = currentEvent;
            for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++)
                mp->_nextSubtrackEvents[i] = currentSubtrackEvents[i];
            hangAllActiveNotes(mp);

            mp->_position = targetPosition;
            mp->_nextEvent = targetEvent;
            for (i = 0; i < mp->_numSubtracks[mp->_activeTrack]; i++)
                mp->_nextSubtrackEvents[i] = targetSubtrackEvents[i];
        }
    }

    mp->_abortParse = 1;
    mp->_jumpingToTick = 0;
    return 1;
}

void mp_unloadMusic(MidiParser *mp)
{
    int i;
    if (mp->_numTracks == 0)
        return;                                     /* No music data loaded */

    stopPlaying(mp);
    mp->_numTracks = 0;
    mp->_activeTrack = 255;
    mp->_abortParse = 1;
    memset(mp->_tracks, 0, sizeof(mp->_tracks));
    memset(mp->_numSubtracks, 1, sizeof(mp->_numSubtracks));
    for (i = 0; i < MP_MAX_SUBTRACKS; i++) {
        eventinfo_clear(&mp->_nextSubtrackEvents[i]);
        mp->_nextSubtrackEvents[i].subtrack = (uint8_t)i;
    }
    mp->_nextEvent = &mp->_nextSubtrackEvents[0];
    clearLoopSection(mp);

    if (mp->_centerPitchWheelOnUnload) {
        /* Center the pitch wheels in preparation for the next piece of music. */
        if (mp->_driver) {
            for (i = 0; i < 16; ++i)
                sendToDriver3(mp, (uint8_t)(0xE0 | i), 0, 0x40);
        }
    }
}

uint32_t mp_getPPQN(const MidiParser *mp)
{
    return mp->_ppqn;
}

uint32_t mp_getTick(const MidiParser *mp)
{
    return mp->_position._playTick;
}

/* --- MidiParser_SMF ------------------------------------------------------------------------ */
/* MidiParser_SMF::parseNextEvent (readDelta = readVLQ) */
static void parseNextEvent(MidiParser *mp, EventInfo *info)
{
    uint8_t subtrack = info->subtrack;
    const uint8_t *playPos = mp->_position._subtracks[subtrack]._playPos;
    info->start = playPos;
    info->delta = readVLQ(&playPos);

    /* Process the next info. */
    if ((playPos[0] & 0xF0) >= 0x80)
        info->event = *(playPos++);
    else
        info->event = mp->_position._subtracks[subtrack]._runningStatus;
    if (info->event < 0x80) {
        mp->_position._subtracks[subtrack]._playPos = playPos;
        return;
    }

    mp->_position._subtracks[subtrack]._runningStatus = info->event;
    switch (ev_command(info)) {
    case 0x9: /* Note On */
        info->u.basic.param1 = *(playPos++);
        info->u.basic.param2 = *(playPos++);
        if (info->u.basic.param2 == 0)
            info->event = ev_channel(info) | 0x80;
        info->length = 0;
        break;

    case 0xC:
    case 0xD:
        info->u.basic.param1 = *(playPos++);
        info->u.basic.param2 = 0;
        break;

    case 0x8:
    case 0xA:
    case 0xB:
    case 0xE:
        info->u.basic.param1 = *(playPos++);
        info->u.basic.param2 = *(playPos++);
        info->length = 0;
        break;

    case 0xF: /* System Common, Meta or SysEx event */
        switch (info->event & 0x0F) {
        case 0x2: /* Song Position Pointer */
            info->u.basic.param1 = *(playPos++);
            info->u.basic.param2 = *(playPos++);
            break;

        case 0x3: /* Song Select */
            info->u.basic.param1 = *(playPos++);
            info->u.basic.param2 = 0;
            break;

        case 0x6:
        case 0x8:
        case 0xA:
        case 0xB:
        case 0xC:
        case 0xE:
            info->u.basic.param1 = info->u.basic.param2 = 0;
            break;

        case 0x0: /* SysEx */
            info->length = readVLQ(&playPos);
            info->u.ext.data = playPos;
            playPos += info->length;
            break;

        case 0xF: /* META event */
            info->u.ext.type = *(playPos++);
            info->length = readVLQ(&playPos);
            info->u.ext.data = playPos;
            playPos += info->length;
            break;

        default:
            MP_WARNING("MidiParser_SMF::parseNextEvent: Unsupported event code");
            break;
        }
        break;

    default:
        break;
    }

    mp->_position._subtracks[subtrack]._playPos = playPos;
}

static uint32_t read4high(const uint8_t **data)
{
    const uint8_t *d = *data;
    uint32_t val = ((uint32_t)d[0] << 24) | ((uint32_t)d[1] << 16) | ((uint32_t)d[2] << 8) | d[3];
    *data += 4;
    return val;
}

/* MidiParser_SMF::loadMusic */
int mp_loadMusic(MidiParser *mp, const uint8_t *data, uint32_t size)
{
    uint32_t len;
    uint8_t midiType;
    uint8_t numTrackChunks;
    const uint8_t *pos;
    int tracksRead;

    (void)size;
    mp_unloadMusic(mp);
    pos = data;

    if (!memcmp(pos, "RIFF", 4))
        pos += 8;                                   /* Skip the outer RIFF header. */

    if (!memcmp(pos, "MThd", 4)) {
        /* SMF with MThd information. */
        pos += 4;
        len = read4high(&pos);
        if (len != 6) {
            MP_WARNING("MThd length 6 expected");
            return 0;
        }

        numTrackChunks = (uint8_t)(pos[2] << 8 | pos[3]);   /* a byte, as ScummVM's */
        midiType = pos[1];
        if (midiType > 2) {
            MP_WARNING("Invalid MIDI type");
            return 0;
        }
        mp->_numTracks = (midiType == 1 ? 1 : numTrackChunks);
        mp->_ppqn = (uint32_t)(pos[4] << 8 | pos[5]);
        pos += len;
    } else {
        MP_WARNING("Expected MThd header");
        return 0;
    }

    /* Now we identify and store the location for each track.  ScummVM's limits (120 tracks,
     * 35 subtracks) refuse the file; the port's smaller ones stop the game. */
    if (mp->_numTracks > 120) {
        MP_WARNING("Can only handle 120 tracks");
        return 0;
    }
    if (midiType == 1 && numTrackChunks > 35) {
        MP_WARNING("Can only handle MIDI type 1 with 35 subtracks");
        return 0;
    }
    if (mp->_numTracks > MP_MAX_TRACKS || (midiType == 1 && numTrackChunks > MP_MAX_SUBTRACKS)) {
        plat_error("MidiParser_SMF: more tracks than MP_MAX_TRACKS / MP_MAX_SUBTRACKS");
        return 0;
    }

    tracksRead = 0;
    while (tracksRead < numTrackChunks) {
        if (memcmp(pos, "MTrk", 4)) {
            MP_WARNING("Hit invalid block while scanning for track locations");
            return 0;
        }

        /* Skip the MTrk and length bytes */
        if (midiType == 1) {
            mp->_tracks[0][tracksRead] = pos + 8;
        } else {
            mp->_tracks[tracksRead][0] = pos + 8;
            mp->_numSubtracks[tracksRead] = 1;
        }
        pos += 4;
        len = read4high(&pos);
        pos += len;
        ++tracksRead;
    }
    if (midiType == 1)
        mp->_numSubtracks[0] = (uint8_t)tracksRead;

    /* The original data must persist beyond this call: it is not copied. */
    resetTracking(mp);
    mp_setTempo(mp, 500000);
    mp_setTrack(mp, 0);
    return 1;
}

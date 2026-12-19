/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * sound.c - ScummVM's Sound (engines/scumm/sound.cpp): the queue the scripts fill
 * (startSound, addSoundToQueue), drained at the end of each loop newest first
 * (processSoundQueues, triggerSound), and the questions the scripts ask (isSoundRunning,
 * isSoundInQueue, updateMusicTimer).  The player behind it:
 *   - v4 (MI1): the original AdLib driver (player_ad.c); the sound resource handed to it is
 *     the AD chunk, found as readSoundResourceSmallHeader finds it;
 *   - v5 (FOA): iMUSE with the AdLib MIDI driver (imuse.c and its modules); the resource is
 *     the chunk readSoundResource picks for music_driver=adlib (the ADL chunk), "loaded" as
 *     ScummVM's resource manager has it (by triggerSound and SO_LOAD_SOUND, not by a sound
 *     without an AdLib chunk; never expired here: ScummVM expires only sounds not in use).
 *
 * With VAR_SOUNDCARD 0 there is no player: a sound taken off the queue has finished and the
 * music timer stays at 0.  NOTE: that is not what ScummVM does with music_driver=null in v5:
 * there iMUSE plays the ROL chunks through a General MIDI driver on the null device, so the
 * scripts' questions get real answers (in real time).  Oracle runs that depend on the music
 * use music_driver=adlib and VAR_SOUNDCARD 3.
 */
#include <string.h>
#include "scumm.h"
#include "imuse.h"

#define SOUND_QUEUE 16

static int queue[SOUND_QUEUE];
static int queuePos;

static int has_player(void)
{
    return g.soundcard != 0;
}

static int is_imuse(void)
{
    return g.game->version >= 5;
}

/* --- v5: the sound resource as ScummVM's resource manager holds it ------------------------- */
static uint8_t soundLoaded[(NUM_SOUNDS + 7) / 8];

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

#define TAG4(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (d))

/* ScummEngine::readSoundResource, the SOU case, with _musicType MDT_ADLIB: the chunk of the
 * best priority (TOWS 16, SBL 15, ADL 10, MAC 2; every other kind -1 with the AdLib).
 * Returns the chunk, its 8-byte header included, or 0. */
static const uint8_t *pick_chunk(int sound)
{
    const uint8_t *soun = res_sound(sound), *p, *best = 0;
    uint32_t total_size, pos = 0, size, tag;
    int pri, best_pri = -1;
    if (!soun)
        return 0;
    /* v6 (Sam & Max): the 92 songs are a MIDI block (MDhd, MDpg, the SMF), loaded whole,
     * header included, for every music type but the PC speaker's */
    if (be32(soun + 8) == TAG4('M', 'I', 'D', 'I') || be32(soun + 8) == TAG4('i', 'M', 'U', 'S'))
        return soun + 8;
    if (be32(soun + 8) != TAG4('S', 'O', 'U', ' ')) {
        plat_error("readSoundResource: a sound that is not SOU");
        return 0;
    }
    total_size = be32(soun + 12);
    p = soun + 16;
    while (pos < total_size) {
        tag = be32(p);
        size = be32(p + 4) + 8;
        pos += size;
        switch (tag) {
        case TAG4('T', 'O', 'W', 'S'): pri = 16; break;
        case TAG4('S', 'B', 'L', ' '): pri = 15; break;
        case TAG4('A', 'D', 'L', ' '): pri = 10; break;
        case TAG4('M', 'A', 'C', ' '): pri = 2; break;
        default: pri = -1; break;           /* ROL, GMD, AMI, SPK: not with the AdLib */
        }
        if (pri > best_pri) {
            best_pri = pri;
            best = p;
        }
        p += size;
    }
    return best;
}

/* ensureResourceLoaded(rtSound, sound): the chunk, now loaded; 0 when there is none */
static const uint8_t *sound_load(int sound)
{
    const uint8_t *r;
    if (sound <= 0 || sound >= NUM_SOUNDS)
        return 0;
    r = pick_chunk(sound);
    if (r)
        soundLoaded[sound >> 3] |= (uint8_t)(1 << (sound & 7));
    return r;
}

static int sound_isLoaded(int sound)
{
    if (sound <= 0 || sound >= NUM_SOUNDS)
        return 0;
    return (soundLoaded[sound >> 3] >> (sound & 7)) & 1;
}

/* _res->_types[rtSound][sound]._address */
const uint8_t *sound_resource(int sound)
{
    return sound_isLoaded(sound) ? pick_chunk(sound) : 0;
}

/* o5_resourceRoutines: SO_LOAD_SOUND loads, SO_NUKE_SOUND frees */
void sound_loadResource(int sound)
{
    if (is_imuse())
        sound_load(sound);
}

void sound_nukeResource(int sound)
{
    if (sound > 0 && sound < NUM_SOUNDS)
        soundLoaded[sound >> 3] &= (uint8_t)~(1 << (sound & 7));
}

/* the platform's music timer: the driver's callback and its rate */
int sound_timerFrequency(void)
{
    return is_imuse() ? ADL_CALLBACK_FREQUENCY : AD_CALLBACK_FREQUENCY;
}

void sound_onTimer(void)
{
    if (is_imuse())
        adl_onTimer();
    else
        ad_onTimer();
}

/* readSoundResourceSmallHeader, the v4 path: the first AD block of the sound's SO block,
 * walking nested SO blocks flat (an outer SO's size may cover the next sound's blocks, so the
 * walk goes by the outer size, as ScummVM's does).  Returns the AD data, header skipped. */
const uint8_t *res_sound_ad(int sound)
{
    const uint8_t *so, *p;
    uint32_t total_size, pos, size;

    if (!(g.game->features & GF_SMALL_HEADER))
        return 0;                             /* v5: iMUSE's ADL chunks, not Player_AD's */
    so = res_sound(sound);
    if (!so)
        return 0;
    total_size = rd32(so);
    if (so[4] == 'R' && so[5] == 'O')
        return 0;                             /* an MT-32-only resource */
    pos = 6;
    p = so + 6;
    while (pos < total_size) {
        size = rd32(p);
        if (size < 6)
            return 0;
        pos += size;
        if (p[4] == 'A' && p[5] == 'D')
            return p + 6;
        if (p[4] == 'S' && p[5] == 'O') {      /* nested: step inside it */
            pos -= size;
            size = 6;
            pos += 6;
        }
        p += size;
    }
    return 0;
}

/* Sound::startSound */
void sound_queue(int sound)
{
    VAR(VAR_LAST_SOUND) = sound;
    if (queuePos < SOUND_QUEUE)
        queue[queuePos++] = sound;
    else
        plat_error("sound queue overflow");
}

static void triggerSound(int sound)
{
    const uint8_t *ad;
    if (is_imuse()) {
        if (sound_load(sound))                /* getResourceAddress, then the music engine */
            imuse_startSound(sound);
        return;
    }
    ad = res_sound_ad(sound);
    if (ad)
        ad_startSound(sound, ad);
}

/* the iMUSE command queue (Sound::_midiQueue): per command its count, then its words */
#define MIDI_QUEUE 0x80
static int16_t midiQueue[MIDI_QUEUE];
static int midiQueuePos;

/* Sound::soundKludge: list[0] == -1 runs the queues now, else the command is queued */
void sound_kludge(const int32_t *list, int num)
{
    int i;
    if (list[0] == -1) {
        sound_process();
        return;
    }
    if (midiQueuePos + num + 1 > MIDI_QUEUE) {
        plat_error("soundKludge: the midi queue is full");
        return;
    }
    midiQueue[midiQueuePos++] = (int16_t)num;
    for (i = 0; i < num; i++)
        midiQueue[midiQueuePos++] = (int16_t)list[i];
}

/* Sound::processSound (scummLoop_handleSound, soundKludge(-1), SnM's startScene): before
 * v7, processSfxQueues (the voice, below) then processSoundQueues */
static void processSfxQueues(void);
static void processSoundQueues(void);
void sound_process(void)
{
    processSfxQueues();
    processSoundQueues();
}

/* Sound::processSoundQueues */
static void processSoundQueues(void)
{
    int i = 0, num, j;
    int data[16];
    while (queuePos) {
        int snd = queue[--queuePos];
        if (snd && has_player())
            triggerSound(snd);
    }
    while (i < midiQueuePos) {
        num = midiQueue[i++];
        if (i + num > midiQueuePos) {
            plat_error("processSoundQues: invalid num value");
            break;
        }
        for (j = 0; j < 16; j++)
            data[j] = 0;
        if (num > 0) {
            for (j = 0; j < num && j < 16; j++)
                data[j] = midiQueue[i + j];
            i += num;
            if (is_imuse() && has_player())      /* the iMUSE games */
                VAR(VAR_SOUNDRESULT) = (int16_t)imuse_doCommand(num, data);
        }
    }
    midiQueuePos = 0;
}

/* Sound::isSoundInQueue: the sound queue, and a startSound command (0x10F, 8, sound) waiting
 * in the iMUSE command queue */
static int isSoundInQueue(int sound)
{
    int i = queuePos, num;
    while (i--)
        if (queue[i] == sound)
            return 1;
    i = 0;
    while (i < midiQueuePos) {
        num = midiQueue[i++];
        if (num > 0) {
            if (midiQueue[i + 0] == 0x10F && midiQueue[i + 1] == 8 && midiQueue[i + 2] == sound)
                return 1;
            i += num;
        }
    }
    return 0;
}

/* Sound::isSoundRunning */
int sound_running(int sound)
{
    if (isSoundInQueue(sound))
        return 1;
    if (!has_player())
        return 0;
    if (is_imuse()) {
        if (sound > NUM_SOUNDS || !sound_isLoaded(sound))
            return 0;
        return imuse_getSoundStatus(sound);
    }
    return ad_getSoundStatus(sound);
}

/* Sound::isSoundInUse: what the cache must not expire (iMUSE's players read the block in
 * place).  The port's is wider than ScummVM's: getSoundStatus too, never less. */
int sound_isInUse(int sound)
{
    if (sound <= 0 || sound >= NUM_SOUNDS)
        return 0;
    if (isSoundInQueue(sound))
        return 1;
    if (!has_player() || !sound_isLoaded(sound))
        return 0;
    if (is_imuse())
        return imuse_soundInUse(sound);
    return ad_getSoundStatus(sound);
}

/* Sound::stopSound */
void sound_stop(int sound)
{
    int i;
    if (has_player()) {
        if (is_imuse())
            imuse_stopSound(sound);
        else
            ad_stopSound(sound);
    }
    for (i = 0; i < SOUND_QUEUE; i++)
        if (queue[i] == sound)
            queue[i] = 0;
}

/* Sound::stopAllSounds */
void sound_stop_all(void)
{
    int i;
    queuePos = 0;
    for (i = 0; i < SOUND_QUEUE; i++)
        queue[i] = 0;
    if (has_player()) {
        if (is_imuse())
            imuse_stopAllSounds();
        else
            ad_stopAllSounds();
    }
}

/* Sound::updateMusicTimer: the player's song position, read once per loop */
void sound_updateMusicTimer(void)
{
    if (has_player())   /* v5: getMusicTimer() * getTimerFrequency() / 240.0, the frequency 240 */
        VAR(VAR_MUSIC_TIMER) = is_imuse() ? imuse_getMusicTimer() : ad_getMusicTimer();
}

void sound_init(void)
{
    int i;
    queuePos = 0;
    midiQueuePos = 0;
    for (i = 0; i < SOUND_QUEUE; i++)
        queue[i] = 0;
    for (i = 0; i < (int)sizeof(soundLoaded); i++)
        soundLoaded[i] = 0;
    if (has_player()) {
        if (is_imuse())
            imuse_init();
        else
            ad_init();
    }
}

/* --- save and load: the sound queue ------------------------------------------------------- */
/* a ScummVM save: the sounds it had loaded (rtSound), the queues empty (csrc/pc/svm_import.c) */
void sound_importLoaded(int sound)
{
    if (sound > 0 && sound < NUM_SOUNDS)
        soundLoaded[sound >> 3] |= (uint8_t)(1 << (sound & 7));
}

void sound_importReset(void)
{
    queuePos = 0;
    midiQueuePos = 0;
    memset(soundLoaded, 0, sizeof(soundLoaded));
}

void sound_saveLoad(Ser *s)
{
    SER_ARR(s, queue);
    SER(s, queuePos);
    SER_ARR(s, midiQueue);
    SER(s, midiQueuePos);
    SER_ARR(s, soundLoaded);
}

/* o6_kernelSetFunctions 122: an iMUSE command now, its answer in VAR_SOUNDRESULT (as the
 * queue's commands in processSoundQueues: nothing without a player) */
void sound_doCommand(int num, const int32_t *args)
{
    int data[16], j;
    for (j = 0; j < 16; j++)
        data[j] = j < num ? args[j] : 0;
    if (is_imuse() && has_player())
        VAR(VAR_SOUNDRESULT) = (int16_t)imuse_doCommand(num, data);
}

/* Sound::speechIsPlaying, for iMUSE's musicVolumeReduction: the voice by the rounds (below) */
static int talkActive(void);
int sound_speechIsPlaying(void)
{
    return talkActive();
}

/* ---- the voice and MONSTER.SOU's effects (P5, session 9) ----
 * ScummVM's Sound::talkSound, startTalkSound, processSfxQueues, stopTalkSound and
 * isMouthSyncOff (the classic VOC path, v6).  What the logic sees of a voice is ScummVM's
 * oracle_speech_rounds (tools/oracle_scummvm.ps1 -SpeechRounds): its timer (_curSoundPos, 60 Hz)
 * advances by the game's rounds (sound_speechTick, delta jiffies before each round, before the
 * music's ticks), and it has finished when the timer reaches the length its VOC header gives,
 * ceil(samples * 60 * (256 - tc) / 1000000) jiffies, not when the platform stops playing it.
 * So the PC, the Jaguar and the oracle agree round by round with the voice on; the platform
 * plays the samples on its own (plat_talkStart / plat_talkStop, plat_sfxStart).  The effects
 * (mode 1) touch nothing the scripts see.  voiceMode 2 (text only) starts neither, as ScummVM
 * ("verified for INDY4, DOTT and SAM"). */
enum { DIGI_SND_MODE_EMPTY = 0, DIGI_SND_MODE_SFX = 1, DIGI_SND_MODE_TALKIE = 2 };

static uint8_t queuedSoundMode, queuedSfxChannel, digiSndMode, mouthSyncMode, talkOn;
static uint32_t queuedSfxOffset, queuedSfxLen, queuedTalkieOffset, queuedTalkieLen;
static uint16_t mouthSyncTimes[64];
static uint32_t curSoundPos, talkLen;

void sound_talkSound(uint32_t offset, uint32_t length, int mode, int channel)
{
    if (mode == DIGI_SND_MODE_SFX) {
        queuedSfxOffset = offset;
        queuedSfxLen = length;
        queuedSfxChannel = (uint8_t)channel;
    } else {
        queuedTalkieOffset = offset;
        queuedTalkieLen = length;
    }
    queuedSoundMode |= (uint8_t)mode;
}

void sound_speechTick(int delta)
{
    curSoundPos += (uint32_t)delta;
}

static int talkActive(void)
{
    return talkOn && curSoundPos < talkLen;
}

/* the oracle's length: the samples of the VOC's sound-data blocks (type 1 less its 2 header
 * bytes, type 2 whole), the first type 1 block's time constant; the walk stops at a type 0
 * block or the file's end.  In jiffies, rounded up. */
static uint32_t vocLength(uint32_t at)
{
    uint8_t b[26];
    uint64_t samples = 0;
    int tc = -1;
    uint32_t p;
    if (plat_readSou(at, b, 26) != 26 || memcmp(b, "Creative Voice File", 19))
        return 0;
    p = at + (uint32_t)(b[20] | (b[21] << 8));
    for (;;) {
        uint32_t len;
        if (plat_readSou(p, b, 4) < 1 || b[0] == 0)
            break;
        len = (uint32_t)(b[1] | (b[2] << 8) | ((uint32_t)b[3] << 16));
        p += 4;
        if (b[0] == 1) {
            if (plat_readSou(p, b, 1) == 1 && tc < 0)
                tc = b[0];
            samples += (uint32_t)(len - 2);
        } else if (b[0] == 2) {
            samples += len;
        }
        p += len;
    }
    if (tc < 0)
        return 0;
    return (uint32_t)((samples * 60 * (uint32_t)(256 - tc) + 999999) / 1000000);
}

/* An entry of MONSTER.SOU read from the file itself (plat_readSou), as ScummVM reads it: its
 * num mouth sync times after the VCTL's 8 bytes, then the VOC's length.  0: no file.  The
 * platform's plat_souEntry: this, or a table of the same (csrc/cd/soutab.c, the Jaguar's). */
int sound_souFromFile(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies)
{
    uint8_t w[2];
    int i;
    if (!plat_readSou(0, w, 2))
        return 0;
    for (i = 0; i < num; i++)
        sync[i] = plat_readSou(vctl + 8 + (uint32_t)i * 2, w, 2) == 2 ? (uint16_t)(w[0] << 8 | w[1]) : 0;
    *lenJiffies = vocLength(vctl + 8 + (uint32_t)num * 2);
    return 1;
}

static void startTalkSound(uint32_t offset, uint32_t length, int mode)
{
    int num = 0;
    uint32_t len;
    if (g.voiceMode == 2)                        /* "verified for INDY4, DOTT and SAM" */
        return;
    if (length > 8)
        num = (int)((length - 8) >> 1);
    if (num + 1 >= (int)(sizeof(mouthSyncTimes) / sizeof(mouthSyncTimes[0]))) {
        plat_error("startTalkSound: too many mouth sync times");
        return;
    }
    if (!plat_souEntry(offset, num, mouthSyncTimes, &len))
        return;                                  /* no MONSTER.SOU: ScummVM's warning */
    mouthSyncTimes[num] = 0xFFFF;
    digiSndMode |= (uint8_t)mode;
    curSoundPos = 0;                             /* resetSpeechTimer */
    mouthSyncMode = 1;
    if (mode == DIGI_SND_MODE_TALKIE) {
        talkLen = len;
        talkOn = 1;
        plat_talkStart(offset);
    } else {
        plat_sfxStart(offset, queuedSfxChannel);
    }
}

void sound_stopTalkSound(void)
{
    if (digiSndMode & DIGI_SND_MODE_TALKIE) {
        plat_talkStop();
        talkOn = 0;
        digiSndMode &= (uint8_t)~DIGI_SND_MODE_TALKIE;
    }
}

/* stopTalk: stopTalkSound, then _digiSndMode = DIGI_SND_MODE_EMPTY */
void sound_stopTalk(void)
{
    sound_stopTalkSound();
    digiSndMode = DIGI_SND_MODE_EMPTY;
}

int sound_talkieOn(void)
{
    return (digiSndMode & DIGI_SND_MODE_TALKIE) != 0;
}

static int isMouthSyncOff(uint32_t pos)
{
    const uint16_t *ms = mouthSyncTimes;
    const uint32_t delay = g.game->version == 6 ? 10 : 0;
    uint32_t j;
    int val = 1;
    do {
        val = !val;
        j = *ms++;
        if (j == 0xFFFF)
            break;
    } while (pos + delay > j);
    return val;
}

/* Sound::processSfxQueues: the queued effect and voice started, the voice's mouth sync, its
 * end (stopTalk once the text's timer is out too, with subtitles) */
static void processSfxQueues(void)
{
    int act;
    if (queuedSoundMode != DIGI_SND_MODE_EMPTY) {
        if (queuedSoundMode & DIGI_SND_MODE_SFX)
            startTalkSound(queuedSfxOffset, queuedSfxLen, DIGI_SND_MODE_SFX);
        if (queuedSoundMode & DIGI_SND_MODE_TALKIE)
            startTalkSound(queuedTalkieOffset, queuedTalkieLen, DIGI_SND_MODE_TALKIE);
        queuedSoundMode = DIGI_SND_MODE_EMPTY;
    }
    act = text_talkingActor();
    if ((digiSndMode & DIGI_SND_MODE_TALKIE) && act != 0) {
        const int finished = !talkActive();
        if ((unsigned)act < 0x80 && !g.string[0].no_talk_anim) {
            Actor *a = derefActor(act);
            if (actor_inCurrentRoom(a)) {
                if (finished || (isMouthSyncOff(curSoundPos) && mouthSyncMode)) {
                    text_runTalkScript(a, a->talkStopFrame);
                    mouthSyncMode = 0;
                } else if (isMouthSyncOff(curSoundPos) == 0 && !mouthSyncMode) {
                    text_runTalkScript(a, a->talkStartFrame);
                    mouthSyncMode = 1;
                }
            }
        }
        if (finished && (g.voiceMode == 0 || g.talkDelay == 0))   /* !subtitles || ... */
            stopTalk();
    }
    if ((digiSndMode & DIGI_SND_MODE_SFX) && plat_sfxFinished())
        digiSndMode &= (uint8_t)~DIGI_SND_MODE_SFX;
}

/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * adlib.c - ScummVM's AdLib MIDI driver (audio/adlib.cpp: MidiDriver_ADLIB, AdLibPart,
 * AdLibPercussionChannel), the driver iMUSE plays FOA's ADL chunks through, transcribed
 * function by function, register write for register write.
 *
 * OPL2 mode only: everything under ENABLE_OPL3 (Sam & Max's OPL3 mode, its instrument tables,
 * adlibWriteSecondary) is left out, as if _opl3Mode were false; the Jaguar's chip is an OPL2.
 * Also left out: the OPL emulator (adlibWrite keeps ScummVM's register cache, then hands the
 * write to the platform, plat_opl_write), the timer thread (the platform calls adl_onTimer
 * ADL_CALLBACK_FREQUENCY times a second, as the emulator calls onTimer), the warnings, the
 * plugin glue, MidiChannel::send / device() and setPitchBendRange (iMUSE calls none of them).
 *
 * C instead of classes: one static driver; AdLibPart and AdLibPercussionChannel are one struct
 * (AdlPart) with a flag, and the MidiChannel virtuals (adl_noteOn...) dispatch on it.  The
 * percussion channel's custom instruments (new'd in ScummVM, 'ADLP' sysex: Groovie's, never
 * FOA's) come from a small static pool.  AdLibInstrument keeps its 30 bytes with the extra
 * blocks as byte arrays (no nested structs: m68k gcc would align them to a word).
 *
 * The driver is "constructed" (MidiDriver_ADLIB's constructor) on its first use, adl_property
 * or adl_open, and again after adl_close: ScummVM sets PROP_OLD_ADLIB between the constructor
 * and open(), and that order must keep working.
 */
#include <string.h>
#include "imuse.h"

/* --- the instrument (packed in ScummVM: 30 bytes) ---------------------------------------- */
typedef struct AdLibInstrument {
    uint8_t modCharacteristic;
    uint8_t modScalingOutputLevel;
    uint8_t modAttackDecay;
    uint8_t modSustainRelease;
    uint8_t modWaveformSelect;
    uint8_t carCharacteristic;
    uint8_t carScalingOutputLevel;
    uint8_t carAttackDecay;
    uint8_t carSustainRelease;
    uint8_t carWaveformSelect;
    uint8_t feedback;
    uint8_t flagsA;
    uint8_t extraA[8];           /* InstrumentExtra: a b c d e f g h */
    uint8_t flagsB;
    uint8_t extraB[8];
    uint8_t duration;
} AdLibInstrument;
typedef char adlib_instrument_is_30_bytes[sizeof(AdLibInstrument) == 30 ? 1 : -1];
enum { IE_A, IE_B, IE_C, IE_D, IE_E, IE_F, IE_G, IE_H };

/* --- the voices' modulation state ---------------------------------------------------------- */
typedef struct Struct10 {
    uint8_t active;
    int16_t curVal;
    int16_t count;
    uint16_t maxValue;
    int16_t startValue;
    uint8_t loop;
    uint8_t tableA[4];
    uint8_t tableB[4];
    int8_t unk3;
    int8_t modWheel;
    int8_t modWheelLast;
    uint16_t speedLoMax;
    uint16_t numSteps;
    int16_t speedHi;
    int8_t direction;
    uint16_t speedLo;
    uint16_t speedLoCounter;
} Struct10;

typedef struct Struct11 {
    int16_t modifyVal;
    uint8_t param, flag0x40, flag0x10;
    Struct10 *s10;
} Struct11;

typedef struct AdLibVoice AdLibVoice;

/* AdLibPart (and, with isPercussion, the AdLibPercussionChannel) */
struct AdlPart {
    AdLibVoice *_voice;
    int16_t _pitchBend;
    uint8_t _pitchBendFactor;
    int8_t _transposeEff;
    uint8_t _volEff;
    int16_t _detuneEff;
    uint8_t _modWheel;
    uint8_t _pedal;
    uint8_t _program;
    uint8_t _priEff;
    uint8_t _pan;
    AdLibInstrument _partInstr;
    uint8_t _allocated;
    uint8_t _channel;
    uint8_t isPercussion;
};

struct AdLibVoice {
    AdlPart *_part;
    AdLibVoice *_next, *_prev;
    uint8_t _waitForPedal;
    uint8_t _note;
    uint8_t _channel;
    uint8_t _twoChan;
    uint8_t _vol1, _vol2;
    int16_t _duration;

    Struct10 _s10a;
    Struct11 _s11a;
    Struct10 _s10b;
    Struct11 _s11b;
};

typedef struct AdLibSetParams {
    uint8_t registerBase;
    uint8_t shift;
    uint8_t mask;
    uint8_t inversion;
} AdLibSetParams;

/* --- the tables, copied from audio/adlib.cpp --------------------------------------------- */
static const uint8_t g_operator1Offsets[9] = {
    0, 1, 2, 8,
    9, 10, 16, 17,
    18
};

static const uint8_t g_operator2Offsets[9] = {
    3, 4, 5, 11,
    12, 13, 19, 20,
    21
};

static const AdLibSetParams g_setParamTable[] = {
    {0x40, 0, 63, 63},  /* level */
    {0xE0, 2, 0, 0},    /* unused */
    {0x40, 6, 192, 0},  /* level key scaling */
    {0x20, 0, 15, 0},   /* modulator frequency multiple */
    {0x60, 4, 240, 15}, /* attack rate */
    {0x60, 0, 15, 15},  /* decay rate */
    {0x80, 4, 240, 15}, /* sustain level */
    {0x80, 0, 15, 15},  /* release rate */
    {0xE0, 0, 3, 0},    /* waveformSelect select */
    {0x20, 7, 128, 0},  /* amp mod */
    {0x20, 6, 64, 0},   /* vib */
    {0x20, 5, 32, 0},   /* eg typ */
    {0x20, 4, 16, 0},   /* ksr */
    {0xC0, 0, 1, 0},    /* decay alg */
    {0xC0, 1, 14, 0}    /* feedback */
};

static const uint8_t g_paramTable1[16] = {
    29, 28, 27, 0,
    3, 4, 7, 8,
    13, 16, 17, 20,
    21, 30, 31, 0
};

static const uint16_t g_maxValTable[16] = {
    0x2FF, 0x1F, 0x7, 0x3F,
    0x0F, 0x0F, 0x0F, 0x3,
    0x3F, 0x0F, 0x0F, 0x0F,
    0x3, 0x3E, 0x1F, 0
};

static const uint16_t g_numStepsTable[] = {
    1, 2, 4, 5,
    6, 7, 8, 9,
    10, 12, 14, 16,
    18, 21, 24, 30,
    36, 50, 64, 82,
    100, 136, 160, 192,
    240, 276, 340, 460,
    600, 860, 1200, 1600
};

static const uint8_t g_noteFrequencies[] = {
    90, 91, 92, 92, 93, 94, 94, 95,
    96, 96, 97, 98, 98, 99, 100, 101,
    101, 102, 103, 104, 104, 105, 106, 107,
    107, 108, 109, 110, 111, 111, 112, 113,
    114, 115, 115, 116, 117, 118, 119, 120,
    121, 121, 122, 123, 124, 125, 126, 127,
    128, 129, 130, 131, 132, 132, 133, 134,
    135, 136, 137, 138, 139, 140, 141, 142,
    143, 145, 146, 147, 148, 149, 150, 151,
    152, 153, 154, 155, 157, 158, 159, 160,
    161, 162, 163, 165, 166, 167, 168, 169,
    171, 172, 173, 174, 176, 177, 178, 180,
    181, 182, 184, 185, 186, 188, 189, 190,
    192, 193, 194, 196, 197, 199, 200, 202,
    203, 205, 206, 208, 209, 211, 212, 214,
    215, 217, 218, 220, 222, 223, 225, 226,
    228, 230, 231, 233, 235, 236, 238, 240,
    242, 243, 245, 247, 249, 251, 252, 254
};

static const AdLibInstrument g_gmInstruments[128] = {
    /* 0x00 */
    { 0xC2, 0xC5, 0x2B, 0x99, 0x58, 0xC2, 0x1F, 0x1E, 0xC8, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x23 },
    { 0x22, 0x53, 0x0E, 0x8A, 0x30, 0x14, 0x06, 0x1D, 0x7A, 0x5C, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x06, 0x00, 0x1C, 0x79, 0x40, 0x02, 0x00, 0x4B, 0x79, 0x58, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC2, 0x89, 0x2A, 0x89, 0x49, 0xC2, 0x16, 0x1C, 0xB8, 0x7C, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x23 },
    { 0xC2, 0x17, 0x3D, 0x6A, 0x00, 0xC4, 0x2E, 0x2D, 0xC9, 0x20, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x06, 0x1E, 0x1C, 0x99, 0x00, 0x02, 0x3A, 0x4C, 0x79, 0x00, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x84, 0x40, 0x3B, 0x5A, 0x6F, 0x81, 0x0E, 0x3B, 0x5A, 0x7F, 0x0B, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x84, 0x40, 0x3B, 0x5A, 0x63, 0x81, 0x00, 0x3B, 0x5A, 0x7F, 0x01, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x8C, 0x80, 0x05, 0xEA, 0x59, 0x82, 0x0A, 0x3C, 0xAA, 0x64, 0x07, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x85, 0x40, 0x0D, 0xEC, 0x71, 0x84, 0x58, 0x3E, 0xCB, 0x7C, 0x01, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x8A, 0xC0, 0x0C, 0xDC, 0x50, 0x88, 0x58, 0x3D, 0xDA, 0x7C, 0x01, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC9, 0x40, 0x2B, 0x78, 0x42, 0xC2, 0x04, 0x4C, 0x8A, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x1A },
    { 0x2A, 0x0E, 0x17, 0x89, 0x28, 0x22, 0x0C, 0x1B, 0x09, 0x70, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE7, 0x9B, 0x08, 0x08, 0x26, 0xE2, 0x06, 0x0A, 0x08, 0x70, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC5, 0x05, 0x00, 0xFC, 0x40, 0x84, 0x00, 0x00, 0xDC, 0x50, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x86, 0x40, 0x5D, 0x5A, 0x41, 0x81, 0x00, 0x0B, 0x5A, 0x7F, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    /* 0x10 */
    { 0xED, 0x00, 0x7B, 0xC8, 0x40, 0xE1, 0x99, 0x4A, 0xE9, 0x7E, 0x07, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE8, 0x4F, 0x3A, 0xD7, 0x7C, 0xE2, 0x97, 0x49, 0xF9, 0x7D, 0x05, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE1, 0x10, 0x2F, 0xF7, 0x7D, 0xF3, 0x45, 0x8F, 0xC7, 0x62, 0x07, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x01, 0x8C, 0x9F, 0xDA, 0x70, 0xE4, 0x50, 0x9F, 0xDA, 0x6A, 0x09, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x08, 0xD5, 0x9D, 0xA5, 0x45, 0xE2, 0x3F, 0x9F, 0xD6, 0x49, 0x07, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE5, 0x0F, 0x7D, 0xB8, 0x2E, 0xA2, 0x0F, 0x7C, 0xC7, 0x61, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xF2, 0x2A, 0x9F, 0xDB, 0x01, 0xE1, 0x04, 0x8F, 0xD7, 0x62, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x88, 0x9C, 0x50, 0x64, 0xE2, 0x18, 0x70, 0xC4, 0x7C, 0x0B, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x02, 0xA3, 0x0D, 0xDA, 0x01, 0xC2, 0x35, 0x5D, 0x58, 0x00, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x18 },
    { 0x42, 0x55, 0x3E, 0xEB, 0x24, 0xD4, 0x08, 0x0D, 0xA9, 0x71, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x18 },
    { 0xC2, 0x00, 0x2B, 0x17, 0x51, 0xC2, 0x1E, 0x4D, 0x97, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x19 },
    { 0xC6, 0x01, 0x2D, 0xA7, 0x44, 0xC2, 0x06, 0x0E, 0xA7, 0x79, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC2, 0x0C, 0x06, 0x06, 0x55, 0xC2, 0x3F, 0x09, 0x86, 0x7D, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x0A },
    { 0xC2, 0x2E, 0x4F, 0x77, 0x00, 0xC4, 0x08, 0x0E, 0x98, 0x59, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC2, 0x30, 0x4F, 0xCA, 0x01, 0xC4, 0x0D, 0x0E, 0xB8, 0x7F, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC4, 0x29, 0x4F, 0xCA, 0x03, 0xC8, 0x0D, 0x0C, 0xB7, 0x7D, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x0B },
    /* 0x20 */
    { 0xC2, 0x40, 0x3C, 0x96, 0x58, 0xC4, 0xDE, 0x0E, 0xC7, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x20 },
    { 0x31, 0x13, 0x2D, 0xD7, 0x3C, 0xE2, 0x18, 0x2E, 0xB8, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x22, 0x86, 0x0D, 0xD7, 0x50, 0xE4, 0x18, 0x5E, 0xB8, 0x7C, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x28 },
    { 0xF2, 0x0A, 0x0D, 0xD7, 0x40, 0xE4, 0x1F, 0x5E, 0xB8, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xF2, 0x09, 0x4B, 0xD6, 0x48, 0xE4, 0x1F, 0x1C, 0xB8, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x28 },
    { 0x62, 0x11, 0x0C, 0xE6, 0x3C, 0xE4, 0x1F, 0x0C, 0xC8, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x12, 0x3D, 0xE6, 0x34, 0xE4, 0x1F, 0x7D, 0xB8, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x13, 0x3D, 0xE6, 0x34, 0xE4, 0x1F, 0x5D, 0xB8, 0x7D, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xA2, 0x40, 0x5D, 0xBA, 0x3F, 0xE2, 0x00, 0x8F, 0xD8, 0x79, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x40, 0x3D, 0xDA, 0x3B, 0xE1, 0x00, 0x7E, 0xD8, 0x7A, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x62, 0x00, 0x6D, 0xFA, 0x5D, 0xE2, 0x00, 0x8F, 0xC8, 0x79, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE1, 0x00, 0x4E, 0xDB, 0x4A, 0xE3, 0x18, 0x6F, 0xE9, 0x7E, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE1, 0x00, 0x4E, 0xDB, 0x66, 0xE2, 0x00, 0x7F, 0xE9, 0x7E, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x02, 0x0F, 0x66, 0xAA, 0x51, 0x02, 0x64, 0x29, 0xF9, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x04 },
    { 0x16, 0x4A, 0x04, 0xBA, 0x39, 0xC2, 0x58, 0x2D, 0xCA, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0x02, 0x00, 0x01, 0x7A, 0x79, 0x02, 0x3F, 0x28, 0xEA, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    /* 0x30 */
    { 0x62, 0x53, 0x9C, 0xBA, 0x31, 0x62, 0x5B, 0xAD, 0xC9, 0x55, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xF2, 0x40, 0x6E, 0xDA, 0x49, 0xE2, 0x13, 0x8F, 0xF9, 0x7D, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x40, 0x8F, 0xFA, 0x50, 0xF2, 0x04, 0x7F, 0xFA, 0x7D, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0xA0, 0xCE, 0x5B, 0x02, 0xE2, 0x32, 0x7F, 0xFB, 0x3D, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE6, 0x80, 0x9C, 0x99, 0x42, 0xE2, 0x04, 0x7D, 0x78, 0x60, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xEA, 0xA0, 0xAC, 0x67, 0x02, 0xE2, 0x00, 0x7C, 0x7A, 0x7C, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE7, 0x94, 0xAD, 0xB7, 0x03, 0xE2, 0x00, 0x7C, 0xBA, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC3, 0x3F, 0x4B, 0xE9, 0x7E, 0xC1, 0x3F, 0x9B, 0xF9, 0x7F, 0x0B, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x06 },
    { 0xB2, 0x20, 0xAD, 0xE9, 0x00, 0x62, 0x05, 0x8F, 0xC8, 0x68, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xF2, 0x00, 0x8F, 0xFB, 0x50, 0xF6, 0x47, 0x8F, 0xE9, 0x68, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xF2, 0x00, 0xAF, 0x88, 0x58, 0xF2, 0x54, 0x6E, 0xC9, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xF2, 0x2A, 0x9F, 0x98, 0x01, 0xE2, 0x84, 0x4E, 0x78, 0x6C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x02, 0x9F, 0xB8, 0x48, 0x22, 0x89, 0x9F, 0xE8, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x2A, 0x7F, 0xB8, 0x01, 0xE4, 0x00, 0x0D, 0xC5, 0x7C, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x28, 0x8E, 0xE8, 0x01, 0xF2, 0x00, 0x4D, 0xD6, 0x7D, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x62, 0x23, 0x8F, 0xEA, 0x00, 0xF2, 0x00, 0x5E, 0xD9, 0x7C, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    /* 0x40 */
    { 0xB4, 0x26, 0x6E, 0x98, 0x01, 0x62, 0x00, 0x7D, 0xC8, 0x7D, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x2E, 0x20, 0xD9, 0x01, 0xF2, 0x0F, 0x90, 0xF8, 0x78, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x28, 0x7E, 0xF8, 0x01, 0xE2, 0x23, 0x8E, 0xE8, 0x7D, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xB8, 0x28, 0x9E, 0x98, 0x01, 0x62, 0x00, 0x3D, 0xC8, 0x7D, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x62, 0x00, 0x8E, 0xC9, 0x3D, 0xE6, 0x00, 0x7E, 0xD8, 0x68, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x00, 0x5F, 0xF9, 0x48, 0xE6, 0x98, 0x8F, 0xF8, 0x7D, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x62, 0x0C, 0x6E, 0xD8, 0x3D, 0x2A, 0x06, 0x7D, 0xD8, 0x58, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x00, 0x7E, 0x89, 0x38, 0xE6, 0x84, 0x80, 0xF8, 0x68, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x80, 0x6C, 0xD9, 0x30, 0xE2, 0x00, 0x8D, 0xC8, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x80, 0x88, 0x48, 0x40, 0xE2, 0x0A, 0x7D, 0xA8, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x00, 0x77, 0xC5, 0x54, 0xE2, 0x00, 0x9E, 0xD7, 0x70, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x80, 0x86, 0xB9, 0x64, 0xE2, 0x05, 0x9F, 0xD7, 0x78, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x00, 0x68, 0x68, 0x56, 0xE2, 0x08, 0x9B, 0xB3, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x00, 0xA6, 0x87, 0x41, 0xE2, 0x0A, 0x7E, 0xC9, 0x7C, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x80, 0x9A, 0xB8, 0x48, 0xE2, 0x00, 0x9E, 0xF9, 0x60, 0x09, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x80, 0x8E, 0x64, 0x68, 0xE2, 0x28, 0x6F, 0x73, 0x7C, 0x01, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    /* 0x50 */
    { 0xE8, 0x00, 0x7D, 0x99, 0x54, 0xE6, 0x80, 0x80, 0xF8, 0x7C, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE6, 0x00, 0x9F, 0xB9, 0x6D, 0xE1, 0x00, 0x8F, 0xC8, 0x7D, 0x02, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x00, 0x09, 0x68, 0x4A, 0xE2, 0x2B, 0x9E, 0xF3, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC4, 0x00, 0x99, 0xE8, 0x3B, 0xE2, 0x25, 0x6F, 0x93, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE6, 0x00, 0x6F, 0xDA, 0x69, 0xE2, 0x05, 0x2F, 0xD8, 0x6A, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xEC, 0x60, 0x9D, 0xC7, 0x00, 0xE2, 0x21, 0x7F, 0xC9, 0x7C, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE3, 0x00, 0x0F, 0xF7, 0x7D, 0xE1, 0x3F, 0x0F, 0xA7, 0x01, 0x0D, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0xA9, 0x0F, 0xA8, 0x02, 0xE2, 0x3C, 0x5F, 0xDA, 0x3C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE8, 0x40, 0x0D, 0x89, 0x7D, 0xE2, 0x17, 0x7E, 0xD9, 0x7C, 0x07, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE1, 0x00, 0xDF, 0x8A, 0x56, 0xE2, 0x5E, 0xCF, 0xBA, 0x7E, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE2, 0x00, 0x0B, 0x68, 0x60, 0xE2, 0x01, 0x9E, 0xB8, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xEA, 0x00, 0xAE, 0xAB, 0x49, 0xE2, 0x00, 0xAE, 0xBA, 0x6C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xEB, 0x80, 0x8C, 0xCB, 0x3A, 0xE2, 0x86, 0xAF, 0xCA, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE5, 0x40, 0xDB, 0x3B, 0x3C, 0xE2, 0x80, 0xBE, 0xCA, 0x71, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE4, 0x00, 0x9E, 0xAA, 0x3D, 0xE1, 0x43, 0x0F, 0xBA, 0x7E, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE7, 0x40, 0xEC, 0xCA, 0x44, 0xE2, 0x03, 0xBF, 0xBA, 0x66, 0x02, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    /* 0x60 */
    { 0xEA, 0x00, 0x68, 0xB8, 0x48, 0xE2, 0x0A, 0x8E, 0xB8, 0x7C, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x61, 0x00, 0xBE, 0x99, 0x7E, 0xE3, 0x40, 0xCF, 0xCA, 0x7D, 0x09, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xCD, 0x00, 0x0B, 0x00, 0x48, 0xC2, 0x58, 0x0C, 0x00, 0x7C, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x1C },
    { 0xE2, 0x00, 0x0E, 0x00, 0x52, 0xE2, 0x58, 0x5F, 0xD0, 0x7D, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xCC, 0x00, 0x7D, 0xDA, 0x40, 0xC2, 0x00, 0x5E, 0x9B, 0x58, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE9, 0xC0, 0xEE, 0xD8, 0x43, 0xE2, 0x05, 0xDD, 0xAA, 0x70, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xDA, 0x00, 0x8F, 0xAC, 0x4A, 0x22, 0x05, 0x8D, 0x8A, 0x75, 0x02, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x62, 0x8A, 0xCB, 0x7A, 0x74, 0xE6, 0x56, 0xAF, 0xDB, 0x70, 0x02, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xC2, 0x41, 0xAC, 0x5B, 0x5B, 0xC2, 0x80, 0x0D, 0xCB, 0x7D, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x12 },
    { 0x75, 0x00, 0x0E, 0xCB, 0x5A, 0xE2, 0x1E, 0x0A, 0xC9, 0x7D, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x10 },
    { 0x41, 0x00, 0x0E, 0xEA, 0x53, 0xC2, 0x00, 0x08, 0xCA, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x07 },
    { 0xC1, 0x40, 0x0C, 0x59, 0x6A, 0xC2, 0x80, 0x3C, 0xAB, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x0D },
    { 0x4B, 0x00, 0x0A, 0xF5, 0x61, 0xC2, 0x19, 0x0C, 0xE9, 0x7C, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x07 },
    { 0x62, 0x00, 0x7F, 0xD8, 0x54, 0xEA, 0x00, 0x8F, 0xD8, 0x7D, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE1, 0x00, 0x7F, 0xD9, 0x56, 0xE1, 0x00, 0x8F, 0xD8, 0x7E, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0xE1, 0x00, 0x7F, 0xD9, 0x56, 0xE1, 0x00, 0x8F, 0xD8, 0x7E, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    /* 0x70 */
    { 0xCF, 0x40, 0x09, 0xEA, 0x54, 0xC4, 0x00, 0x0C, 0xDB, 0x64, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0xCF, 0x40, 0x0C, 0xAA, 0x54, 0xC4, 0x00, 0x18, 0xF9, 0x64, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0xC9, 0x0E, 0x88, 0xD9, 0x3E, 0xC2, 0x08, 0x1A, 0xEA, 0x6C, 0x0C, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 },
    { 0x03, 0x00, 0x15, 0x00, 0x64, 0x02, 0x00, 0x08, 0x00, 0x7C, 0x09, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x01, 0x00, 0x47, 0xD7, 0x6C, 0x01, 0x3F, 0x0C, 0xFB, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x04 },
    { 0x00, 0x00, 0x36, 0x67, 0x7C, 0x01, 0x3F, 0x0E, 0xFA, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 },
    { 0x02, 0x00, 0x36, 0x68, 0x7C, 0x01, 0x3F, 0x0E, 0xFA, 0x7C, 0x00, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 },
    { 0xCB, 0x00, 0xAF, 0x00, 0x7E, 0xC0, 0x00, 0xC0, 0x06, 0x7F, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x0F },
    { 0x05, 0x0D, 0x80, 0xA6, 0x7F, 0x0B, 0x38, 0xA9, 0xD8, 0x00, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x04 },
    { 0x0F, 0x00, 0x90, 0xFA, 0x68, 0x06, 0x00, 0xA7, 0x39, 0x54, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x06 },
    { 0xC9, 0x15, 0xDD, 0xFF, 0x7C, 0x00, 0x00, 0xE7, 0xFC, 0x6C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x38 },
    { 0x48, 0x3C, 0x30, 0xF6, 0x03, 0x0A, 0x38, 0x97, 0xE8, 0x00, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x04 },
    { 0x07, 0x80, 0x0B, 0xC8, 0x65, 0x02, 0x3F, 0x0C, 0xEA, 0x7C, 0x0F, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 },
    { 0x00, 0x21, 0x66, 0x40, 0x03, 0x00, 0x3F, 0x47, 0x00, 0x00, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x08, 0x00, 0x0B, 0x3C, 0x7C, 0x08, 0x3F, 0x06, 0xF3, 0x00, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x00, 0x3F, 0x4C, 0xFB, 0x00, 0x00, 0x3F, 0x0A, 0xE9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 }
};

static const AdLibInstrument g_gmPercussionInstruments[39] = {
    { 0x1A, 0x3F, 0x15, 0x05, 0x7C, 0x02, 0x21, 0x2B, 0xE4, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x06 },
    { 0x11, 0x12, 0x04, 0x07, 0x7C, 0x02, 0x23, 0x0B, 0xE5, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 },
    { 0x0A, 0x3F, 0x0B, 0x01, 0x7C, 0x1F, 0x1C, 0x46, 0xD0, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x01 },
    { 0x00, 0x3F, 0x0F, 0x00, 0x7C, 0x10, 0x12, 0x07, 0x00, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x0F, 0x3F, 0x0B, 0x00, 0x7C, 0x1F, 0x0F, 0x19, 0xD0, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x00, 0x3F, 0x1F, 0x00, 0x7E, 0x1F, 0x16, 0x07, 0x00, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0x12, 0x3F, 0x05, 0x06, 0x7C, 0x03, 0x1F, 0x4A, 0xD9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0xCF, 0x7F, 0x08, 0xFF, 0x7E, 0x00, 0xC7, 0x2D, 0xF7, 0x73, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x12, 0x3F, 0x05, 0x06, 0x7C, 0x43, 0x21, 0x0C, 0xE9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0xCF, 0x7F, 0x08, 0xCF, 0x7E, 0x00, 0x45, 0x2A, 0xF8, 0x4B, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x0C },
    { 0x12, 0x3F, 0x06, 0x17, 0x7C, 0x03, 0x27, 0x0B, 0xE9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0xCF, 0x7F, 0x08, 0xCD, 0x7E, 0x00, 0x40, 0x1A, 0x69, 0x63, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x0C },
    { 0x13, 0x3F, 0x05, 0x06, 0x7C, 0x03, 0x17, 0x0A, 0xD9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0x15, 0x3F, 0x05, 0x06, 0x7C, 0x03, 0x21, 0x0C, 0xE9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0xCF, 0x3F, 0x2B, 0xFB, 0x7E, 0xC0, 0x1E, 0x1A, 0xCA, 0x7F, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x10 },
    { 0x17, 0x3F, 0x04, 0x09, 0x7C, 0x03, 0x22, 0x0D, 0xE9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0xCF, 0x3F, 0x0F, 0x5E, 0x7C, 0xC6, 0x13, 0x00, 0xCA, 0x7F, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0xCF, 0x3F, 0x7E, 0x9D, 0x7C, 0xC8, 0xC0, 0x0A, 0xBA, 0x74, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x06 },
    { 0xCF, 0x3F, 0x4D, 0x9F, 0x7C, 0xC6, 0x00, 0x08, 0xDA, 0x5B, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x04 },
    { 0xCF, 0x3F, 0x5D, 0xAA, 0x7A, 0xC0, 0xA4, 0x67, 0x99, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0xCF, 0x3F, 0x4A, 0xFD, 0x7C, 0xCF, 0x00, 0x59, 0xEA, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x0F, 0x18, 0x0A, 0xFA, 0x57, 0x06, 0x07, 0x06, 0x39, 0x7C, 0x0A, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0xCF, 0x3F, 0x2B, 0xFC, 0x7C, 0xCC, 0xC6, 0x0B, 0xEA, 0x7F, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x10 },
    { 0x05, 0x1A, 0x04, 0x00, 0x7C, 0x12, 0x10, 0x0C, 0xEA, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x07 },
    { 0x04, 0x19, 0x04, 0x00, 0x7C, 0x12, 0x10, 0x2C, 0xEA, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x04 },
    { 0x04, 0x0A, 0x04, 0x00, 0x6C, 0x01, 0x07, 0x0D, 0xFA, 0x74, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x07 },
    { 0x15, 0x14, 0x05, 0x00, 0x7D, 0x01, 0x07, 0x5C, 0xE9, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 },
    { 0x10, 0x10, 0x05, 0x08, 0x7C, 0x01, 0x08, 0x0D, 0xEA, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x05 },
    { 0x11, 0x00, 0x06, 0x87, 0x7F, 0x02, 0x40, 0x09, 0x59, 0x68, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x08 },
    { 0x13, 0x26, 0x04, 0x6A, 0x7F, 0x01, 0x00, 0x08, 0x5A, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x08 },
    { 0xCF, 0x4E, 0x0C, 0xAA, 0x50, 0xC4, 0x00, 0x18, 0xF9, 0x54, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0xCF, 0x4E, 0x0C, 0xAA, 0x50, 0xC3, 0x00, 0x18, 0xF8, 0x54, 0x04, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0xCB, 0x3F, 0x8F, 0x00, 0x7E, 0xC5, 0x00, 0x98, 0xD6, 0x5F, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x0D },
    { 0x0C, 0x18, 0x87, 0xB3, 0x7F, 0x19, 0x10, 0x55, 0x75, 0x7C, 0x0E, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x05, 0x11, 0x15, 0x00, 0x64, 0x02, 0x08, 0x08, 0x00, 0x5C, 0x09, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0x04, 0x08, 0x15, 0x00, 0x48, 0x01, 0x08, 0x08, 0x00, 0x60, 0x08, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x02 },
    { 0xDA, 0x00, 0x53, 0x30, 0x68, 0x07, 0x1E, 0x49, 0xC4, 0x7E, 0x03, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 },
    { 0x1C, 0x00, 0x07, 0xBC, 0x6C, 0x0C, 0x14, 0x0B, 0x6A, 0x7E, 0x0B, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x03 },
    { 0x0A, 0x0E, 0x7F, 0x00, 0x7D, 0x13, 0x20, 0x28, 0x03, 0x7C, 0x06, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0, { 0, 0, 0, 0, 0, 0, 0, 0 }, 0x00 }
};

static const uint8_t g_gmPercussionInstrumentMap[128] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C,
    0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0xFF, 0xFF, 0x17, 0x18, 0x19, 0x1A,
    0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x20, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x21, 0x22, 0x23, 0xFF, 0xFF,
    0x24, 0x25, 0xFF, 0xFF, 0xFF, 0x26, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

static uint8_t g_volumeLookupTable[64][32];

static const uint8_t g_volumeTable[] = {
    0, 4, 7, 11,
    13, 16, 18, 20,
    22, 24, 26, 27,
    29, 30, 31, 33,
    34, 35, 36, 37,
    38, 39, 40, 41,
    42, 43, 44, 44,
    45, 46, 47, 47,
    48, 49, 49, 50,
    51, 51, 52, 53,
    53, 54, 54, 55,
    55, 56, 56, 57,
    57, 58, 58, 59,
    59, 60, 60, 60,
    61, 61, 62, 62,
    62, 63, 63, 63
};

/* --- MidiDriver::_mt32ToGm / _gmToMt32 (audio/mididrv.cpp) ---------------------------------- */
const uint8_t mididrv_mt32ToGm[128] = {
/*      0    1    2    3    4    5    6    7    8    9    A    B    C    D    E    F */
      0,   1,   0,   2,   4,   4,   5,   3,  16,  17,  18,  16,  16,  19,  20,  21, /* 0x */
      6,   6,   6,   7,   7,   7,   8, 112,  62,  62,  63,  63,  38,  38,  39,  39, /* 1x */
     88,  95,  52,  98,  97,  99,  14,  54, 102,  96,  53, 102,  81, 100,  14,  80, /* 2x */
     48,  48,  49,  45,  41,  40,  42,  42,  43,  46,  45,  24,  25,  28,  27, 104, /* 3x */
     32,  32,  34,  33,  36,  37,  35,  35,  79,  73,  72,  72,  74,  75,  64,  65, /* 4x */
     66,  67,  71,  71,  68,  69,  70,  22,  56,  59,  57,  57,  60,  60,  58,  61, /* 5x */
     61,  11,  11,  98,  14,   9,  14,  13,  12, 107, 107,  77,  78,  78,  76,  76, /* 6x */
     47, 117, 127, 118, 118, 116, 115, 119, 115, 112,  55, 124, 123,   0,  14, 117  /* 7x */
};

const uint8_t mididrv_gmToMt32[128] = {
/*      0    1    2    3    4    5    6    7    8    9    A    B    C    D    E    F */
      5,   1,   2,   7,   3,   5,  16,  21,  22, 101, 101,  97, 104, 103, 102,  20, /* 0x */
      8,   9,  11,  12,  14,  15,  87,  15,  59,  60,  61,  62,  67,  44,  79,  23, /* 1x */
     64,  67,  66,  70,  68,  69,  28,  31,  52,  54,  55,  56,  49,  51,  57, 112, /* 2x */
     48,  50,  45,  26,  34,  35,  45, 122,  89,  90,  94,  81,  92,  95,  24,  25, /* 3x */
     80,  78,  79,  78,  84,  85,  86,  82,  74,  72,  76,  77, 110, 107, 108,  76, /* 4x */
     47,  44, 111,  45,  44,  34,  44,  30,  32,  33,  88,  34,  35,  35,  38,  33, /* 5x */
     41,  36, 100,  37,  40,  34,  43,  40,  63,  21,  99, 105, 103,  86,  55,  84, /* 6x */
    101, 103, 100, 120, 117, 113,  99, 128, 128, 128, 128, 124, 123, 128, 128, 128, /* 7x */
};

static int lookupVolume(int a, int b)
{
    if (b == 0)
        return 0;

    if (b == 31)
        return a;

    if (a < -63 || a > 63) {
        return ar_muls(b, a + 1) >> 5;
    }

    if (b < 0) {
        if (a < 0) {
            return g_volumeLookupTable[-a][-b];
        } else {
            return -g_volumeLookupTable[a][-b];
        }
    } else {
        if (a < 0) {
            return -g_volumeLookupTable[-a][b];
        } else {
            return g_volumeLookupTable[a][b];
        }
    }
}

static void createLookupTable(void)
{
    int i, j;
    int sum;

    for (i = 0; i < 64; i++) {
        sum = i;
        for (j = 0; j < 32; j++) {
            g_volumeLookupTable[i][j] = (uint8_t)(sum >> 5);
            sum += i;
        }
    }
    for (i = 0; i < 64; i++)
        g_volumeLookupTable[i][0] = 0;
}

/* --- MidiDriver_ADLIB's members ------------------------------------------------------------ */
#define MERR_ALREADY_OPEN 4

static struct {
    uint8_t constructed;          /* the port's: the constructor has run */
    uint8_t _scummSmallHeader;
    uint8_t _regCache[256];
    void (*_adlibTimerProc)(void);
    int _timerCounter;
    uint16_t _channelTable2[9];
    int _voiceIndex;
    int _timerIncrease;
    int _timerThreshold;
    uint16_t _curNotTable[9];
    AdLibVoice _voices[9];
    AdlPart _parts[32];
    AdlPart _percussion;
    uint8_t _isOpen;
} drv;

/* AdLibPercussionChannel's own members: _notes, and _customInstruments (new'd in ScummVM; here a
 * slot in a pool, 0 = none) */
#define PERC_CUSTOM_POOL 16
static uint8_t percNotes[256];
static uint8_t percCustomSlot[256];
static AdLibInstrument percCustom[PERC_CUSTOM_POOL];
static int percCustomCount;

static const AdLibInstrument *percCustomInstrument(uint8_t note)
{
    return percCustomSlot[note] ? &percCustom[percCustomSlot[note] - 1] : 0;
}

/* forward declarations: the driver's private methods */
static void partKeyOn(AdlPart *part, const AdLibInstrument *instr, uint8_t note, uint8_t velocity,
                      const AdLibInstrument *second, uint8_t pan);
static void partKeyOff(AdlPart *part, uint8_t note);
static void adlibKeyOff(int chan);
static void adlibNoteOn(int chan, uint8_t note, int mod);
static void adlibNoteOnEx(int chan, uint8_t note, int mod);
static int adlibGetRegValueParam(int chan, uint8_t param);
static void adlibSetupChannel(int chan, const AdLibInstrument *instr, uint8_t vol1, uint8_t vol2);
static uint8_t adlibGetRegValue(uint8_t reg) { return drv._regCache[reg]; }
static void adlibSetParam(int channel, uint8_t param, int value);
static void adlibKeyOnOff(int channel);
static void adlibWrite(uint8_t reg, uint8_t value);
static void adlibPlayNote(int channel, int note);
static AdLibVoice *allocateVoice(uint8_t pri);
static void mcOff(AdLibVoice *voice);
static void linkMc(AdlPart *part, AdLibVoice *voice);
static void mcIncStuff(AdLibVoice *voice, Struct10 *s10, Struct11 *s11);
static void mcInitStuff(AdLibVoice *voice, Struct10 *s10, Struct11 *s11, uint8_t flags,
                        const uint8_t *ie);
static void struct10Init(Struct10 *s10, const uint8_t *ie);
static uint8_t struct10OnTimer(Struct10 *s10, Struct11 *s11);
static void struct10Setup(Struct10 *s10);
static int randomNr(int a);
static void mcKeyOn(AdLibVoice *voice, const AdLibInstrument *instr, uint8_t note, uint8_t velocity,
                    const AdLibInstrument *second, uint8_t pan);

/* ========================================================================================== */
/* MidiChannel: AdLibPart, and the AdLibPercussionChannel's overrides                          */
/* ========================================================================================== */

/* AdLibPart::AdLibPart */
static void adlpart_construct(AdlPart *p)
{
    memset(p, 0, sizeof(*p));
    p->_voice = 0;
    p->_pitchBend = 0;
    p->_pitchBendFactor = 2;
    p->_transposeEff = 0;
    p->_volEff = 0;
    p->_detuneEff = 0;
    p->_modWheel = 0;
    p->_pedal = 0;
    p->_program = 0;
    p->_priEff = 0;
    p->_pan = 64;
    p->_allocated = 0;
    p->_channel = 0;
}

/* AdLibPart::init (programChange is virtual: a no-op on the percussion channel) */
static void adlpart_init(AdlPart *p, uint8_t channel)
{
    p->_channel = channel;
    p->_priEff = 127;
    adl_programChange(p, 0);
}

/* AdLibPercussionChannel::init */
static void adlperc_init(AdlPart *p, uint8_t channel)
{
    adlpart_init(p, channel);
    p->_priEff = 0;
    p->_volEff = 127;

    /* Initialize the custom instruments data */
    memset(percNotes, 0, sizeof(percNotes));
    memset(percCustomSlot, 0, sizeof(percCustomSlot));
    percCustomCount = 0;
}

uint8_t adl_getNumber(AdlPart *mc)
{
    return mc->_channel;
}

void adl_release(AdlPart *mc)
{
    mc->_allocated = 0;
}

void adl_noteOff(AdlPart *mc, uint8_t note)
{
    if (mc->isPercussion) {
        /* AdLibPercussionChannel::noteOff */
        if (percCustomInstrument(note)) {
            note = percNotes[note];
        }
        /* This used to ignore note off events, since the builtin percussion instrument data
         * has a duration value, which causes the percussion notes to stop automatically.
         * This is not the case for (Groovie's) custom percussion instruments though. */
        APUSH(AP_NOTES);
        partKeyOff(mc, note);
        APOP();
        return;
    }
    /* AdLibPart::noteOff */
    APUSH(AP_NOTES);
    partKeyOff(mc, note);
    APOP();
}

void adl_noteOn(AdlPart *mc, uint8_t note, uint8_t velocity)
{
    if (mc->isPercussion) {
        /* AdLibPercussionChannel::noteOn */
        const AdLibInstrument *inst = 0;
        const AdLibInstrument *sec = 0;

        /* The custom instruments have priority over the default mapping */
        inst = percCustomInstrument(note);
        if (inst)
            note = percNotes[note];

        if (!inst) {
            /* Use the default GM to FM mapping as a fallback */
            uint8_t key = g_gmPercussionInstrumentMap[note];
            if (key != 0xFF) {
                inst = &g_gmPercussionInstruments[key];
            }
        }

        if (!inst) {
            /* debug(2, "No instrument FM definition for GM percussion key %d") */
            return;
        }

        APUSH(AP_NOTES);
        partKeyOn(mc, inst, note, velocity, sec, mc->_pan);
        APOP();
        return;
    }
    /* AdLibPart::noteOn */
    APUSH(AP_NOTES);
    partKeyOn(mc, &mc->_partInstr, note, velocity, 0, mc->_pan);
    APOP();
}

void adl_programChange(AdlPart *mc, uint8_t program)
{
    if (mc->isPercussion)
        return;                           /* AdLibPercussionChannel::programChange: { } */
    /* AdLibPart::programChange */
    if (program > 127)
        return;

    mc->_program = program;
    memcpy(&mc->_partInstr, &g_gmInstruments[program], sizeof(AdLibInstrument));
}

/* AdLibPart::pitchBend */
void adl_pitchBend(AdlPart *mc, int16_t bend)
{
    AdLibVoice *voice;

    mc->_pitchBend = bend;
    for (voice = mc->_voice; voice; voice = voice->_next) {
        adlibNoteOn(voice->_channel, (uint8_t)(voice->_note + mc->_transposeEff),
                    (mc->_pitchBend * mc->_pitchBendFactor >> 6) + mc->_detuneEff);
    }
}

/* AdLibPart::controlChange (the calls inside are virtual) */
void adl_controlChange(AdlPart *mc, uint8_t control, uint8_t value)
{
    switch (control) {
    case 0:
    case 32:
        /* Bank select. Not supported */
        break;
    case 1:
        adl_modulationWheel(mc, value);
        break;
    case 7:
        adl_volume(mc, value);
        break;
    case 10:
        adl_panPosition(mc, value);
        break;
    case 16:
        adl_pitchBendFactor(mc, value);
        break;
    case 17:
        adl_detune(mc, value);
        break;
    case 18:
        adl_priority(mc, value);
        break;
    case 64:
        adl_sustain(mc, value > 0);
        break;
    case 91:
        /* Effects level. Not supported. */
        break;
    case 93:
        /* Chorus level. Not supported. */
        break;
    case 119:
        /* Unknown, used in Simon the Sorcerer 2 */
        break;
    case 121:
        /* reset all controllers */
        adl_modulationWheel(mc, 0);
        adl_pitchBendFactor(mc, 0);
        adl_detune(mc, 0);
        adl_sustain(mc, 0);
        break;
    case 123:
        adl_allNotesOff(mc);
        break;
    default:
        /* warning("AdLib: Unknown control change message %d (%d)") */
        break;
    }
}

void adl_modulationWheel(AdlPart *mc, uint8_t value)
{
    AdLibVoice *voice;

    if (mc->isPercussion)
        return;                           /* AdLibPercussionChannel: { } */
    /* AdLibPart::modulationWheel */
    mc->_modWheel = value;
    for (voice = mc->_voice; voice; voice = voice->_next) {
        if (voice->_s10a.active && voice->_s11a.flag0x40)
            voice->_s10a.modWheel = (int8_t)(mc->_modWheel >> 2);
        if (voice->_s10b.active && voice->_s11b.flag0x40)
            voice->_s10b.modWheel = (int8_t)(mc->_modWheel >> 2);
    }
}

/* AdLibPart::volume */
void adl_volume(AdlPart *mc, uint8_t value)
{
    AdLibVoice *voice;

    mc->_volEff = value;
    for (voice = mc->_voice; voice; voice = voice->_next) {
        adlibSetParam(voice->_channel, 0, g_volumeTable[g_volumeLookupTable[voice->_vol2][mc->_volEff >> 2]]);
        if (voice->_twoChan) {
            adlibSetParam(voice->_channel, 13, g_volumeTable[g_volumeLookupTable[voice->_vol1][mc->_volEff >> 2]]);
        }
    }
}

/* AdLibPart::panPosition */
void adl_panPosition(AdlPart *mc, uint8_t value)
{
    mc->_pan = value;
}

void adl_pitchBendFactor(AdlPart *mc, uint8_t value)
{
    AdLibVoice *voice;

    if (mc->isPercussion)
        return;                           /* AdLibPercussionChannel: { } */
    /* AdLibPart::pitchBendFactor */
    mc->_pitchBendFactor = value;
    for (voice = mc->_voice; voice; voice = voice->_next) {
        adlibNoteOn(voice->_channel, (uint8_t)(voice->_note + mc->_transposeEff),
                    (mc->_pitchBend * mc->_pitchBendFactor >> 6) + mc->_detuneEff);
    }
}

void adl_detune(AdlPart *mc, int16_t value)
{
    int shr = 6;
    AdLibVoice *voice;

    if (mc->isPercussion)
        return;                           /* AdLibPercussionChannel: { } */
    /* AdLibPart::detune */
    mc->_detuneEff = value;
    for (voice = mc->_voice; voice; voice = voice->_next) {
        adlibNoteOn(voice->_channel, (uint8_t)(voice->_note + mc->_transposeEff),
                    ((mc->_pitchBend * mc->_pitchBendFactor) >> shr) + mc->_detuneEff);
    }
}

/* AdLibPart::transpose */
void adl_transpose(AdlPart *mc, int8_t value)
{
    int shr = 6;
    AdLibVoice *voice;

    mc->_transposeEff = value;
    for (voice = mc->_voice; voice; voice = voice->_next) {
        adlibNoteOn(voice->_channel, (uint8_t)(voice->_note + mc->_transposeEff),
                    (mc->_pitchBend * mc->_pitchBendFactor >> shr) + mc->_detuneEff);
    }
}

void adl_priority(AdlPart *mc, uint8_t value)
{
    if (mc->isPercussion)
        return;                           /* AdLibPercussionChannel: { } */
    /* AdLibPart::priority */
    mc->_priEff = value;
}

void adl_sustain(AdlPart *mc, int value)
{
    AdLibVoice *voice;

    if (mc->isPercussion)
        return;                           /* AdLibPercussionChannel: { } */
    /* AdLibPart::sustain */
    mc->_pedal = (uint8_t)(value != 0);
    if (!value) {
        for (voice = mc->_voice; voice; voice = voice->_next) {
            if (voice->_waitForPedal)
                mcOff(voice);
        }
    }
}

/* AdLibPart::effectLevel, chorusLevel: not supported */
void adl_effectLevel(AdlPart *mc, uint8_t value)
{
}

void adl_chorusLevel(AdlPart *mc, uint8_t value)
{
}

/* MidiChannel::bankSelect: {} */
void adl_bankSelect(AdlPart *mc, uint8_t bank)
{
}

/* AdLibPart::allNotesOff */
void adl_allNotesOff(AdlPart *mc)
{
    while (mc->_voice)
        mcOff(mc->_voice);
}


void adl_sysEx_customInstrument(AdlPart *mc, uint32_t type, const uint8_t *instr, uint32_t dataSize)
{
    if (mc->isPercussion) {
        /* AdLibPercussionChannel::sysEx_customInstrument */
        if (type == MKTAG('A', 'D', 'L', 'P') && instr && dataSize) {
            uint8_t note = instr[0];
            AdLibInstrument *ci;
            percNotes[note] = instr[1];

            /* Allocate memory for the new instruments */
            if (!percCustomSlot[note]) {
                if (percCustomCount >= PERC_CUSTOM_POOL) {
                    plat_error("adlib: percussion custom instrument pool full");
                    return;
                }
                percCustomSlot[note] = (uint8_t)(++percCustomCount);
                memset(&percCustom[percCustomSlot[note] - 1], 0, sizeof(AdLibInstrument));
            }

            /* Save the new instrument data */
            ci = &percCustom[percCustomSlot[note] - 1];
            ci->modCharacteristic     = instr[2];
            ci->modScalingOutputLevel = instr[3];
            ci->modAttackDecay        = instr[4];
            ci->modSustainRelease     = instr[5];
            ci->modWaveformSelect     = instr[6];
            ci->carCharacteristic     = instr[7];
            ci->carScalingOutputLevel = instr[8];
            ci->carAttackDecay        = instr[9];
            ci->carSustainRelease     = instr[10];
            ci->carWaveformSelect     = instr[11];
            ci->feedback              = instr[12];
        }
        /* else: warning("AdLibPercussionChannel: Receiving '%s' instrument data") */
        return;
    }
    /* AdLibPart::sysEx_customInstrument */
    if (type == MKTAG('A', 'D', 'L', ' ') && instr && dataSize == sizeof(AdLibInstrument))
        memcpy(&mc->_partInstr, instr, sizeof(AdLibInstrument));
    /* else: warning("AdLibPart: Receiving '%s' instrument data") */
}

/* ========================================================================================== */
/* MidiDriver_ADLIB                                                                            */
/* ========================================================================================== */

/* MidiDriver_ADLIB::MidiDriver_ADLIB (the voices' constructor: memset) */
static void construct(void)
{
    unsigned i;

    memset(&drv, 0, sizeof(drv));
    drv._scummSmallHeader = 0;

    drv._timerCounter = 0;
    drv._voiceIndex = -1;
    for (i = 0; i < 9; ++i) {
        drv._curNotTable[i] = 0;
    }

    for (i = 0; i < 32; ++i) {
        adlpart_construct(&drv._parts[i]);
        adlpart_init(&drv._parts[i], (uint8_t)(i + ((i >= 9) ? 1 : 0)));
    }
    adlpart_construct(&drv._percussion);
    drv._percussion.isPercussion = 1;
    adlperc_init(&drv._percussion, 9);
    drv._timerIncrease = 0xD69;
    drv._timerThreshold = 0x411B;
    drv._adlibTimerProc = 0;
    drv._isOpen = 0;
    drv.constructed = 1;
}

/* new MidiDriver_ADLIB(): a driver from scratch, whatever the one before left */
void adl_create(void)
{
    construct();
}

/* MidiDriver_ADLIB::open (after the constructor, unless already constructed) */
int adl_open(void)
{
    int i;
    AdLibVoice *voice;

    if (!drv.constructed)
        construct();
    if (drv._isOpen)
        return MERR_ALREADY_OPEN;

    drv._isOpen = 1;

    for (i = 0, voice = drv._voices; i != 9; i++, voice++) {
        voice->_channel = (uint8_t)i;
        voice->_s11a.s10 = &voice->_s10b;
        voice->_s11b.s10 = &voice->_s10a;
    }

    /* _opl = OPL::Config::create(); _opl->init(); _regCache = calloc(256, 1) */
    memset(drv._regCache, 0, sizeof(drv._regCache));

    adlibWrite(8, 0x40);
    adlibWrite(0xBD, 0x00);
    adlibWrite(1, 0x20);
    createLookupTable();

    /* _opl->start(onTimer): the platform calls adl_onTimer from now on */
    return 0;
}

/* MidiDriver_ADLIB::close, then the destructor (the next use constructs it again) */
void adl_close(void)
{
    unsigned i;

    if (!drv._isOpen)
        return;
    drv._isOpen = 0;

    /* Stop the OPL timer: the platform stops calling adl_onTimer */
    for (i = 0; i < 9; ++i) {
        if (drv._voices[i]._part)
            mcOff(&drv._voices[i]);
    }

    /* Turn off the OPL emulation; the destructor */
    drv.constructed = 0;
}

/* MidiDriver_ADLIB::send(uint32) -> send(chan, b) */
void adl_send(uint32_t b)
{
    int8_t chan = (int8_t)(b & 0xF);
    uint32_t bb = b & 0xFFFFFFF0;
    /*byte param3 = (byte) ((b >> 24) & 0xFF);*/
    uint8_t param2 = (uint8_t)((bb >> 16) & 0xFF);
    uint8_t param1 = (uint8_t)((bb >>  8) & 0xFF);
    uint8_t cmd    = (uint8_t)(bb & 0xF0);

    AdlPart *part;
    if (chan == 9)
        part = &drv._percussion;
    else
        part = &drv._parts[chan];

    switch (cmd) {
    case 0x80: /* Note Off */
        adl_noteOff(part, param1);
        break;
    case 0x90: /* Note On */
        adl_noteOn(part, param1, param2);
        break;
    case 0xA0: /* Aftertouch */
        break; /* Not supported. */
    case 0xB0: /* Control Change */
        adl_controlChange(part, param1, param2);
        break;
    case 0xC0: /* Program Change */
        adl_programChange(part, param1);
        break;
    case 0xD0: /* Channel Pressure */
        break; /* Not supported. */
    case 0xE0: /* Pitch Bend */
        adl_pitchBend(part, (int16_t)((param1 | (param2 << 7)) - 0x2000));
        break;
    case 0xF0: /* SysEx */
        /* warning("MidiDriver_ADLIB: Receiving SysEx command on a send() call") */
        break;
    default:
        break;
    }
}

/* MidiDriver_ADLIB::property */
uint32_t adl_property(int prop, uint32_t param)
{
    if (!drv.constructed)
        construct();
    switch (prop) {
    case ADL_PROP_OLD_ADLIB: /* Older games used a different operator volume algorithm */
        drv._scummSmallHeader = (uint8_t)(param > 0);
        if (drv._scummSmallHeader) {
            drv._timerIncrease = 473;
            drv._timerThreshold = 1000;
        } else {
            drv._timerIncrease = 0xD69;
            drv._timerThreshold = 0x411B;
        }
        return 1;

    case ADL_PROP_SCUMM_OPL3: /* Sam&Max OPL3 support: OPL2 only here */
        return 1;

    default:
        break;
    }

    return 0;
}

/* MidiDriver_ADLIB::allocateChannel */
AdlPart *adl_allocateChannel(void)
{
    AdlPart *part;
    unsigned i;

    for (i = 0; i < 32; ++i) {
        part = &drv._parts[i];
        if (!part->_allocated) {
            part->_allocated = 1;        /* allocate() */
            return part;
        }
    }
    return 0;
}

/* MidiDriver_ADLIB::getPercussionChannel */
AdlPart *adl_getPercussionChannel(void)
{
    return &drv._percussion;
}

/* All the code brought over from IMuseAdLib */

static void adlibWrite(uint8_t reg, uint8_t value)
{
    if (drv._regCache[reg] == value) {
        return;
    }
    drv._regCache[reg] = value;

    plat_opl_write(reg, value);
}

/* MidiDriver_ADLIB::onTimer */
void adl_onTimer(void)
{
    APUSH(AP_IMUSE);
    if (drv._adlibTimerProc)
        (*drv._adlibTimerProc)();
    APOP();
    APUSH(AP_VOICES);

    drv._timerCounter += drv._timerIncrease;
    while (drv._timerCounter >= drv._timerThreshold) {
        AdLibVoice *voice;
        int i;
        drv._timerCounter -= drv._timerThreshold;
        voice = drv._voices;
        for (i = 0; i != 9; i++, voice++) {
            if (!voice->_part)
                continue;
            if (voice->_duration && (voice->_duration = (int16_t)(voice->_duration - 0x11)) <= 0) {
                mcOff(voice);
                APOP();
                return;
            }
            if (voice->_s10a.active) {
                mcIncStuff(voice, &voice->_s10a, &voice->_s11a);
            }
            if (voice->_s10b.active) {
                mcIncStuff(voice, &voice->_s10b, &voice->_s11b);
            }
        }
    }
    APOP();
}

/* MidiDriver_ADLIB::setTimerCallback */
void adl_setTimerCallback(void (*proc)(void))
{
    if (!drv.constructed)
        construct();
    drv._adlibTimerProc = proc;
}

static void mcOff(AdLibVoice *voice)
{
    AdLibVoice *tmp;

    adlibKeyOff(voice->_channel);

    tmp = voice->_prev;

    if (voice->_next)
        voice->_next->_prev = tmp;
    if (tmp)
        tmp->_next = voice->_next;
    else
        voice->_part->_voice = voice->_next;
    voice->_part = 0;
}

static void mcIncStuff(AdLibVoice *voice, Struct10 *s10, Struct11 *s11)
{
    uint8_t code;
    AdlPart *part = voice->_part;

    code = struct10OnTimer(s10, s11);

    if (code & 1) {
        switch (s11->param) {
        case 0:
            voice->_vol2 = (uint8_t)(s10->startValue + s11->modifyVal);
            if (!drv._scummSmallHeader) {
                adlibSetParam(voice->_channel, 0,
                              g_volumeTable[g_volumeLookupTable[voice->_vol2]
                                                               [part->_volEff >> 2]]);
            } else {
                adlibSetParam(voice->_channel, 0, voice->_vol2);
            }
            break;
        case 13:
            voice->_vol1 = (uint8_t)(s10->startValue + s11->modifyVal);
            if (voice->_twoChan && !drv._scummSmallHeader) {
                adlibSetParam(voice->_channel, 13,
                              g_volumeTable[g_volumeLookupTable[voice->_vol1]
                                                               [part->_volEff >> 2]]);
            } else {
                adlibSetParam(voice->_channel, 13, voice->_vol1);
            }
            break;
        case 30:
            s11->s10->modWheel = (int8_t)s11->modifyVal;
            break;
        case 31:
            s11->s10->unk3 = (int8_t)s11->modifyVal;
            break;
        default:
            adlibSetParam(voice->_channel, s11->param,
                          s10->startValue + s11->modifyVal);
            break;
        }
    }

    if (code & 2 && s11->flag0x10)
        adlibKeyOnOff(voice->_channel);
}

static void adlibKeyOff(int chan)
{
    uint8_t reg = (uint8_t)(chan + 0xB0);
    adlibWrite(reg, (uint8_t)(adlibGetRegValue(reg) & ~0x20));
}

static uint8_t struct10OnTimer(Struct10 *s10, Struct11 *s11)
{
    uint8_t result = 0;
    int i;

    if (s10->count && (s10->count = (int16_t)(s10->count - 17)) <= 0) {
        s10->active = 0;
        return 0;
    }

    i = s10->curVal + s10->speedHi;
    s10->speedLoCounter = (uint16_t)(s10->speedLoCounter + s10->speedLo);
    if (s10->speedLoCounter >= s10->speedLoMax) {
        s10->speedLoCounter = (uint16_t)(s10->speedLoCounter - s10->speedLoMax);
        i += s10->direction;
    }
    if (s10->curVal != i || s10->modWheel != s10->modWheelLast) {
        s10->curVal = (int16_t)i;
        s10->modWheelLast = s10->modWheel;
        i = lookupVolume(i, s10->modWheelLast);
        if (i != s11->modifyVal) {
            s11->modifyVal = (int16_t)i;
            result = 1;
        }
    }

    if (!(s10->numSteps = (uint16_t)(s10->numSteps - 1))) {
        s10->active++;
        if (s10->active > 4) {
            if (s10->loop) {
                s10->active = 1;
                result |= 2;
                struct10Setup(s10);
            } else {
                s10->active = 0;
            }
        } else {
            struct10Setup(s10);
        }
    }

    return result;
}

/* MidiDriver_ADLIB::adlibSetParam (primary = true: the OPL2) */
static void adlibSetParam(int channel, uint8_t param, int value)
{
    const AdLibSetParams *as;
    uint8_t reg;

    if (param <= 12) {
        reg = g_operator2Offsets[channel];
    } else if (param <= 25) {
        param -= 13;
        reg = g_operator1Offsets[channel];
    } else if (param <= 27) {
        param -= 13;
        reg = (uint8_t)channel;
    } else if (param == 28 || param == 29) {
        if (param == 28)
            value -= 15;
        else
            value -= 383;
        value *= 16;
        drv._channelTable2[channel] = (uint16_t)value;
        adlibPlayNote(channel, drv._curNotTable[channel] + value);
        return;
    } else {
        return;
    }

    as = &g_setParamTable[param];
    if (as->inversion)
        value = as->inversion - value;
    reg = (uint8_t)(reg + as->registerBase);
    adlibWrite(reg, (uint8_t)((adlibGetRegValue(reg) & ~as->mask) | (((uint8_t)value) << as->shift)));
}

static void adlibKeyOnOff(int channel)
{
    uint8_t val;
    uint8_t reg = (uint8_t)(channel + 0xB0);

    val = adlibGetRegValue(reg);
    adlibWrite(reg, (uint8_t)(val & ~0x20));
    adlibWrite(reg, (uint8_t)(val | 0x20));
}

static void struct10Setup(Struct10 *s10)
{
    int b, c, d, e, f, g, h;
    uint8_t t;

    b = s10->unk3;
    f = s10->active - 1;

    t = s10->tableA[f];
    e = g_numStepsTable[g_volumeLookupTable[t & 0x7F][b]];
    if (t & 0x80) {
        e = randomNr(e);
    }
    if (e == 0)
        e++;

    s10->numSteps = s10->speedLoMax = (uint16_t)e;

    if (f != 2) {
        c = s10->maxValue;
        g = s10->startValue;
        t = s10->tableB[f];
        d = lookupVolume(c, (t & 0x7F) - 31);
        if (t & 0x80) {
            d = randomNr(d);
        }
        if (d + g > c) {
            h = c - g;
        } else {
            h = d;
            if (d + g < 0)
                h = -g;
        }
        h -= s10->curVal;
    } else {
        h = 0;
    }

    s10->speedHi = (int16_t)ar_divs(h, e, 0);
    if (h < 0) {
        h = -h;
        s10->direction = -1;
    } else {
        s10->direction = 1;
    }

    {
        int32_t r;
        ar_divs(h, e, &r);
        s10->speedLo = (uint16_t)r;
    }
    s10->speedLoCounter = 0;
}

static void adlibPlayNote(int channel, int note)
{
    uint8_t old, oct, notex;
    uint8_t note2;
    int i;

    note2 = (uint8_t)((note >> 7) - 4);
    note2 = (note2 < 128) ? note2 : 0;

    oct = (uint8_t)(note2 / 12);
    if (oct > 7)
        oct = 7 << 2;
    else
        oct = (uint8_t)(oct << 2);
    notex = (uint8_t)(note2 % 12 + 3);

    old = adlibGetRegValue((uint8_t)(channel + 0xB0));
    if (old & 0x20) {
        old &= ~0x20;
        if (oct > old) {
            if (notex < 6) {
                notex += 12;
                oct -= 4;
            }
        } else if (oct < old) {
            if (notex > 11) {
                notex -= 12;
                oct += 4;
            }
        }
    }

    i = (notex << 3) + ((note >> 4) & 0x7);
    adlibWrite((uint8_t)(channel + 0xA0), g_noteFrequencies[i]);
    adlibWrite((uint8_t)(channel + 0xB0), (uint8_t)(oct | 0x20));
}

/* MidiDriver_ADLIB::randomNr: its static seed lives for the process, as ScummVM's */
static int randomNr(int a)
{
    static uint8_t _randSeed = 1;
    if (_randSeed & 1) {
        _randSeed >>= 1;
        _randSeed ^= 0xB8;
    } else {
        _randSeed >>= 1;
    }
    return ar_muls(_randSeed, a) >> 8;
}

static void partKeyOff(AdlPart *part, uint8_t note)
{
    AdLibVoice *voice;

    for (voice = part->_voice; voice; voice = voice->_next) {
        if (voice->_note == note) {
            if (part->_pedal)
                voice->_waitForPedal = 1;
            else
                mcOff(voice);
        }
    }
}

static void partKeyOn(AdlPart *part, const AdLibInstrument *instr, uint8_t note, uint8_t velocity,
                      const AdLibInstrument *second, uint8_t pan)
{
    AdLibVoice *voice;

    voice = allocateVoice(part->_priEff);
    if (!voice)
        return;

    linkMc(part, voice);
    mcKeyOn(voice, instr, note, velocity, second, pan);
}

static AdLibVoice *allocateVoice(uint8_t pri)
{
    AdLibVoice *ac, *best = 0;
    int i;

    for (i = 0; i < 9; i++) {
        if (++drv._voiceIndex >= 9)
            drv._voiceIndex = 0;
        ac = &drv._voices[drv._voiceIndex];
        if (!ac->_part)
            return ac;
        if (!ac->_next) {
            if (ac->_part->_priEff <= pri) {
                pri = ac->_part->_priEff;
                best = ac;
            }
        }
    }

    /* SCUMM V3 games don't have note priorities, first comes wins. */
    if (drv._scummSmallHeader)
        return 0;

    if (best)
        mcOff(best);
    return best;
}

static void linkMc(AdlPart *part, AdLibVoice *voice)
{
    voice->_part = part;
    voice->_next = part->_voice;
    part->_voice = voice;
    voice->_prev = 0;

    if (voice->_next)
        voice->_next->_prev = voice;
}

static void mcKeyOn(AdLibVoice *voice, const AdLibInstrument *instr, uint8_t note, uint8_t velocity,
                    const AdLibInstrument *second, uint8_t pan)
{
    AdlPart *part = voice->_part;
    uint8_t vol1, vol2;

    voice->_twoChan = instr->feedback & 1;
    voice->_note = note;
    voice->_waitForPedal = 0;
    voice->_duration = instr->duration;
    if (voice->_duration != 0)
        voice->_duration = (int16_t)(voice->_duration * 63);

    if (!drv._scummSmallHeader) {
        vol1 = (uint8_t)((instr->modScalingOutputLevel & 0x3F) + g_volumeLookupTable[velocity >> 1][instr->modWaveformSelect >> 2]);
    } else {
        vol1 = (uint8_t)(0x3f - (instr->modScalingOutputLevel & 0x3F));
    }
    if (vol1 > 0x3F)
        vol1 = 0x3F;
    voice->_vol1 = vol1;

    if (!drv._scummSmallHeader) {
        vol2 = (uint8_t)((instr->carScalingOutputLevel & 0x3F) + g_volumeLookupTable[velocity >> 1][instr->carWaveformSelect >> 2]);
    } else {
        vol2 = (uint8_t)(0x3f - (instr->carScalingOutputLevel & 0x3F));
    }
    if (vol2 > 0x3F)
        vol2 = 0x3F;
    voice->_vol2 = vol2;

    if (!drv._scummSmallHeader) {
        int c = part->_volEff >> 2;
        vol2 = g_volumeTable[g_volumeLookupTable[vol2][c]];
        if (voice->_twoChan)
            vol1 = g_volumeTable[g_volumeLookupTable[vol1][c]];
    }

    adlibSetupChannel(voice->_channel, instr, vol1, vol2);
    adlibNoteOnEx(voice->_channel, (uint8_t)(note + part->_transposeEff),
                  part->_detuneEff + (part->_pitchBend * part->_pitchBendFactor >> 6));

    if (instr->flagsA & 0x80) {
        mcInitStuff(voice, &voice->_s10a, &voice->_s11a, instr->flagsA, instr->extraA);
    } else {
        voice->_s10a.active = 0;
    }

    if (instr->flagsB & 0x80) {
        mcInitStuff(voice, &voice->_s10b, &voice->_s11b, instr->flagsB, instr->extraB);
    } else {
        voice->_s10b.active = 0;
    }
}

static void adlibSetupChannel(int chan, const AdLibInstrument *instr, uint8_t vol1, uint8_t vol2)
{
    uint8_t channel = g_operator1Offsets[chan];
    adlibWrite((uint8_t)(channel + 0x20), instr->modCharacteristic);
    adlibWrite((uint8_t)(channel + 0x40), (uint8_t)((instr->modScalingOutputLevel | 0x3F) - vol1));
    adlibWrite((uint8_t)(channel + 0x60), (uint8_t)(0xff & (~instr->modAttackDecay)));
    adlibWrite((uint8_t)(channel + 0x80), (uint8_t)(0xff & (~instr->modSustainRelease)));
    adlibWrite((uint8_t)(channel + 0xE0), instr->modWaveformSelect);

    channel = g_operator2Offsets[chan];
    adlibWrite((uint8_t)(channel + 0x20), instr->carCharacteristic);
    adlibWrite((uint8_t)(channel + 0x40), (uint8_t)((instr->carScalingOutputLevel | 0x3F) - vol2));
    adlibWrite((uint8_t)(channel + 0x60), (uint8_t)(0xff & (~instr->carAttackDecay)));
    adlibWrite((uint8_t)(channel + 0x80), (uint8_t)(0xff & (~instr->carSustainRelease)));
    adlibWrite((uint8_t)(channel + 0xE0), instr->carWaveformSelect);

    adlibWrite((uint8_t)((uint8_t)chan + 0xC0), instr->feedback);
}

static void mcInitStuff(AdLibVoice *voice, Struct10 *s10, Struct11 *s11, uint8_t flags,
                        const uint8_t *ie)
{
    AdlPart *part = voice->_part;
    s11->modifyVal = 0;
    s11->flag0x40 = flags & 0x40;
    s10->loop = flags & 0x20;
    s11->flag0x10 = flags & 0x10;
    s11->param = g_paramTable1[flags & 0xF];
    s10->maxValue = g_maxValTable[flags & 0xF];
    s10->unk3 = 31;
    if (s11->flag0x40) {
        s10->modWheel = (int8_t)(part->_modWheel >> 2);
    } else {
        s10->modWheel = 31;
    }

    switch (s11->param) {
    case 0:
        s10->startValue = voice->_vol2;
        break;
    case 13:
        s10->startValue = voice->_vol1;
        break;
    case 30:
        s10->startValue = 31;
        s11->s10->modWheel = 0;
        break;
    case 31:
        s10->startValue = 0;
        s11->s10->unk3 = 0;
        break;
    default:
        s10->startValue = (int16_t)adlibGetRegValueParam(voice->_channel, s11->param);
    }

    struct10Init(s10, ie);
}

static void struct10Init(Struct10 *s10, const uint8_t *ie)
{
    s10->active = 1;
    if (!drv._scummSmallHeader) {
        s10->curVal = 0;
    } else {
        s10->curVal = s10->startValue;
        s10->startValue = 0;
    }
    s10->modWheelLast = 31;
    s10->count = ie[IE_A];
    if (s10->count)
        s10->count = (int16_t)(s10->count * 63);
    s10->tableA[0] = ie[IE_B];
    s10->tableA[1] = ie[IE_D];
    s10->tableA[2] = ie[IE_F];
    s10->tableA[3] = ie[IE_G];

    s10->tableB[0] = ie[IE_C];
    s10->tableB[1] = ie[IE_E];
    s10->tableB[2] = 0;
    s10->tableB[3] = ie[IE_H];

    struct10Setup(s10);
}

static int adlibGetRegValueParam(int chan, uint8_t param)
{
    const AdLibSetParams *as;
    uint8_t val;
    uint8_t channel;

    if (param <= 12) {
        channel = g_operator2Offsets[chan];
    } else if (param <= 25) {
        param -= 13;
        channel = g_operator1Offsets[chan];
    } else if (param <= 27) {
        param -= 13;
        channel = (uint8_t)chan;
    } else if (param == 28) {
        return 0xF;
    } else if (param == 29) {
        return 0x17F;
    } else {
        return 0;
    }

    as = &g_setParamTable[param];
    val = adlibGetRegValue((uint8_t)(channel + as->registerBase));
    val &= as->mask;
    val >>= as->shift;
    if (as->inversion)
        val = (uint8_t)(as->inversion - val);

    return val;
}

static void adlibNoteOn(int chan, uint8_t note, int mod)
{
    int code = (note << 7) + mod;
    drv._curNotTable[chan] = (uint16_t)code;
    adlibPlayNote(chan, (int16_t)drv._channelTable2[chan] + code);
}

static void adlibNoteOnEx(int chan, uint8_t note, int mod)
{
    int code = (note << 7) + mod;
    drv._curNotTable[chan] = (uint16_t)code;
    drv._channelTable2[chan] = 0;
    adlibPlayNote(chan, code);
}

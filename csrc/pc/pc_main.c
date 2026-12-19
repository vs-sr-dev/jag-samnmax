/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * pc_main.c - the PC build of the interpreter: the oracle harness.
 *
 *     scumm_pc GAME_DIR [STEPS] [--soundcard N] [--debugmode N]
 *
 * A ScummVM run that prints its trace has a debug level, hence _debugMode = 1, and the boot
 * script reads VAR_DEBUGMODE: compare with --debugmode 1 --soundcard 0 (music_driver=null).
 *
 * Loads the user's files (000.LFL, 90x.LFL, DISK01-04.LEC, flat or in d1..d4), runs the boot
 * script and STEPS main-loop rounds, each advancing VAR_TIMER_NEXT jiffies as ScummVM's go()
 * does, and prints the opcode trace in ScummVM's DEBUG_OPCODES format on stdout, so that
 * tools/trace_cmp.py can diff it against a ScummVM run.
 *
 *     --wav FILE      the AdLib output through Nuked OPL3 (a YM3812 at 49 716 Hz, writes
 *                     buffered 2 chip samples apart like the card's), mono, for listening
 *     --opl           print each OPL2 write in the trace ("OPL tick reg val"; v5: the tick is
 *                     the iMUSE driver's timer callback count, as the oracle build prints it)
 *     --imuse         print each call into iMUSE ("IMUSE cb start N = r", ...), as the oracle
 *                     build (tools/scummvm_oracle.patch) prints ScummVM's
 *     --imuse-replay ORACLE   v5, no game loop: replay ScummVM's iMUSE calls from an oracle
 *                     run's stdout, each at its timer callback, and print the IMUSE and OPL
 *                     lines (tools/imuse_cmp.py compares them with the oracle's)
 *     --bootparam N   runBootscript's argument (1: the game start, no intro)
 *     --copyprot N    1: the Dial-A-Pirate wheel runs (the port's default on the Jaguar);
 *                     0 (default): skipped, as ScummVM's copy_protection=false
 *     --input FILE    input events, one per line: "FRAME move X Y", "FRAME down L|R",
 *                     "FRAME up L|R", "FRAME key ASCII" (decimal: 108 is 'l'), "FRAME
 *                     keypad K" (the Jaguar keypad: 0-9, * or #, through keypad.c as the
 *                     ROM has it); FRAME is the loop round (0 = the first), the event
 *                     arriving during the wait before it, as ScummVM's parseEvents does
 *     --ev "FRAME ..."  one event on the command line (repeatable)
 *     --frames        print "FRAME n" before each loop round (tools/input_fit.py)
 *     --state         camera, message and talk delay after each round, on stderr
 *     --verbs         the active verbs' rectangles at the end (planning clicks)
 *     --shots FILE    the picture: after each loop round "N CRC" (CRC32 of the 320x200 RGB
 *                     frame, row-major R G B), and "N.k CRC" for each screen an effect shows
 *                     inside round N; tools/shot_cmp.py matches ScummVM's shots against it
 *     --ppm DIR --ppm-frames A-B   the frames of rounds A..B as DIR/fNNNNN.ppm
 *     --ppm-idx       with --ppm: also the system screen's palette indices (no cursor), as
 *                     DIR/fNNNNN.pgm (a black palette in a fade hides what the "sc" hash sees)
 *     --palcrc        "pal N CRC" after round N when the palette changed (CRC32 of the 768
 *                     RGB bytes), as the Jaguar logs its CLUT hand-overs (tools/pal_crc.py)
 *     --bbcrc         "bb N CRC" after round N when the back buffer's visible window (320 x
 *                     the main screen's height) changed, as the Jaguar logs its room buffer
 *     --zcrc          "z N CRC" after round N when the z-plane buffer changed (CRC32 of the
 *                     g.numZBuffer x (room height + 4) x 40 bytes initBGBuffers sized), as the
 *                     Jaguar logs its mask buffer
 *     --fbcrc         "fb N CRC" after round N when the front buffer's visible window (the
 *                     main virtual screen, 320 x its height) changed
 *     --sccrc         "sc N CRC" after round N when the system screen (320 x 200 palette
 *                     indices, without the cursor) changed
 *     --curcrc        "cur N CRC" after round N when the cursor changed (CRC32 of its image,
 *                     then width, height, hotspot x, y, shown: 1 byte each, then the
 *                     mouse x, y: 2 bytes each, big-endian)
 *     --no-cels, --no-chars   the costumes' or the glyphs' pixels not drawn (the logic is the
 *                     same): the Jaguar's checks before it draws them
 *
 * Time: each loop round advances VAR_TIMER_NEXT jiffies (1/60 s) before scummLoop runs, as
 * ScummVM's go() waits before it; the music driver's callback (v4 Player_AD 472 Hz, v5 the
 * iMUSE AdLib driver 250 Hz) runs inside that wait.
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include "../scumm/scumm.h"
#include "../scumm/imuse.h"
#include "../ref/ref.h"
#include "../scumm/checkhash.h"
#include "cd_sim.h"
#include "../cd/cdtab.h"
#include "../cd/soutab.h"
#ifdef WITH_NUKED
#include "opl3.h"
static opl3_chip opl;
#endif

static GameImage img;

/* input events, applied before the loop round they name */
#define MAX_EVENTS 4096
/* kind: 0 move, 1 down, 2 up, 3 key (a = ASCII), 4 keypad (a = 0-9, 10 '*', 11 '#'), 5 arrow
 * (a = 1 down: PLAY's '#' held with the D-pad, keypad.c scumm_keypadArrow) */
static struct { int frame, kind, a, b; } events[MAX_EVENTS];
static int numEvents;
/* --events-out FILE: the events as replayed, in the input file's syntax, a keypad key as the
 * key it sent (the verb's): the oracle ScummVM's oracle_input (tools/scummvm_oracle.patch) */
static FILE *evOut;

static void ev_log(int frame, int kind, int a, int b)
{
    if (!evOut)
        return;
    if (kind == 0)
        fprintf(evOut, "%d move %d %d\n", frame, a, b);
    else if (kind == 1 || kind == 2)
        fprintf(evOut, "%d %s %c\n", frame, kind == 1 ? "down" : "up", a ? 'R' : 'L');
    else if (kind == 3 && a)
        fprintf(evOut, "%d key %d\n", frame, a);
}
static int setStateObj, setStateVal;
static const char *dumpG;                    /* --dump-g FILE: the interpreter's struct at the end */
/* --save-at N FILE: the game saved at round N's handleSaveLoad (the run goes on);
 * --load FILE N: loaded at round N's (rounds before it not run; FILE saved at N).
 * --scummvm-save FILE: a ScummVM save of Sam & Max, version 124, loaded at round 0's (as the
 * oracle's --save-slot); FILE is its serializer's bytes (tools/scummvm_save.py raw).  The trace
 * prints "SAVELOAD" there: what follows must be the same in both. */
static const char *saveFile, *loadFile;
/* --slot FILE: PLAY's slot 0 on the SD, for the input's "N save" and "N load" (PAUSE + 1 / + 2
 * at round N, tools/play_inputs.py): a chain of play-throughs replayed on the PC */
static const char *slotFile;
static int slotOp;                           /* the round's save or load is the slot's */
static int saveAt = -1, loadFrom, loadAt = -1;  /* --load-at N FILE: loaded at round N of a
                                                   whole run (back in time; the ROM's test) */
static uint8_t saveBuf[256 * 1024];
static const char *cdDir;                    /* --cd DIR */
static const char *gameDir;                  /* argv[1]: MONSTER.SOU's folder */
static const char *souTabFile;               /* --soutab FILE: MONSTER.SOU's entries from the
                                                Jaguar's table (tools/snm_voices.py) */
static int loadSvm;                          /* --scummvm-save FILE: a ScummVM save (svm_import.c) */
int svm_load(const uint8_t *buf, uint32_t len);

/* the game's small file: in memory for the run (as an oracle run's own save folder starts
 * empty); --iq FILE reads it from FILE at the start and writes it back at each save */
static uint8_t iqBuf[256];
static int iqLen = -1;
static const char *iqPath;

int plat_stringFile(int write, uint8_t *buf, int len)
{
    if (write) {
        if (len > (int)sizeof(iqBuf))
            len = (int)sizeof(iqBuf);
        memcpy(iqBuf, buf, (size_t)len);
        iqLen = len;
        if (iqPath) {
            FILE *f = fopen(iqPath, "wb");
            if (f) {
                fwrite(iqBuf, 1, (size_t)iqLen, f);
                fclose(f);
            }
        }
        return len;
    }
    if (iqLen < 0)
        return -1;
    if (len > iqLen)
        len = iqLen;
    memcpy(buf, iqBuf, (size_t)len);
    return len;
}

/* the temporary state (SO_ROOM_SAVEGAME): in memory */
static uint8_t tempState[256 * 1024];

/* --cd: in a block of the cache, as the CD title (jag_main.c: 80 KB at heap_scratchAt 1; session
 * 12, PLAY10 ran out of memory there and the PC's own buffer never had) */
#define TEMP_STATE_MAX (80UL * 1024)
void plat_tempStateBuffers(uint8_t **packed, uint32_t *packedMax, uint32_t need)
{
    if (!cdDir) {
        *packed = tempState;
        *packedMax = sizeof(tempState);
        return;
    }
        uint8_t *p = heap_address(RT_SCRATCH, 1);
    if (p && (!need || heap_blockSize(p) >= need)) {
        *packed = p;                             /* the state held (a load), or a retry */
        *packedMax = heap_blockSize(p);
        return;
    }
    heap_scratchFreeAt(1);
    *packedMax = need ? need : TEMP_STATE_MAX;
    *packed = need ? heap_scratchAt(1, need) : heap_scratchTry(1, TEMP_STATE_MAX);
}

void plat_tempStateDone(void)
{
    if (cdDir)
        heap_scratchFreeAt(1);
}

int plat_saveLoad(int flag)
{
    FILE *f;
    uint32_t n;
    const char *sFile = slotOp ? slotFile : saveFile, *lFile = slotOp ? slotFile : loadFile;
    slotOp = 0;
    if (flag == 1) {
        uint8_t *buf = saveBuf;
        if (cdDir) {                         /* as the CD title: the save's bytes in the cache */
            n = scumm_saveSize();
            buf = n ? heap_scratch(n) : 0;
            n = buf ? scumm_save(buf, n) : 0;
        } else {
            n = scumm_save(saveBuf, sizeof(saveBuf));
        }
        f = fopen(sFile, "wb");
        if (!n || !f) {
            fprintf(stderr, "save: %s\n", n ? "cannot write the file" : "too big");
            return 0;
        }
        fwrite(buf, 1, n, f);
        fclose(f);
        if (cdDir)
            heap_scratchFree();
        fprintf(stderr, "save: %u bytes into %s\n", (unsigned)n, sFile);
    } else {
        f = fopen(lFile, "rb");
        if (!f) {
            fprintf(stderr, "load: cannot read %s\n", lFile);
            return 0;
        }
        n = (uint32_t)fread(saveBuf, 1, sizeof(saveBuf), f);
        fclose(f);
        if (cdDir && !loadSvm) {             /* as the CD title: read into the cache */
            uint8_t *buf = heap_scratch(n);
            int ok;
            memcpy(buf, saveBuf, n);
            ok = scumm_load(buf, n);
            heap_scratchFree();
            if (!ok) {
                fprintf(stderr, "load: %s is not a save of this game\n", lFile);
                return 0;
            }
        } else if (loadSvm ? !svm_load(saveBuf, n) : !scumm_load(saveBuf, n)) {
            fprintf(stderr, "load: %s is not a save of this game\n", lFile);
            return 0;
        }
    }
    if (g.trace)
        plat_trace("SAVELOAD");
    return 1;
}

void plat_clearTextSurface(void)
{
    ref_clearTextSurface();
}

void plat_warpMouse(int x, int y)
{
    ref_setMouse(x, y);
}
static int verbLog;                          /* --verbs: the verbs' rectangles at the end */
static int stateLog;                         /* --state: camera and message, per frame */
static int talkSpeed = 6;                    /* --talkspeed: ScummVM's _defaultTextSpeed */
static int heapStats;                        /* --heapstats: the cache at the end, on stderr */
static int frameMarks;                       /* --frames: "FRAME n" before each loop round */
static int egoLog;                           /* --ego: the ego actor after each round, on stderr */
static int actsLog;                          /* --acts: the room's actors after each round */

static void add_event(const char *line)
{
    int frame, a = 0, b = 0;
    char what[16], btn[8];
    if (numEvents >= MAX_EVENTS)
        return;
    if (sscanf(line, "%d move %d %d", &frame, &a, &b) == 3) {
        events[numEvents].kind = 0;
    } else if (sscanf(line, "%d %15s %7s", &frame, what, btn) == 3 &&
               (!strcmp(what, "down") || !strcmp(what, "up"))) {
        events[numEvents].kind = !strcmp(what, "down") ? 1 : 2;
        a = (btn[0] == 'R' || btn[0] == 'r');
    } else if (sscanf(line, "%d key %d", &frame, &a) == 2) {
        events[numEvents].kind = 3;
    } else if (sscanf(line, "%d arrow %7s", &frame, btn) == 2 &&
               (!strcmp(btn, "up") || !strcmp(btn, "down"))) {
        events[numEvents].kind = 5;          /* PLAY's '#' + the D-pad (keypad.c) */
        a = !strcmp(btn, "down");
    } else if (sscanf(line, "%d %15s", &frame, what) == 2 &&
               (!strcmp(what, "save") || !strcmp(what, "load"))) {
        events[numEvents].kind = !strcmp(what, "save") ? 6 : 7;   /* PLAY's PAUSE + 1 / + 2 */
    } else if (sscanf(line, "%d keypad %7s", &frame, btn) == 2 &&
               ((btn[0] >= '0' && btn[0] <= '9') || btn[0] == '*' || btn[0] == '#') && !btn[1]) {
        events[numEvents].kind = 4;
        a = btn[0] == '*' ? 10 : btn[0] == '#' ? 11 : btn[0] - '0';
    } else {
        if (line[0] && line[0] != '#' && line[0] != '\n')
            fprintf(stderr, "input: cannot read '%s'\n", line);
        return;
    }
    events[numEvents].frame = frame;
    events[numEvents].a = a;
    events[numEvents].b = b;
    numEvents++;
}

static void present_move(void);

/* The events of the wait before round `frame`.  The scripts see a move when the round starts
 * (processInput), but ScummVM's backend draws the cursor where the mouse is at once: the
 * screen of the round before is shown again with the cursor moved (present_move). */
static void apply_events(int frame)
{
    int i;
    for (i = 0; i < numEvents; i++) {
        if (events[i].frame != frame)
            continue;
        if (events[i].kind == 4)
            ev_log(frame, 3, scumm_keypadKey(events[i].a), 0);
        else if (events[i].kind == 5)
            ev_log(frame, 3, scumm_keypadArrow(events[i].a), 0);
        else
            ev_log(frame, events[i].kind, events[i].a, events[i].b);
        switch (events[i].kind) {
        case 5: {
            const int k = scumm_keypadArrow(events[i].a);
            if (k)
                scumm_keyPress(k);
            break;
        }
        case 0:
            scumm_mouseMove(events[i].a, events[i].b);
            ref_setMouse(events[i].a, events[i].b);
            present_move();
            break;
        case 1: scumm_mouseDown(events[i].a); break;
        case 2: scumm_mouseUp(events[i].a); break;
        case 3: scumm_keyPress(events[i].a); break;
        case 6:                              /* the Jaguar's slot 0: --slot FILE */
        case 7:
            if (!slotFile) {
                fprintf(stderr, "input: a save or load needs --slot FILE\n");
                exit(1);
            }
            g.saveLoadFlag = events[i].kind - 5;
            slotOp = 1;
            break;
        case 4: {
            const int ascii = scumm_keypadKey(events[i].a);
            if (ascii)
                scumm_keyPress(ascii);
            break;
        }
        }
    }
}
static FILE *wav;
static uint32_t wavSamples;
static int oplTrace;
static uint32_t adTicks;

void plat_opl_write(int reg, int val)
{
    if (oplTrace) {
        char line[48];
        snprintf(line, sizeof(line), "OPL %u %02X %02X",
                 g.game && g.game->version >= 5 ? (unsigned)g_imuse_cb : adTicks, reg, val);
        plat_trace(line);
    }
#ifdef WITH_NUKED
    if (wav)
        OPL3_WriteRegBuffered(&opl, (uint16_t)reg, (uint8_t)val);
#endif
}

/* Player_AD's mutex: the PC runs the driver in the same thread as the game */
void plat_ad_lock(int on)
{
    (void)on;
}

#define OPL_RATE 49716

static void wav_header(uint32_t n)
{
    uint8_t h[44];
    uint32_t data = n * 2, v;
    memcpy(h, "RIFF", 4); v = 36 + data; memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8); v = 16; memcpy(h + 16, &v, 4);
    h[20] = 1; h[21] = 0; h[22] = 1; h[23] = 0;
    v = OPL_RATE; memcpy(h + 24, &v, 4); v = OPL_RATE * 2; memcpy(h + 28, &v, 4);
    h[32] = 2; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
    fseek(wav, 0, SEEK_SET);
    fwrite(h, 1, 44, wav);
}

/* delta jiffies of audio time: the driver's callback, and the chip's samples between calls */
static void advance_audio(int jiffies)
{
    static uint32_t tickAcc, sampAcc;
    uint32_t freq = (uint32_t)sound_timerFrequency();
    tickAcc += (uint32_t)jiffies * freq;
    while (tickAcc >= 60) {
        tickAcc -= 60;
        sound_onTimer();
        adTicks++;
#ifdef WITH_NUKED
        if (wav) {
            uint32_t n;
            sampAcc += OPL_RATE;
            n = sampAcc / freq;
            sampAcc %= freq;
            while (n--) {
                int16_t lr[2];
                OPL3_GenerateResampled(&opl, lr);
                fwrite(&lr[0], 2, 1, wav);
                wavSamples++;
            }
        }
#endif
    }
}

/* the room: the reference renderer draws it strip by strip (redrawBGStrip) */
void plat_room(void)
{
}

/* The banked cartridge (tools/v5jag.py), as the GameDrive shows it: one 1 MB window, the
 * bank COPIED into it when another is asked for, so that a pointer kept past its room reads
 * the wrong bank here as it would on the Jaguar (and the trace or the picture shows it). */
#define BANK_SIZE 0x100000UL
static uint8_t *banksData;        /* banks.bin: bank banksFirst onwards */
static int banksFirst, banksCount, bankShown = -1;
static uint8_t *bankWindow;

const uint8_t *plat_imageBank(int bank)
{
    if (bank < banksFirst || bank >= banksFirst + banksCount)
        plat_error("plat_imageBank: a bank the cartridge does not have");
    if (bank != bankShown) {
        memcpy(bankWindow, banksData + (size_t)(bank - banksFirst) * BANK_SIZE, BANK_SIZE);
        bankShown = bank;
    }
    return bankWindow;
}

/* --- the picture: frames out of the reference renderer (csrc/ref/) ----------------------- */
static FILE *shotsFile;
static int palCrc, bbCrc, zCrc, fbCrc, scCrc, curCrc;
static uint32_t bbLast, zLast, fbLast, scLast, curLast;
static int zRoom;
static const char *ppmDir;
static int ppmFirst = -1, ppmLast = -1;
static int ppmIdx;                          /* --ppm-idx: also the indices, DIR/fNNNNN.pgm */
static int curFrame, subFrame;

static uint32_t crcTable[256];

static void crc_init_table(void)
{
    int i, k;
    if (crcTable[1])
        return;
    for (i = 0; i < 256; i++) {
        uint32_t v = (uint32_t)i;
        for (k = 0; k < 8; k++)
            v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
        crcTable[i] = v;
    }
}

static uint32_t crc32_bytes(const uint8_t *p, int n)
{
    uint32_t c = 0xFFFFFFFFu;
    crc_init_table();
    while (n--)
        c = crcTable[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return ~c;
}

static uint32_t crc32_rgb(void)
{
    const uint8_t *scr = ref_frame(), *pal = ref_palette();
    uint32_t c = 0xFFFFFFFFu;
    int i, k;
    if (!crcTable[1])
        for (i = 0; i < 256; i++) {
            uint32_t v = (uint32_t)i;
            for (k = 0; k < 8; k++)
                v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            crcTable[i] = v;
        }
    for (i = 0; i < 320 * 200; i++)
        for (k = 0; k < 3; k++)
            c = crcTable[(c ^ pal[scr[i] * 3 + k]) & 0xFF] ^ (c >> 8);
    return ~c;
}

static void write_ppm(const char *name)
{
    char path[512];
    const uint8_t *scr = ref_frame(), *pal = ref_palette();
    FILE *f;
    int i;
    snprintf(path, sizeof(path), "%s/%s.ppm", ppmDir, name);
    f = fopen(path, "wb");
    if (!f)
        return;
    fprintf(f, "P6\n320 200\n255\n");
    for (i = 0; i < 320 * 200; i++)
        fwrite(pal + scr[i] * 3, 1, 3, f);
    fclose(f);
    if (ppmIdx) {                           /* the system screen's indices, no cursor */
        snprintf(path, sizeof(path), "%s/%s.pgm", ppmDir, name);
        if ((f = fopen(path, "wb")) != 0) {
            fprintf(f, "P5\n320 200\n255\n");
            fwrite(ref_screen(), 1, 320 * 200, f);
            fclose(f);
        }
    }
}

/* a screen shown: after a loop round (sub = 0), or inside one by an effect */
static void present(int sub)
{
    char name[32];
    if (shotsFile) {
        if (sub)
            fprintf(shotsFile, "%d.%d %08x\n", curFrame, sub, crc32_rgb());
        else
            fprintf(shotsFile, "%d %08x\n", curFrame, crc32_rgb());
    }
    if (ppmDir && curFrame >= ppmFirst && curFrame <= ppmLast) {
        if (sub)
            snprintf(name, sizeof(name), "f%05d_%d", curFrame, sub);
        else
            snprintf(name, sizeof(name), "f%05d", curFrame);
        write_ppm(name);
    }
}

static void present_effect(void)
{
    present(++subFrame);
}

static void present_move(void)
{
    present(++subFrame);
}

/* pauseEngine: the music advances with the rounds here, and none runs while paused */
void plat_pauseEngine(int pause)
{
    (void)pause;
}

/* waitForBannerInput(-1): the screen shown (a shot "N.k"), then the first input event after
 * the round's own: its moves applied on the way, a key or a keypad key gives its ASCII, a
 * button press 0 (its release, later, goes to the game as any).  An input file's event that
 * ends a banner is written at the round after the banner's (tools/input_fit.py finds it so).
 * No event left: 0, as a click. */
int plat_waitBannerInput(void)
{
    int i;
    present(++subFrame);
    if (scCrc)                               /* the Jaguar logs the same at its banner */
        printf("banner %d crc %x\n", curFrame, chk_hash(CHK_SEED, ref_screen(), 320 * 200));
    for (i = 0; i < numEvents; i++) {
        if (events[i].frame <= curFrame)
            continue;
        if (events[i].kind == 4)
            ev_log(events[i].frame, 3, scumm_keypadKey(events[i].a), 0);
        else
            ev_log(events[i].frame, events[i].kind, events[i].a, events[i].b);
        events[i].frame = -1;                /* taken: apply_events never sees it */
        switch (events[i].kind) {
        case 0:
            scumm_mouseMove(events[i].a, events[i].b);
            ref_setMouse(events[i].a, events[i].b);
            continue;
        case 3:
            return events[i].a;
        case 4: {
            const int ascii = scumm_keypadKey(events[i].a);
            if (!ascii) {
                continue;                    /* a key the keypad does not send */
            }
            return ascii;
        }
        case 1:
            return 0;
        default:
            continue;
        }
    }
    return 0;
}

/* MONSTER.SOU (sound.c's voice and effects): read from the game's folder.  The PC plays
 * nothing of it yet: what the logic sees is the voice's length from its VOC header (sound.c),
 * so the samples are the platform's own business. */
int plat_readSou(uint32_t offset, uint8_t *dst, int n)
{
    static FILE *sou;
    static int tried;
    size_t got;
    if (!tried) {
        char path[600];
        tried = 1;
        if (gameDir) {
            snprintf(path, sizeof(path), "%s/MONSTER.SOU", gameDir);
            sou = fopen(path, "rb");
        }
    }
    if (!sou || fseek(sou, (long)offset, SEEK_SET))
        return 0;
    got = fread(dst, 1, (size_t)n, sou);
    return (int)got;
}

/* an entry's sync times and length: from MONSTER.SOU itself, or with --soutab from the table
 * the Jaguar reads (the same answers: the regression runs both) */
int plat_souEntry(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies)
{
    static int loaded;
    int r;
    if (!souTabFile)
        return sound_souFromFile(vctl, num, sync, lenJiffies);
    if (!loaded) {
        static uint8_t *tab;
        FILE *f = fopen(souTabFile, "rb");
        long n;
        if (!f) {
            plat_error("--soutab: cannot open the table");
            return 0;
        }
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        tab = (uint8_t *)malloc((size_t)n);
        if (!tab || fread(tab, 1, (size_t)n, f) != (size_t)n || soutab_init(tab, (uint32_t)n)) {
            plat_error("--soutab: not a table");
            return 0;
        }
        fclose(f);
        loaded = 1;
    }
    r = soutab_entry(vctl, num, sync, lenJiffies);
    if (r < 0)
        plat_error("soutab: a VCTL length other than 10");
    else if (!r)
        plat_error("soutab: not an entry of MONSTER.SOU");
    return 1;
}

/* the voice: the PC plays nothing; it says which entry starts (stderr, out of the trace:
 * tools/snm_cd.py's JMI_VOICES lists for a development disc) */
void plat_talkStart(uint32_t vctl) { fprintf(stderr, "talk %u\n", (unsigned)vctl); }
void plat_talkStop(void) {}
void plat_sfxStart(uint32_t vctl, int channel) { fprintf(stderr, "sfx %u ch %d\n", (unsigned)vctl, channel); }
int  plat_sfxFinished(void) { return 1; }
/* csrc/cd/voice.c (the Jaguar's streaming) is compiled with the rest but never called here:
 * tools/voice_check.c is its test on the PC */
uint32_t plat_voiGet(int ch, int cell) { (void)ch; (void)cell; return 0; }
void plat_voiSet(int ch, int cell, uint32_t v) { (void)ch; (void)cell; (void)v; }
uint8_t *plat_voiRing(int ch) { (void)ch; return 0; }
uint32_t plat_voiRingSize(void) { return 0; }
int plat_streamRead(uint32_t pos, uint32_t marker, void *dst, uint32_t size)
{
    (void)pos; (void)marker; (void)dst; (void)size;
    return -1;
}
void plat_voiWait(void) {}

void plat_logf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

void plat_trace(const char *line)
{
    static int flush = -1;
    if (flush < 0)                           /* SCUMM_FLUSH=1: every line out at once (a crash
                                                keeps the trace up to it) */
        flush = getenv("SCUMM_FLUSH") != 0;
    puts(line);
    if (flush)
        fflush(stdout);
}

/* the cache's disc (heap.c, res.c): the game image in memory, or with --cd DIR the
 * GameDrive played over tools/snm_cd.py's track and extent table (cd_sim.c) */

uint32_t plat_resourceSize(int file, uint32_t offs)
{
    if (cdDir)
        return cdsim_size(file, offs);
    if (file < 0 || file > 4 || !img.file[file] || offs + 8 > img.file_size[file])
        return 0;
    return res_blockSize(img.file[file] + offs);
}

void plat_readResource(uint8_t *dst, int file, uint32_t offs, uint32_t size)
{
    if (cdDir) {
        if (cdsim_read(file, offs, dst, size))
            exit(1);
        return;
    }
    memcpy(dst, img.file[file] + offs, size);
}

void plat_heapFreed(const uint8_t *p, uint32_t size)
{
    (void)p;
    (void)size;
}

void plat_error(const char *msg)
{
    fprintf(stdout, "FATAL: %s\n", msg);
    fflush(stdout);
    exit(2);
}

static uint8_t *load(const char *dir, const char *name, int disk, uint32_t *size)
{
    char path[512];
    FILE *f;
    uint8_t *buf;
    long n;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    f = fopen(path, "rb");
    if (!f) {
        snprintf(path, sizeof(path), "%s/d%d/%s", dir, disk, name);
        f = fopen(path, "rb");
    }
    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)n);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(buf);
        return 0;
    }
    fclose(f);
    if (size)
        *size = (uint32_t)n;
    return buf;
}

/* the game's files, decrypted, handed to image.c (which keeps pointers into them).  The game
 * is told by its index file: 000.LFL Monkey Island 1 (v4), ATLANTIS.000 Fate of Atlantis (v5),
 * SAMNMAX.000 Sam & Max Hit the Road (v6). */
static void decrypt(uint8_t *buf, uint32_t size)
{
    uint32_t i;
    for (i = 0; i < size; i++)
        buf[i] ^= 0x69;
}

/* --cd: Sam & Max as the Jaguar's CD title boots it (csrc/jag/jag_main.c load_game_cd): only
 * the index (extent (0, 0)) and LECF + LOFF (extent (1, 0)) read from the disc; the data file
 * is never in memory (image.c's pointers into it are not there: file[1] dropped, so a read in
 * place anywhere crashes).  But for --scummvm-save: svm_import.c finds the flobjects' rooms in
 * the rooms themselves (world_objectRoom, the PC's import only), so the data file is there
 * until the import is done, then dropped (main) */
static uint8_t *svmData;
static uint32_t svmDataSize;

static void load_game_cd(const char *dir)
{
    uint32_t isize = cdsim_size(0, 0), lsize = cdsim_size(1, 0);
    uint8_t *idx = malloc(isize + CD_SLACK), *loff = malloc(lsize + CD_SLACK);
    if (!isize || !lsize || !idx || !loff || cdsim_read(0, 0, idx, isize) ||
        cdsim_read(1, 0, loff, lsize)) {
        fprintf(stderr, "--cd: no index or LOFF on the disc\n");
        exit(1);
    }
    image_v6(&img, idx, isize, loff, lsize);
    img.file[1] = 0;
    img.file_size[1] = 0;
    if (loadSvm) {
        svmData = load(dir, "SAMNMAX.001", 1, &svmDataSize);
        if (!svmData) {
            fprintf(stderr, "SAMNMAX.001 not found in %s (--scummvm-save)\n", dir);
            exit(1);
        }
        decrypt(svmData, svmDataSize);
        img.file[1] = svmData;
        img.file_size[1] = svmDataSize;
    }
}

static void load_game(const char *dir)
{
    uint32_t size, dsize;
    uint8_t *idx, *data;
    int d, i;

    gameDir = dir;
    if (cdDir) {
        load_game_cd(dir);
        return;
    }

    /* the cartridge's v5 image (tools/v5jag.py: game.bin 'V5GM', banks.bin, cart.json), the
     * files the Jaguar reads: the index and the data rewritten, the pictures in the banks */
    data = load(dir, "game.bin", 1, &dsize);
    if (data && dsize >= 24 && !memcmp(data, "V5GM", 4)) {
        uint32_t bsize;
        const char *json;
        char *first;
        banksData = load(dir, "banks.bin", 1, &bsize);
        json = (const char *)load(dir, "cart.json", 1, &size);
        first = json ? strstr((char *)json, "\"first\":") : 0;
        if (!banksData || !first) {
            fprintf(stderr, "%s: game.bin without banks.bin and cart.json\n", dir);
            exit(1);
        }
        banksFirst = atoi(first + 8);
        banksCount = (int)(bsize / BANK_SIZE);
        bankWindow = malloc(BANK_SIZE);
        image_v5(&img, data + rd32be(data + 8), rd32be(data + 12),
                 data + rd32be(data + 16), rd32be(data + 20));
        img.file[IMG_WINDOW] = bankWindow;
        img.file_size[IMG_WINDOW] = BANK_SIZE;
        return;
    }

    idx = load(dir, gameSamnmax.indexFile, 1, &size);
    if (idx) {
        data = load(dir, "SAMNMAX.001", 1, &dsize);
        if (!data) {
            fprintf(stderr, "SAMNMAX.001 not found in %s\n", dir);
            exit(1);
        }
        decrypt(idx, size);
        decrypt(data, dsize);
        image_v6(&img, idx, size, data, dsize);
        return;
    }
    idx = load(dir, gameIndy4.indexFile, 1, &size);
    if (idx) {
        data = load(dir, "ATLANTIS.001", 1, &dsize);
        if (!data) {
            fprintf(stderr, "ATLANTIS.001 not found in %s\n", dir);
            exit(1);
        }
        decrypt(idx, size);
        decrypt(data, dsize);
        image_v5(&img, idx, size, data, dsize);
        return;
    }
    idx = load(dir, gameMonkeyVGA.indexFile, 1, &size);
    if (!idx) {
        fprintf(stderr, "no game in %s (000.LFL, ATLANTIS.000 or SAMNMAX.000)\n", dir);
        exit(1);
    }
    image_index(&img, idx, size);
    for (d = 1; d <= 4; d++) {
        char name[16];
        uint8_t *buf;
        snprintf(name, sizeof(name), "DISK%02d.LEC", d);
        buf = load(dir, name, d, &size);
        if (!buf) {
            fprintf(stderr, "%s not found\n", name);
            exit(1);
        }
        decrypt(buf, size);
        image_disk(&img, d, buf, size);
    }
    for (i = 1; i <= 4; i++) {
        char name[16];
        snprintf(name, sizeof(name), "90%d.LFL", i);
        image_charset_v4(&img, i, load(dir, name, 1, 0));
    }
}

/* --imuse-replay: ScummVM's iMUSE calls ("IMUSE cb what ...") at their timer callbacks */
extern int imuse_trace;
static int imuse_replay(const char *path)
{
    char line[512], what[32];
    unsigned cb, lastCb = 0;
    int n, a[16], k, pos;
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "cannot open %s\n", path);
        return 1;
    }
    g.img = &img;
    g.game = img.game;
    g.soundcard = 3;
    imuse_trace = 1;
    oplTrace = 1;
    sound_init();
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "OPL ", 4) && sscanf(line + 4, "%u", &cb) == 1) {
            if (cb > lastCb)
                lastCb = cb;
            continue;
        }
        /* the resource manager: the sounds the scripts load (SO_LOAD_SOUND, triggerSound) and
         * free; iMUSE reads only loaded ones (its queue starts sounds no script started) */
        if (sscanf(line, "loadResource(Sound,%d)", &n) == 1) {
            sound_loadResource(n);
            continue;
        }
        if (sscanf(line, "nukeResource(Sound,%d)", &n) == 1) {
            sound_nukeResource(n);
            continue;
        }
        if (strncmp(line, "IMUSE ", 6) || sscanf(line + 6, "%u %31s%n", &cb, what, &pos) < 2)
            continue;
        while (g_imuse_cb < cb)
            sound_onTimer();
        if (!strcmp(what, "start") && sscanf(line + 6 + pos, "%d", &n) == 1) {
            sound_loadResource(n);            /* triggerSound: getResourceAddress, then iMUSE */
            imuse_startSound(n);
        } else if (!strcmp(what, "stop") && sscanf(line + 6 + pos, "%d", &n) == 1)
            imuse_stopSound(n);
        else if (!strcmp(what, "stopAll"))
            imuse_stopAllSounds();
        else if (!strcmp(what, "status") && sscanf(line + 6 + pos, "%d", &n) == 1)
            imuse_getSoundStatus(n);
        else if (!strcmp(what, "active") && sscanf(line + 6 + pos, "%d", &n) == 1)
            imuse_get_sound_active(n);
        else if (!strcmp(what, "timer"))
            imuse_getMusicTimer();
        else if (!strcmp(what, "musicVolume") && sscanf(line + 6 + pos, "%d", &n) == 1)
            imuse_setMusicVolume(n);
        else if (!strcmp(what, "command")) {
            const char *q = line + 6 + pos;
            int used;
            if (sscanf(q, "%d%n", &n, &used) != 1 || n < 1 || n > 16)
                continue;
            q += used;
            for (k = 0; k < n; k++) {
                if (sscanf(q, "%d%n", &a[k], &used) != 1)
                    break;
                q += used;
            }
            imuse_doCommand(n, a);
        }
    }
    fclose(f);
    while (g_imuse_cb < lastCb)               /* the music after the last call, to the end */
        sound_onTimer();
    imuse_trace = 0;                          /* ScummVM quits: ~IMuseInternal stops them all */
    imuse_stopAllSounds();
    return 0;
}

int main(int argc, char **argv)
{
    int steps = 400, i, delta;
    if (argc < 2) {
        fprintf(stderr, "usage: scumm_pc GAME_DIR [STEPS] [--soundcard N]\n");
        return 1;
    }
    if (argc > 2 && argv[2][0] != '-')
        steps = atoi(argv[2]);
    g.soundcard = 3;
    g.voiceMode = 2;                         /* text only, until the voices are played */
    g.randSeed = 1234;
    for (i = 2; i < argc; i++)
        if (!strcmp(argv[i], "--soundcard") && i + 1 < argc)
            g.soundcard = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--debugmode") && i + 1 < argc)
            g.debugMode = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc)
            g.randSeed = (uint32_t)strtoul(argv[i + 1], 0, 10);
        else if (!strcmp(argv[i], "--voicemode") && i + 1 < argc)
            g.voiceMode = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--bootparam") && i + 1 < argc)
            g.bootParam = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--iq") && i + 1 < argc) {
            FILE *f = fopen(argv[i + 1], "rb");
            iqPath = argv[i + 1];
            if (f) {
                iqLen = (int)fread(iqBuf, 1, sizeof(iqBuf), f);
                fclose(f);
            }
        }
        else if (!strcmp(argv[i], "--save-at") && i + 2 < argc) {
            saveAt = atoi(argv[i + 1]);
            saveFile = argv[i + 2];
        } else if (!strcmp(argv[i], "--load-at") && i + 2 < argc) {
            loadAt = atoi(argv[i + 1]);
            loadFile = argv[i + 2];
        } else if (!strcmp(argv[i], "--scummvm-save") && i + 1 < argc) {
            loadFile = argv[i + 1];              /* loaded before round 0, no boot script: as */
            loadSvm = 1;                         /* ScummVM's --save-slot (go()) */
        } else if (!strcmp(argv[i], "--load") && i + 2 < argc) {
            loadFile = argv[i + 1];
            loadFrom = atoi(argv[i + 2]);
        }
        else if (!strcmp(argv[i], "--dump-g") && i + 1 < argc)
            dumpG = argv[i + 1];
        else if (!strcmp(argv[i], "--state-of") && i + 1 < argc)
            sscanf(argv[i + 1], "%d:%d", &setStateObj, &setStateVal);
        else if (!strcmp(argv[i], "--copyprot") && i + 1 < argc)
            g.copyProtection = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--opl"))
            oplTrace = 1;
        else if (!strcmp(argv[i], "--verbs"))
            verbLog = 1;
        else if (!strcmp(argv[i], "--state"))
            stateLog = 1;
        else if (!strcmp(argv[i], "--heap") && i + 1 < argc)     /* the arena, KB (765) */
            heap_setSize((uint32_t)atoi(argv[++i]) * 1024);
        else if (!strcmp(argv[i], "--talkspeed") && i + 1 < argc)   /* ScummVM's talkspeed */
            talkSpeed = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--cd") && i + 1 < argc)
            cdDir = argv[++i];
        else if (!strcmp(argv[i], "--soutab") && i + 1 < argc)
            souTabFile = argv[++i];
        else if (!strcmp(argv[i], "--slot") && i + 1 < argc)
            slotFile = argv[++i];
        else if (!strcmp(argv[i], "--heapstats"))
            heapStats = 1;
        else if (!strcmp(argv[i], "--frames"))
            frameMarks = 1;
        else if (!strcmp(argv[i], "--ego"))
            egoLog = 1;
        else if (!strcmp(argv[i], "--acts"))
            actsLog = 1;
        else if (!strcmp(argv[i], "--shots") && i + 1 < argc) {
            shotsFile = fopen(argv[i + 1], "w");
            if (!shotsFile) {
                fprintf(stderr, "cannot write %s\n", argv[i + 1]);
                return 1;
            }
        }
        else if (!strcmp(argv[i], "--palcrc"))
            palCrc = 1;
        else if (!strcmp(argv[i], "--bbcrc")) {
            bbCrc = 1;
            crc_init_table();
        }
        else if (!strcmp(argv[i], "--zcrc"))
            zCrc = 1;
        else if (!strcmp(argv[i], "--fbcrc"))
            fbCrc = 1;
        else if (!strcmp(argv[i], "--sccrc"))
            scCrc = 1;
        else if (!strcmp(argv[i], "--curcrc"))
            curCrc = 1;
        else if (!strcmp(argv[i], "--no-cels"))
            ref_noCels = 1;
        else if (!strcmp(argv[i], "--cels") && i + 1 < argc) {
            ref_celDump = fopen(argv[i + 1], "w");
            if (!ref_celDump) {
                fprintf(stderr, "scumm_pc: cannot write %s\n", argv[i + 1]);
                return 1;
            }
            i++;
        }
        else if (!strcmp(argv[i], "--no-chars"))
            ref_noChars = 1;
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc)
            ppmDir = argv[i + 1];
        else if (!strcmp(argv[i], "--ppm-idx"))
            ppmIdx = 1;
        else if (!strcmp(argv[i], "--ppm-frames") && i + 1 < argc)
            sscanf(argv[i + 1], "%d-%d", &ppmFirst, &ppmLast);
        else if (!strcmp(argv[i], "--events-out") && i + 1 < argc) {
            evOut = fopen(argv[i + 1], "w");
            if (!evOut) {
                fprintf(stderr, "scumm_pc: cannot write %s\n", argv[i + 1]);
                return 1;
            }
            i++;
        }
        else if (!strcmp(argv[i], "--ev") && i + 1 < argc)
            add_event(argv[i + 1]);
        else if (!strcmp(argv[i], "--input") && i + 1 < argc) {
            char line[128];
            FILE *f = fopen(argv[i + 1], "r");
            if (!f) {
                fprintf(stderr, "cannot open %s\n", argv[i + 1]);
                return 1;
            }
            while (fgets(line, sizeof(line), f))
                add_event(line);
            fclose(f);
        }
        else if (!strcmp(argv[i], "--imuse"))
            imuse_trace = 1;
        else if (!strcmp(argv[i], "--imuse-replay") && i + 1 < argc) {
            load_game(argv[1]);
            return imuse_replay(argv[i + 1]);
        }
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) {
#ifdef WITH_NUKED
            wav = fopen(argv[i + 1], "wb");
            OPL3_Reset(&opl, OPL_RATE);
            wav_header(0);
#else
            fprintf(stderr, "--wav: built without Nuked OPL3\n");
            return 1;
#endif
        }

    if (cdDir && cdsim_open(cdDir))
        return 1;
    load_game(argv[1]);
    g.trace = 1;
    ref_init();
    ref_setPresentHook(present_effect);
    curFrame = -1;                           /* the boot script's effects: before round 0 */
    g.noBoot = loadSvm;
    scumm_init(&img);
    if (loadSvm) {
        if (!plat_saveLoad(2))
            return 1;
        g.loadFromLauncher = 1;
        /* ScummEngine::syncSoundSettings after the load: VAR_CHARINC = 9 - talkspeed, the
         * configuration's (the oracle has none: _defaultTextSpeed 6), not the save's (the
         * user's text speed when saving) */
        if (g.game->version >= 6)
            VAR(VAR_CHARINC) = 9 - talkSpeed;
        loadFile = 0;                            /* not again in the loop */
    }
    if (svmData) {                           /* --cd: the import done, the data file goes */
        free(svmData);
        svmData = 0;
        img.file[1] = 0;
        img.file_size[1] = 0;
    }
    if (setStateObj > 0)                     /* --state-of OBJ:STATE, a test's shortcut */
        putState(setStateObj, setStateVal);
    for (i = loadFile && loadAt < 0 ? loadFrom : 0; i < steps && !g.halted && !g.quit; i++) {
        delta = VAR(VAR_TIMER_NEXT);
        if (delta < 1)
            delta = 1;
        sound_speechTick(delta);             /* the voice's timer, before the music's */
        if (g.soundcard)
            advance_audio(delta);
        curFrame = i - 1;                    /* the wait after round i - 1 */
        apply_events(i);
        curFrame = i;
        if (saveFile && i == saveAt)
            g.saveLoadFlag = 1;              /* saved in this round's handleSaveLoad */
        if (loadFile && loadAt < 0 && i == loadFrom)
            g.saveLoadFlag = 2;              /* loaded there: the run goes on from round N */
        if (loadFile && i == loadAt)
            g.saveLoadFlag = 2;
        subFrame = 0;
        if (frameMarks)
            printf("FRAME %d\n", i);
        if (ref_celDump)                     /* the cels' round (tools/gpu_cel_check.py reads
                                                only the "cel" lines) */
            fprintf((FILE *)ref_celDump, "round %d\n", i);
        scummLoop(delta);
        if (getenv("HEAP_PROF")) {               /* the cache's work in this round (heap.c) */
            extern uint32_t heapProf[4];
            if (heapProf[0])
                fprintf(stderr, "heapprof %d: %u expires, %u entries, %u in-use asks, %u chain steps\n",
                        i, heapProf[0], heapProf[1], heapProf[2], heapProf[3]);
            memset(heapProf, 0, sizeof(heapProf));
        }
        present(0);
        if (bbCrc && g.currentRoom && g.roomImage) {
            uint32_t c = CHK_SEED;                   /* the Jaguar's hash (checkhash.h) */
            int y, rows = scumm_mainScreenHeight();
            for (y = 0; y < rows; y++)
                c = chk_hash(c, ref_backRow(y), 320);
            if (c != bbLast)
                printf("bb %d crc %x\n", i, c);
            bbLast = c;
        }
        if (zCrc && g.currentRoom && g.roomImage) {
            int n;
            const uint8_t *m = ref_maskArea(&n);
            uint32_t c = chk_hash(CHK_SEED, m, (uint32_t)n);
            if (c != zLast)
                printf("z %d crc %x\n", i, c);
            if (g.currentRoom != zRoom)              /* which rooms to check: on stderr */
                fprintf(stderr, "z room %d planes %d\n", g.currentRoom, g.numZBuffer - 1);
            zRoom = g.currentRoom;
            zLast = c;
        }
        if (fbCrc) {
            uint32_t c = CHK_SEED;
            int y, rows = scumm_mainScreenHeight();
            for (y = 0; y < rows; y++)
                c = chk_hash(c, ref_frontRow(y), 320);
            if (c != fbLast)
                printf("fb %d crc %x\n", i, c);
            fbLast = c;
        }
        if (scCrc) {
            uint32_t c = chk_hash(CHK_SEED, ref_screen(), 320 * 200);
            if (c != scLast)
                printf("sc %d crc %x\n", i, c);
            scLast = c;
        }
        if (curCrc) {
            const uint8_t *im;
            int w, h, hx, hy, shown = ref_cursor(&im, &w, &h, &hx, &hy);
            uint8_t t[9];
            uint32_t c = 0xFFFFFFFFu;
            int k, mx, my;
            crc_init_table();
            for (k = 0; k < w * h; k++)
                c = crcTable[(c ^ im[k]) & 0xFF] ^ (c >> 8);
            t[0] = (uint8_t)w; t[1] = (uint8_t)h; t[2] = (uint8_t)hx; t[3] = (uint8_t)hy;
            t[4] = (uint8_t)(shown != 0);
            scumm_mousePos(&mx, &my);
            t[5] = (uint8_t)(mx >> 8); t[6] = (uint8_t)mx;
            t[7] = (uint8_t)(my >> 8); t[8] = (uint8_t)my;
            for (k = 0; k < 9; k++)
                c = crcTable[(c ^ t[k]) & 0xFF] ^ (c >> 8);
            c = ~c;
            if (c != curLast)
                printf("cur %d crc %x\n", i, c);
            curLast = c;
        }
        if (ref_paletteChanged() && palCrc)
            printf("pal %d crc %x\n", i, crc32_bytes(ref_palette(), 768));
        if (stateLog)
            fprintf(stderr, "frame %d cam %d msg %d talk %d mask %d dest %d mode %d follows %d "
                    "min %d max %d moving %d room %d width %d\n", i, g.camera.cur_x,
                    g.haveMsg, g.talkDelay, text_hasMask(), g.camera.dest_x, g.camera.mode,
                    g.camera.follows, (int)VAR(VAR_CAMERA_MIN_X), (int)VAR(VAR_CAMERA_MAX_X),
                    g.camera.movingToActor, g.currentRoom, g.roomWidth);
        if (actsLog) {                       /* as the oracle ScummVM's oracle_acts */
            int k, l;
            for (k = 1; k < NUM_ACTORS; k++) {
                const Actor *a = &g.actors[k];
                if (a->room != g.currentRoom)         /* isInCurrentRoom */
                    continue;
                printf("act %d %d %d,%d el %d mv %d box %d sc %d,%d fa %d fr %d ap %d/%d st %x vis %d cos %d cur",
                       i, k, a->x, a->y, a->elevation, a->moving, a->walkbox, a->scalex, a->scaley,
                       a->facing, a->frame, a->animProgress, a->animSpeed, a->cost.stopped,
                       a->visible, a->costume);
                for (l = 0; l < 16; l++)
                    printf(" %x", a->cost.curpos[l]);
                printf("\n");
            }
        }
        if (egoLog) {
            int k;
            for (k = 1; k < NUM_ACTORS; k++) {
                const Actor *a = &g.actors[k];
                if (a->room != g.currentRoom || !g.currentRoom)
                    continue;
                fprintf(stderr, "frame %d actor %d %d,%d moving %d box %d scale %d facing %d "
                        "dest %d,%d/%d speed %d,%d width %d\n",
                        i, k, a->x, a->y, a->moving, a->walkbox, a->scalex, a->facing,
                        a->walkdata.dest.x, a->walkdata.dest.y, a->walkdata.destbox,
                        a->speedx, a->speedy, a->width);
            }
        }
    }
    if (heapStats) {
        uint32_t u, pk, ld, ex, exb;
        heap_stats(&u, &pk, &ld, &ex, &exb);
        fprintf(stderr, "heap: %u KB, peak %u KB, %u loads, %u expired (%u KB), now %u KB\n",
                (unsigned)(heap_size() >> 10), (unsigned)(pk >> 10), (unsigned)ld, (unsigned)ex,
                (unsigned)(exb >> 10), (unsigned)(u >> 10));
        if (cdDir) {
            uint32_t reads;
            double mb, secs;
            cdsim_stats(&reads, &mb, &secs);
            fprintf(stderr, "cd: %u reads, %.2f MB from the drive, %.1f s at 2x\n",
                    (unsigned)reads, mb, secs);
        }
    }
    if (shotsFile)
        fclose(shotsFile);
    if (evOut)
        fclose(evOut);
    if (wav) {
        wav_header(wavSamples);
        fclose(wav);
    }
    if (verbLog) {                           /* --verbs: where to click, in game pixels */
        int k;
        for (k = 1; k < NUM_VERBS; k++) {
            const VerbSlot *v = &g.verbs[k];
            if (!v->verbid || v->curmode != 1)
                continue;
            fprintf(stderr, "verb %d id %d '%s' rect %d,%d-%d,%d key %d save %d\n", k, v->verbid,
                    (const char *)v->name, v->x, v->y, v->right, v->bottom, v->key, v->saveid);
        }
        for (k = 1; k < NUM_LOCAL_OBJECTS; k++) {
            const ObjectData *od = &g.objs[k];
            const uint8_t *cd;
            if (!od->obj_nr)
                continue;
            cd = getOBCDFromObject(od->obj_nr);
            if (cd)                              /* getObjOrActorName: v4 an offset, v5 OBNA */
                cd = (g.game->features & GF_SMALL_HEADER) ? cd + cd[18]
                                                          : findResourceData(MKTAG('O','B','N','A'), cd);
            fprintf(stderr, "object %d rect %d,%d %dx%d state %d walk %d,%d '%s'\n", od->obj_nr,
                    od->x_pos, od->y_pos, od->width, od->height, od->state, od->walk_x,
                    od->walk_y, cd ? (const char *)cd : "?");
        }
        for (k = 1; k < NUM_ACTORS; k++) {
            const Actor *a = &g.actors[k];
            if (a->room == g.currentRoom && a->costume)
                fprintf(stderr, "actor %d at %d,%d top %d bottom %d '%s'\n", k, a->x, a->y,
                        (int)a->top, (int)a->bottom, a->name);
        }
    }
    if (dumpG) {
        FILE *f = fopen(dumpG, "wb");
        if (f) {
            fwrite(&g, sizeof(g), 1, f);
            fclose(f);
        }
    }
    if (g.halted)
        printf("HALT: %s (step %d)\n", g.haltMsg, i);
    if (g.quit)
        printf("QUIT (step %d)\n", i - 1);
#ifdef SHADOW_CHECK
    {
        extern unsigned long shadowChecked;
        fprintf(stderr, "shadow: %lu calls checked against the linear scan\n", shadowChecked);
    }
#endif
    return 0;
}

/* o6_getDateTime: the PC's clock (ScummVM's getTimeAndDate) */
void plat_timeDate(int *t)
{
    time_t now = time(0);
    struct tm *tm = localtime(&now);
    t[0] = tm->tm_year;
    t[1] = tm->tm_mon;
    t[2] = tm->tm_mday;
    t[3] = tm->tm_hour;
    t[4] = tm->tm_min;
}


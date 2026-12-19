/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * A SCUMM interpreter for the Atari Jaguar ("a mini ScummVM" in spirit): one engine, a
 * descriptor per game, ScummVM's version branches kept where ScummVM has them.  Its games:
 * The Secret of Monkey Island (DOS VGA floppy, v4) and Indiana Jones and the Fate of Atlantis
 * (DOS floppy, v5).
 *
 * Written against ScummVM's SCUMM engine (engines/scumm/, GPL v3+, commit f0e3f05 of
 * 2026-11-24): every function carries the name of the ScummVM function it transcribes, so the
 * two can be read side by side.  Only the ORIGINAL behaviour is kept: ScummVM's workarounds
 * and "enhancements" are left out unless the original interpreter did the same (the
 * copy-protection skips ScummVM applies when copy_protection is off are kept for the oracle
 * runs only, see o_startScript and scumm_init).
 *
 * Portable C99: no dynamic allocation, all state in one struct, resources read in place from
 * the game image the platform provides (the PC loads the user's files; the Jaguar reads its
 * cartridge).  This file is GPL v3+ like the code it derives from.
 */
#ifndef SCUMM_H
#define SCUMM_H

#include <stdint.h>

/* --- limits (ScummVM script.h, scumm.h, resource_v4.cpp, readMAXS defaults) -------- */
#define NUM_SCRIPT_SLOT     80
#define NUM_SCRIPT_LOCAL    25
#define MAX_NESTING         15
#define NUM_SENTENCE        6
#define MAX_CUTSCENE        5
#define NUM_VARIABLES       800
#define NUM_BITVARIABLES    2048
#define NUM_LOCAL_OBJECTS   200
#define NUM_GLOBAL_SCRIPTS  200
#define NUM_LOCAL_SCRIPTS   60
#define NUM_ACTORS          30          /* capacity: Sam & Max 30; MI1, FOA 13 (g.numActors) */
#define NUM_VERBS           100
#define NUM_INVENTORY       80
#define NUM_GLOBAL_OBJECTS  1400        /* capacity: MI1 1000, FOA 1395 (g.numGlobalObjects) */
#define NUM_ROOMS           100
#define NUM_SOUNDS          256         /* capacity of the directories: MI1 200, FOA 250 */
#define NUM_COSTUMES        352         /* MI1 200, FOA 244, Sam & Max 349 */
#define NUM_STRINGS         50          /* _numArray: string resources */
#define STRING_MAX          320         /* FOA: room 20's balloon maps are 304 + 1 (session 5) */
#define VERB_NAME_MAX       256         /* a verb's name (was STRING_MAX: the saves keep 256) */
#define NUM_CHARSETS        9
#define NUM_FLOBJECTS       72          /* rtFlObject slots: FOA 14 in all, Sam & Max MAXS 70 */
#define NUM_ARRAYS          64          /* rtString slots: Sam & Max's _numArray is 60 */
#define NUM_NEW_NAMES       150         /* capacity: _numNewNames is 50 (v4) or 150 (v5) */

#define SCRIPT_NUM_EXCD     10001
#define SCRIPT_NUM_ENCD     10002

enum { SS_DEAD = 0, SS_PAUSED = 1, SS_RUNNING = 2 };
enum { WIO_INVENTORY = 0, WIO_ROOM = 1, WIO_GLOBAL = 2, WIO_LOCAL = 3, WIO_FLOBJECT = 4,
       WIO_NOT_FOUND = -1 };

#define OF_OWNER_MASK   0x0F
#define OF_STATE_SHL    4
#define OF_OWNER_ROOM   0x0F

/* --- variables (ScummVM vars.cpp: ScummEngine::setupScummVars, v4 and v5 parts) ----- */
enum {
    VAR_KEYPRESS = 0, VAR_EGO = 1, VAR_CAMERA_POS_X = 2, VAR_HAVE_MSG = 3, VAR_ROOM = 4,
    VAR_OVERRIDE = 5, VAR_MACHINE_SPEED = 6, VAR_ME = 7, VAR_NUM_ACTOR = 8,
    VAR_CURRENT_LIGHTS = 9, VAR_CURRENTDRIVE = 10, VAR_TMR_1 = 11, VAR_TMR_2 = 12,
    VAR_TMR_3 = 13, VAR_MUSIC_TIMER = 14, VAR_ACTOR_RANGE_MIN = 15, VAR_ACTOR_RANGE_MAX = 16,
    VAR_CAMERA_MIN_X = 17, VAR_CAMERA_MAX_X = 18, VAR_TIMER_NEXT = 19, VAR_VIRT_MOUSE_X = 20,
    VAR_VIRT_MOUSE_Y = 21, VAR_ROOM_RESOURCE = 22, VAR_LAST_SOUND = 23,
    VAR_CUTSCENEEXIT_KEY = 24, VAR_TALK_ACTOR = 25, VAR_CAMERA_FAST_X = 26,
    VAR_SCROLL_SCRIPT = 27, VAR_ENTRY_SCRIPT = 28, VAR_ENTRY_SCRIPT2 = 29,
    VAR_EXIT_SCRIPT = 30, VAR_EXIT_SCRIPT2 = 31, VAR_VERB_SCRIPT = 32,
    VAR_SENTENCE_SCRIPT = 33, VAR_INVENTORY_SCRIPT = 34, VAR_CUTSCENE_START_SCRIPT = 35,
    VAR_CUTSCENE_END_SCRIPT = 36, VAR_CHARINC = 37, VAR_WALKTO_OBJ = 38, VAR_DEBUGMODE = 39,
    VAR_HEAPSPACE = 40, VAR_RESTART_KEY = 42, VAR_PAUSE_KEY = 43, VAR_MOUSE_X = 44,
    VAR_MOUSE_Y = 45, VAR_TIMER = 46, VAR_TIMER_TOTAL = 47, VAR_SOUNDCARD = 48,
    VAR_VIDEOMODE = 49, VAR_MAINMENU_KEY = 50, VAR_FIXEDDISK = 51, VAR_CURSORSTATE = 52,
    VAR_USERPUT = 53, VAR_V5_TALK_STRING_Y = 54,
    /* version 5 on (setupScummVars: _game.version >= 5) */
    VAR_SOUNDRESULT = 56, VAR_TALKSTOP_KEY = 57, VAR_FADE_DELAY = 59, VAR_SOUNDPARAM = 64,
    VAR_SOUNDPARAM2 = 65, VAR_SOUNDPARAM3 = 66, VAR_INPUTMODE = 67,
    VAR_MEMORY_PERFORMANCE = 68, VAR_VIDEO_PERFORMANCE = 69, VAR_ROOM_FLAG = 70,
    VAR_GAME_LOADED = 71, VAR_NEW_ROOM = 72,
    /* version 6 (ScummEngine_v6::setupScummVars): numbers that v5 gives to other variables
     * (9 VAR_CURRENT_LIGHTS, 54 VAR_V5_TALK_STRING_Y, 60 VAR_NOSUBTITLES): the code that uses
     * those checks the version, where ScummVM checks for 0xFF */
    VAR_V6_SOUNDMODE = 9, VAR_ROOM_WIDTH = 41, VAR_ROOM_HEIGHT = 54, VAR_VOICE_MODE = 60,
    VAR_PRE_SAVELOAD_SCRIPT = 61, VAR_POST_SAVELOAD_SCRIPT = 62, VAR_LEFTBTN_HOLD = 74,
    VAR_RIGHTBTN_HOLD = 75, VAR_V6_EMSSPACE = 76, VAR_RANDOM_NR = 118,
    VAR_TIMEDATE_YEAR = 119, VAR_CHARSET_MASK = 123, VAR_TIMEDATE_HOUR = 125,
    VAR_TIMEDATE_MINUTE = 126, VAR_TIMEDATE_DAY = 128, VAR_TIMEDATE_MONTH = 129
};

/* getCurrentLights (gfx.cpp): v6 has no lights, the room is lit and the actors coloured */
#define LIGHTMODE_room_lights_on    2
#define LIGHTMODE_actor_use_colors  8
#define getCurrentLights() (g.game->version >= 6 ? \
    (LIGHTMODE_room_lights_on | LIGHTMODE_actor_use_colors) : VAR(VAR_CURRENT_LIGHTS))

/* --- script VM (ScummVM script.h) --------------------------------------------------- */
typedef struct {
    uint32_t offs;
    int32_t  delay;
    uint16_t number;
    uint16_t delayFrameCount;
    uint8_t  status, where, freezeResistant, recursive, freezeCount, didexec,
             cutsceneOverride, cycle;
} ScriptSlot;

typedef struct {
    uint16_t number;
    uint8_t  where, slot;
} NestedScript;

typedef struct {
    uint8_t verb, preposition, freezeCount;
    uint16_t objectA, objectB;
} SentenceTab;

/* --- actors (ScummVM actor.h: Actor, the v4 = base-class fields) ------------------- */
typedef struct { int16_t x, y; } Point;
typedef struct { Point ul, ur, lr, ll; } BoxCoords;

#define OLD_INVALID_BOX 255         /* kOldInvalidBox (getBoxBaseAddr compares with it) */
/* Actor::kInvalidBox: kOldInvalidBox with GF_SMALL_HEADER, kNewInvalidBox (0) otherwise */
#define INVALID_BOX     ((g.game->features & GF_SMALL_HEADER) ? 255 : 0)
enum { MF_NEW_LEG = 1, MF_IN_LEG = 2, MF_TURN = 4, MF_LAST_LEG = 8, MF_FROZEN = 0x80 };
enum { kBoxXFlip = 0x08, kBoxYFlip = 0x10, kBoxPlayerOnly = 0x20, kBoxLocked = 0x40,
       kBoxInvisible = 0x80 };

typedef struct {
    Point   dest;
    uint8_t destbox;
    int16_t destdir;
    Point   cur;
    uint8_t curbox;
    Point   next;
    Point   point3;
    int32_t deltaXFactor, deltaYFactor;
    uint16_t xfrac, yfrac;
} ActorWalkData;

/* ScummVM CostumeData (the classic costume's part) */
typedef struct {
    uint16_t animCounter;
    uint8_t  soundCounter;
    uint16_t stopped;
    uint16_t curpos[16], start[16], end[16], frame[16];
} CostumeData;

typedef struct {
    int16_t x, y;                 /* _pos */
    int16_t room;
    int16_t costume;
    int16_t elevation;
    int16_t facing, targetFacing;
    uint8_t number;
    uint8_t visible, moving, ignoreBoxes, forceClip, shadowMode, ignoreTurns;
    uint8_t costumeNeedsInit, needRedraw, needBgReset;
    uint8_t initFrame, walkFrame, standFrame, talkStartFrame, talkStopFrame, frame;
    uint8_t talkColor, width, scalex, scaley, animSpeed, animProgress;
    uint16_t boxscale;            /* a scale, or 0x8000 | scale slot */
    uint8_t walkbox;
    uint8_t speedx, speedy;
    int16_t lastValidX, lastValidY;
    int16_t talkPosX, talkPosY;
    uint8_t walkScript, talkScript;
    uint8_t sound[8];             /* _sound[8]: v6 sets all of them; v4/v5 the first */
    ActorWalkData walkdata;
    uint8_t palette[32];
    char    name[64];             /* MI1: 33 bytes at most (Italian, room 28) */
    int32_t top, bottom;          /* the drawn extent (drawActorCostume); 0x7FFFFFFF: nothing */
    CostumeData cost;
    int32_t animVariable[27];     /* v6 setAnimVar / getAnimVar */
} Actor;

/* --- objects in the current room (ScummVM ObjectData, the v4 fields) --------------- */
typedef struct {
    uint32_t OBIMoffset, OBCDoffset;  /* from roomImgPtr / roomPtr */
    int16_t  walk_x, walk_y;
    uint16_t obj_nr;
    int16_t  x_pos, y_pos;
    uint16_t width, height;
    uint8_t  actordir, parent, parentstate, state, fl_object_index, flags;
} ObjectData;

/* ScummVM StringSlot: a text slot (0 talk, 1 text, 2 debug, 3 banner), with its default */
typedef struct {
    int16_t xpos, ypos, right, height;
    uint8_t color, charset, center, overhead, no_talk_anim;
} TextSlot;

typedef struct {
    int16_t x, y, right, bottom;         /* curRect: x, y set by the script, right/bottom by drawVerb */
    int16_t oldLeft, oldTop, oldRight, oldBottom;   /* oldRect: what drawVerb drew; left -1: none */
    uint8_t color, hicolor, dimcolor, bkcolor, type, charset, curmode, saveid, key, center,
            prep, hasName;               /* hasName: the rtVerb resource exists */
    uint16_t verbid, imgindex;
    const uint8_t *image;        /* the rtVerb resource as an image (kImageVerbType): the
                                    object's OBIM block, in place in its room; 0: none */
    uint8_t  name[VERB_NAME_MAX];   /* MI1: ~111 bytes (dialogue choices); was 64: cut them */
} VerbSlot;

/* ScummVM ColorCycle (gfx.h) */
typedef struct {
    uint16_t delay, counter, flags;
    uint8_t  start, end;
} ColorCycle;

/* --- the games (ScummVM detection_tables.h: the entries this engine runs) ------------- */
enum { GID_MONKEY_VGA = 1, GID_INDY4 = 2, GID_SAMNMAX = 3 };
#define GF_SMALL_HEADER 0x01                /* v4: LE32 size + 2-character tag blocks */
typedef struct {
    int id;                                 /* GID_* */
    const char *gameid;                     /* ScummVM's gameid */
    int version;                            /* the SCUMM version */
    unsigned features;                      /* GF_* */
    const char *indexFile;                  /* the index (v4 000.LFL, v5 ATLANTIS.000) */
    int keypadZero;                         /* the port's: the key the keypad's 0 sends while
                                             * the verbs are up (keypad.c); 0: none.  Indy4
                                             * 'i', the IQ points (script 4 -> script 150) */
    int keypadOne;                          /* the port's: the key the keypad's 1 always sends;
                                             * 0: none.  Sam & Max 'q': Highway Surfin's way
                                             * out (session 10, the user's choice: OPTION stays
                                             * ESC, the cutscenes' override) */
} GameDesc;
extern const GameDesc gameMonkeyVGA, gameIndy4, gameSamnmax;

/* --- the game image (provided by the platform) --------------------------------------- */
typedef struct {
    const GameDesc *game;
    const uint8_t *file[5];          /* the data files, decrypted: v4 DISKnn.LEC [1]..[4]; v5 [1],
                                        and [IMG_WINDOW] the banks' window */
    uint32_t file_size[5];
    const uint8_t *charsetFont[NUM_CHARSETS];   /* CharsetRendererCommon::_fontPtr; 0: absent */
    const uint8_t *charsetBlock[NUM_CHARSETS];  /* v5+: the CHAR block in place (no cache) */
    uint8_t  charset_room[NUM_CHARSETS];        /* v5+: its place, the cache's source (DCHR) */
    uint32_t charset_offs[NUM_CHARSETS];
    /* the cartridge's banks (tools/v5jag.py): a room's pictures (its RMIM and OBIMs, in a
     * JIMG block) are in bank room_img_bank at room_img_offs; bank 0: in its ROOM, as the
     * original.  The platform shows one bank at a time (plat_imageBank) and registers that
     * window as file[IMG_WINDOW] (the saves' pointers into it). */
    uint8_t  room_img_bank[NUM_ROOMS];
    uint32_t room_img_offs[NUM_ROOMS];
    /* the floating objects' pictures (tools/v5jag.py FLIM: a copy of each OBIM in the fixed
     * pages, its room's bank not being the one shown): LE16 count, per object room (byte),
     * number (LE16), offset from here (LE32); 0: none */
    const uint8_t *flim;
    uint8_t  room_file[NUM_ROOMS];   /* which file holds the room (v4 index 0R / LF; v5 DROO) */
    uint32_t room_base[NUM_ROOMS];   /* the room block's offset in it, 0 = none (v4: the LF block
                                        + 8, i.e. its RO; v5: LOFF, i.e. its ROOM) */
    uint8_t  script_room[NUM_GLOBAL_SCRIPTS];   /* a resource = its room's base + its offset */
    uint32_t script_offs[NUM_GLOBAL_SCRIPTS];
    uint8_t  sound_room[NUM_SOUNDS];
    uint32_t sound_offs[NUM_SOUNDS];
    uint8_t  costume_room[NUM_COSTUMES];
    uint32_t costume_offs[NUM_COSTUMES];
    /* the global objects: owner | state << 4 and the class bits of object i are at
     * objOwnerState[i * objStride] and objClass + i * objStride (v4 0O: 3 bytes of class,
     * then owner/state, stride 4; v5 DOBJ: the owner/state bytes, then LE32 classes) */
    const uint8_t *objOwnerState, *objClass;
    int objStride, objClassBytes;
    int numGlobalObjects;            /* v4 1000; v5 DOBJ's count */
    /* v6: MAXS's _numArray, and the AARY block's contents (the global arrays, defined before
     * the boot: readArrayFromIndexFile); 0: none */
    int numArray;
    const uint8_t *aary;
    uint32_t aarySize;
} GameImage;

/* --- the whole interpreter ----------------------------------------------------------- */
typedef struct {
    const GameImage *img;
    const GameDesc *game;            /* g.img->game: _game */
    int numGlobalObjects;            /* _numGlobalObjects */
    int numActors;                   /* _numActors: 13, Sam & Max 30 (scumm.cpp) */

    /* VM */
    ScriptSlot   slot[NUM_SCRIPT_SLOT];
    NestedScript nest[MAX_NESTING];
    int32_t      localvar[NUM_SCRIPT_SLOT][NUM_SCRIPT_LOCAL + 1];
    uint8_t      numNestedScripts;
    uint8_t      currentScript;
    uint8_t      opcode;
    const uint8_t *scriptOrgPointer, *scriptPointer;
    int32_t      resultVarNumber;
    int32_t      vmStack[256];          /* ScummVM _vmStack[256]: v6 lives on it */
    int          stackPos;
    uint32_t     cutScenePtr[MAX_CUTSCENE];
    uint8_t      cutSceneScript[MAX_CUTSCENE];
    int16_t      cutSceneData[MAX_CUTSCENE];
    uint8_t      cutSceneScriptIndex, cutSceneStackPointer;
    SentenceTab  sentence[NUM_SENTENCE];
    uint8_t      sentenceNum;

    int32_t  vars[NUM_VARIABLES];
    uint8_t  bitVars[NUM_BITVARIABLES / 8];

    /* objects */
    uint32_t classData[NUM_GLOBAL_OBJECTS];
    uint8_t  objectOwnerTable[NUM_GLOBAL_OBJECTS];
    uint8_t  objectStateTable[NUM_GLOBAL_OBJECTS];
    ObjectData objs[NUM_LOCAL_OBJECTS];
    int      numObjectsInRoom;
    uint16_t inventory[NUM_INVENTORY];
    const uint8_t *inventoryPtr[NUM_INVENTORY];   /* rtInventory: the OC block, in place */
    /* rtFlObject (loadFlObject): per slot (objs[].fl_object_index, 1..) the room the object
     * came from, 0 = free (saved); its code and picture follow from it (flob_bind: not saved) */
    uint8_t  flobRoom[NUM_FLOBJECTS];
    const uint8_t *flobBase[NUM_FLOBJECTS];    /* its OBCD - 8: ScummVM's FLOB, OBCDoffset 8 */
    const uint8_t *flobObim[NUM_FLOBJECTS];    /* its OBIM (FLIM) */

    /* room */
    int      currentRoom, roomResource;
    uint8_t  resourceMapper[128];    /* o5_pseudoRoom: room numbers >= 0x80 */
    const uint8_t *roomPtr;          /* the RO block, header included */
    const uint8_t *roomImgPtr;       /* the block holding its RMIM and OBIMs: roomPtr, or its
                                        JIMG in the bank shown (res_roomImages) */
    const uint8_t *roomImage;        /* the room's BM data (_IM00_offs); 0: no picture */
    int      numZBuffer;             /* _gdi->_numZBuffer: the image and its z-planes */
    int      transparentColor;       /* _gdi->_transparentColor (TRNS; v4 255) */
    int      roomWidth, roomHeight;
    uint32_t localScriptOffsets[NUM_LOCAL_SCRIPTS];
    uint32_t ENCD_offs, EXCD_offs;
    struct { int cur_x, cur_y, dest_x, dest_y, mode, follows, last_x, movingToActor,
             leftTrigger, rightTrigger; } camera;
    int      screenStartStrip, screenEndStrip, mainXStart;   /* cameraMoved */
    int      screenWidth, screenHeight;
    uint8_t  roomPalette[256];
    uint32_t roomPaletteGen;     /* + 1 at every write of roomPalette: the platform's tables */

    /* actors, strings, verbs, cursor */
    Actor    actors[NUM_ACTORS];
    uint8_t  strings[NUM_STRINGS][STRING_MAX];
    TextSlot string[6], stringDefault[6];
    int      actorToPrintStrFor;
    VerbSlot verbs[NUM_VERBS];
    struct { int state, animate, animateIndex, width, height, hotspotX, hotspotY; } cursor;
    uint16_t cursorImages[4][16];        /* _cursorImages: one bit a pixel, bit 15 leftmost */
    uint8_t  cursorHotspots[8];
    uint8_t  grabbedCursor[1024];        /* the image, 0xFF transparent (v4, v5: 16 x 16;
                                          * v6: up to 1 KB, ScummVM's 8 KB) */
    int      userPut, currentCursor;
    int      haveMsg, talkDelay;
    int      egoPositioned;
    int      verbMouseOver;              /* the verb drawn highlighted */
    uint8_t  charsetColorMap[16];        /* _charsetColorMap: [1] is the text colour */
    uint8_t  charsetData[NUM_CHARSETS][16];   /* the colour maps SO_CHARSET_COLOR sets */
    int      newEffect, switchRoomEffect, switchRoomEffect2;
    int      doEffect;                   /* startScene: fadeIn(newEffect) at the next handleEffects */
    int      screenEffectFlag;           /* a fadeIn since the last fadeOut */
    int      fullRedraw;

    /* palette (palette.c) */
    uint8_t  currentPalette[768];
    uint8_t  shadowPalette[256];
    int      palDirtyMin, palDirtyMax;
    int      curPalIndex;
    ColorCycle colorCycle[16];
    uint8_t  colorUsedByCycle[256];  /* v5 initCycl: the colours a cycle moves */
    uint8_t  palManipPalette[768];
    uint16_t palManipIntermediatePal[768];
    int      palManipStart, palManipEnd, palManipCounter;

    /* set by the platform before scumm_init, kept by it */
    int      trace;                  /* 1: print ScummVM's DEBUG_OPCODES/DEBUG_SCRIPTS lines */
    int      soundcard;              /* VAR_SOUNDCARD: 3 AdLib (the port), 0 none (an oracle run) */
    int      debugMode;              /* VAR_DEBUGMODE: 0 (the port); 1 matches a ScummVM run with a debug level */
    int      voiceMode;              /* v6 _voiceMode: 0 voice, 1 voice + text, 2 text only (ScummVM
                                        speech_mute: an oracle run without voices) */
    int      bootParam;              /* runBootscript's args[0] (ScummVM --boot-param) */
    uint32_t randSeed;               /* Common::RandomSource; a ScummVM run with --random-seed=N starts at N */
    int      copyProtection;         /* 1: the Dial-A-Pirate wheel (script 152) runs (the port);
                                        0: skipped, as ScummVM's copy_protection=false (the oracle's) */
    int      quit;                   /* o5_systemOps SO_QUIT: the platform ends the game after the round */
    int      forceBannerVirtScreen;  /* findVirtScreen answers the banner's (the banner drawing) */
    int      postGUICharMask;        /* after a banner: the next restoreCharsetBg clears the text */
    int      drawingObject;          /* the object drawObject is drawing (a FATAL's message) */
    int      saveLoadFlag;           /* _saveLoadFlag: 1 save, 2 load, at this round's handleSaveLoad */
    int      saveTemporaryState;     /* _saveTemporaryState: roomOps SO_ROOM_SAVEGAME's (slot 99,
                                      * kept in memory, no iMUSE state; Indy4's journal) */
    int      completeScreenRedraw;   /* _completeScreenRedraw: a load sets it */
    int      noBoot;                 /* set by the platform: scumm_init runs no boot script (the
                                      * game comes from a save, as ScummVM's --save-slot) */
    int      loadFromLauncher;       /* _loadFromLauncher: loaded before the first round; v6 runs
                                      * the post-save/load script at its handleSaveLoad */
    int      halted;                 /* set by an unimplemented opcode */
    int      resCache;               /* the game's blocks through the cache (heap.c), not in
                                        place: v6 (scumm_init), from a disc */
    char     haltMsg[96];
} Scumm;

extern Scumm g;

/* --- platform: tracing and fatal errors ---------------------------------------------- */
void plat_trace(const char *line);
void plat_logf(const char *fmt, ...);            /* a line of diagnostics (PC stderr, Jaguar COM8) */
void plat_timeDate(int *t);                        /* o6_getDateTime: year - 1900, month 0-11,
                                                      day, hour, minute */
int  plat_virtPixel(int virt, int x, int y);       /* a virtual screen's pixel at (x, y) of its
                                                      own (vs->getPixels: xstart applies) */
/* SCUMM_PROF (a Jaguar build with LOOP_PROF): plat_prof(n) marks the start of section n of
 * scummLoop; the platform sums the time between marks.  Nothing at all elsewhere. */
void plat_prof(int section);
#ifdef SCUMM_PROF
#define PROF(n) plat_prof(n)
#else
#define PROF(n) ((void)0)
#endif
/* SCUMM_PPENTRY (a Jaguar build with PP_ENTRY): startScene tells the platform a room entry
 * began (the sampling profiler counts from there to the round's end).  Nothing elsewhere. */
void plat_sceneStart(int room);
#ifdef SCUMM_PPENTRY
#define SCENE_START(room) plat_sceneStart(room)
#else
#define SCENE_START(room) ((void)0)
#endif
/* SCUMM_APROF (a Jaguar build with AUDIO_PROF): the music driver's sections, in the
 * platform's music interrupt only, as a stack: APUSH(n) enters section n, APOP() goes back to
 * the one it interrupted (csrc/jag/jag_audio.c names them) */
void plat_apush(int section);
void plat_apop(void);
#ifdef SCUMM_APROF
#define APUSH(n) plat_apush(n)
#define APOP() plat_apop()
#else
#define APUSH(n) ((void)0)
#define APOP() ((void)0)
#endif
enum { AP_IMUSE, AP_PARSER, AP_NOTES, AP_VOICES, AP_RING, AP_EVENTS, AP_FADERS, AP_DEFERRED,
       AP_N };
void plat_error(const char *msg);
void plat_drawBox(int x, int y, int x2, int y2, int color);   /* drawBox: the fill */
void plat_room(void);             /* startScene: g.roomPtr is the new room (0: none) */
/* the cartridge's bank 'bank' shown in the pictures' window (the GPU idle first: nothing
 * queued may still read the bank shown before); returns the window */
const uint8_t *plat_imageBank(int bank);
#define IMG_WINDOW 2               /* GameImage.file[]: the window, for the saves' pointers */
void plat_setPalette(int first, int num, const uint8_t *rgb);  /* updatePalette: 8-bit RGB */
/* setShadowPalette's search (palette.c): the platform's, if it has one (1: done, the table
 * written); else 0, and shadow_buckets does it.  The Jaguar's GPU, session 13. */
int  plat_shadowMatch(const uint8_t *basepal, const uint8_t *pal, uint8_t *table, int redScale,
                      int greenScale, int blueScale, int startColor, int endColor, int count);
void shadow_buckets(const uint8_t *basepal, const uint8_t *pal, uint8_t *table, int redScale,
                    int greenScale, int blueScale, int startColor, int endColor, int count);

/* --- platform: the picture.  The ScummVM functions that touch pixels, called where ScummVM
 * calls them with ScummVM's arguments.  The PC's are ScummVM's own (csrc/ref/, the reference
 * renderer); the Jaguar's are the GPU, Blitter and OP, checked against the PC's. */
enum { DB_ALLOW_MASK_OR = 1, DB_DRAW_MASK_ON_ALL = 2, DB_OBJECT_MODE = 8 };  /* Gdi::DrawBitmapFlags */
#define USAGE_BIT_DIRTY     96                            /* gfx usage bits (usage_bits.h) */
#define USAGE_BIT_RESTORED  95
void plat_initScreens(int b, int h);                      /* initScreens */
void plat_initBGBuffers(int height);                      /* initBGBuffers: g.numZBuffer planes */
void plat_drawBitmap(const uint8_t *ptr, int x, int y, int width, int height,
                     int stripnr, int numstrip, int flag); /* Gdi::drawBitmap, main screen */
/* Gdi::resetBackground for nstrips strips side by side from strip, the same rows (the port's:
 * the Jaguar copies them in one blit) */
void plat_resetBackground(int top, int bottom, int strip, int nstrips);
void plat_markRectAsDirty(int virt, int left, int right, int top, int bottom); /* clipped */
void plat_drawDirtyScreenParts(void);
/* drawBomp (bomp.cpp) onto the main screen's visible window at (x, y) of its own, clipped to
 * it: src the BOMP's lines (after its 10-byte header), srcw x srch; scaleX, scaleY 255: not
 * scaled (bigCostumeScaleTable); shadowMode 0, 1 (colour 13: _shadowPalette[under]) or 3
 * (colours 0-7: _shadowPalette[under + colour * 256]); colour 255 transparent */
void plat_drawBomp(const uint8_t *src, int srcw, int srch, int x, int y, int scaleX, int scaleY,
                   int shadowMode);
/* gfx.c: drawBomp itself onto a window laid out as the main screen (dst = its pixel (0, 0),
 * pitch, w x h): both platforms' plat_drawBomp */
void bomp_draw(uint8_t *win, int pitch, int vw, int vh, const uint8_t *src, int srcw, int srch,
               int x, int y, int scaleX, int scaleY, int shadowMode);
/* its parts (gfx.c): the walk down the lines, a line drawn by the 68000 (ctx: &shadowMode) */
typedef void (*BompLineFn)(void *ctx, const uint8_t *runs, uint8_t *row, int srcw, int clipLeft,
                           int clipRight, const uint8_t *scalingX);
void bomp_lines(uint8_t *win, int pitch, int vw, int vh, const uint8_t *src, int srcw, int srch,
                int x, int y, int scaleX, int scaleY, uint8_t *scalingX, BompLineFn line,
                void *ctx);
void bomp_drawLine(void *ctx, const uint8_t *runs, uint8_t *row, int srcw, int clipLeft,
                   int clipRight, const uint8_t *scalingX);
extern const uint8_t bigCostumeScaleTable[768];
/* a costume cel: ScummVM's ByleRLEData at byleRLEDecode, and the renderer's state */
typedef struct {
    const uint8_t *src;          /* the cel's RLE data (after its 12-byte CostumeInfo) */
    int skipLines;               /* skipCelLines(num) first; 0: none */
    int x, y;                    /* compData.x, y: the first column drawn, the top line */
    int width, height;           /* the cel's, unscaled */
    int skipWidth;               /* the columns to decode */
    int scaleX, scaleY;          /* 255: not scaled */
    int scaleXIndex, scaleYIndex, scaleXStep;
    int scaleXIndexStep;         /* the x index's step a column: v4 +1 ("From MONKEY1 EGA
                                  * disasm"), later versions scaleXStep */
    int colorMask, colorShr;     /* 16 colours: 15, 4; 32: 7, 3 */
    int boundsRight, boundsBottom;   /* boundsRect (left and top are 0) */
    int zbuf;                    /* the z-plane masking the actor */
    int actor;
    const uint8_t *palette;      /* the renderer's _palette (setPalette), 32 bytes, valid
                                  * for the call only */
    int palShadow;               /* the palette holds the shadow colour (13) */
    unsigned pass;               /* the processActors call the cel is drawn in: within one,
                                  * shadowTable's bytes do not change */
    const uint8_t *shadowTable;  /* v5+: _shadowPalette, a pixel whose palette colour is 13
                                  * becomes shadowTable[the pixel under it]; 0: none (v4) */
    int shadowAll;               /* the actor's _shadowMode & 0x20: every pixel drawn becomes
                                  * shadowTable[the pixel under it] */
} CelDraw;
extern const uint8_t smallCostumeScaleTable[256];
void plat_drawCel(const CelDraw *c);                     /* skipCelLines + byleRLEDecode */
void costume_beginPass(void);        /* processActors: a new CelDraw pass */
/* Gdi::drawBitmap into virtual screen virt (drawVerbBitmap: the verbs' screen, z-buffer off,
 * one buffer), at (x strip, y) of its own */
void plat_drawBitmapVirt(int virt, const uint8_t *ptr, int x, int y, int width, int height,
                         int stripnr, int numstrip, int flag);
/* restoreBackground's fill or copy: virt, the rectangle in its own coordinates, clipped */
void plat_restoreBackground(int virt, int left, int top, int right, int bottom, int backColor);
void plat_restoreCharsetBg(int virt);                     /* restoreCharsetBg's pixels */
/* CharsetRendererClassic::printCharIntern + drawBitsN: one glyph (after its 4-byte header),
 * bpp bits a pixel, through the colour map.  toText: into the text surface at screen (x, y);
 * else into virtual screen virt at (x, y) of its own (xstart applies to the main screen).
 * drawTop: the y the clipping counts from (ScummVM's drawTop). */
void plat_drawChar(int virt, int toText, int x, int y, int drawTop, const uint8_t *glyph,
                   int bpp, int width, int height, const uint8_t *cmap);
void plat_setCursor(const uint8_t *img, int w, int h, int hotX, int hotY); /* 0xFF: clear */
void plat_showMouse(int show);                            /* CursorMan.showMouse */
void plat_fadeIn(int effect);                             /* fadeIn's switch, the drawing */
void plat_fadeOut(int effect, int run);                   /* fadeOut: run = the effect runs */
/* dissolveEffect(width, height): the blocks of the main screen copied to the screen in the
 * order the logic drew from the game's random source: offsets[n] (y * 320 + x of each block,
 * pitch 320), width x height each.  The buffer: the platform's (plat_dissolveBuffer). */
uint16_t *plat_dissolveBuffer(int n);
void plat_dissolve(int width, int height, const uint16_t *offsets, int n);
#define VIRT_BANNER 3
/* The message banner (showOldStyleBannerAndPause, text.c), its pixels and its wait.  The
 * virtual screens' numbers: 0 main, 1 text, 2 verbs, 3 the banner (80, 320 x 12). */
void plat_saveSurfacesPreGUI(void);       /* the text, main and verb surfaces kept; the text
                                             stamped onto the main screen */
void plat_restoreSurfacesPostGUI(void);   /* them back, main and verbs dirty in full */
void plat_fillVirtScreen(int virt, int color);           /* memset of its w x h */
void plat_drawPixel(int virt, int x, int y, int color);  /* at (x, y) of its own */
void plat_setDirtyRange(int virt, int top, int bottom);
void plat_updateDirtyScreen(int virt);
/* drawDirtyScreenParts proper (the three screens into the system screen), without what
 * plat_drawDirtyScreenParts adds at a round's end (the Jaguar's hand-over, the checks) */
void plat_drawDirtyScreenPartsOnly(void);
void plat_pauseEngine(int pause);         /* pauseEngine: the sound stops where it is */
/* waitForBannerInput(-1): the screen shown (waitForTimer), then the first key or click; the
 * key's ASCII, 0 for a click (ScummVM's KEYCODE_INVALID) */
int  plat_waitBannerInput(void);
void plat_clearTextSurface(void);         /* clearTextSurface: all CHARSET_MASK_TRANSPARENCY */
/* scummLoop_handleSaveLoad: g.saveLoadFlag 1 save, 2 load; the platform keeps the bytes
 * (scumm_save / scumm_load).  Returns 1 on success. */
int  plat_saveLoad(int flag);
/* the temporary state's room (SO_ROOM_SAVEGAME, ScummVM's slot 99 file): the packed state,
 * kept until the next one */
/* the temporary state's buffer: need 0 the platform's usual one, or 0 when it has no room for
 * it; need n (its measured size) one of n bytes at least */
void plat_tempStateBuffers(uint8_t **packed, uint32_t *packedMax, uint32_t need);
void plat_tempStateDone(void);                 /* after the load: the buffer may go */
/* the game's small file (SO_SAVE_STRING / SO_LOAD_STRING: Indy4's IQ points, ScummVM's
 * TARGET.iq): write = 1 stores len bytes of buf, 0 reads up to len bytes into buf.  Returns
 * the bytes written or read, -1 if it cannot (no file to read). */
int  plat_stringFile(int write, uint8_t *buf, int len);

/* --- saveload.c: the game's state (ScummVM saveLoadWithSerializer, its v4 part) -------
 * Little-endian fields of fixed width, the same on the PC and the Jaguar; pointers into the
 * game image as (disk, offset).  Taken at scummLoop's handleSaveLoad, between the music
 * timer and runAllScripts, as ScummVM does. */
typedef struct {
    uint8_t *buf;                /* the state's bytes as they are; 0: packed (pk) or counted */
    uint32_t pos, max;           /* in the state */
    uint8_t *pk;                 /* the packed stream (saveload.c); 0 with buf 0: counted only */
    uint32_t pkPos, pkMax, zrun; /* in it; the run of zeros pending or left */
    int      loading, err;
    uint32_t version;            /* the save's format (saveload.c SAVE_VERSION) */
} Ser;
void ser_int(Ser *s, void *p, int size, int isSigned);
void ser_bytes(Ser *s, void *p, uint32_t n);
void ser_imgptr(Ser *s, const uint8_t **p);
#define SER(s, x) ser_int((s), &(x), (int)sizeof(x), ((__typeof__(x))-1) < 0)
void ser_arr(Ser *s, void *a, int size, uint32_t count, int isSigned);
#define SER_ARR(s, a) ser_arr((s), (a), (int)sizeof((a)[0]), (uint32_t)(sizeof(a) / sizeof((a)[0])),                               ((__typeof__((a)[0]))-1) < 0)
/* The file: "JMIZ", LE32 the state's size, then the state with each run of zero bytes as
 * 0, n (n 1..255), packed and unpacked as it is serialized (no buffer for the state itself). */
uint32_t scumm_saveSize(void);                         /* the file's size now; 0: cannot */
uint32_t scumm_save(uint8_t *out, uint32_t outMax);   /* its size; 0: does not fit */
int  scumm_load(const uint8_t *in, uint32_t len);      /* 0: not a save */
void boxes_saveLoad(Ser *s);
void gfx_saveLoad(Ser *s);
void text_saveLoad(Ser *s);
void sound_saveLoad(Ser *s);
void world_saveLoad(Ser *s);
void ad_saveLoad(Ser *s);
void loop_saveLoad(Ser *s);
void world_afterLoad(void);              /* the room's static data, the screens, the buffers */
void heap_saveLoad(Ser *s);              /* the dynamic resources (heap.c) */
/* a ScummVM save read into the engine (csrc/pc/svm_import.c, the PC's): the modules' parts */
void boxes_import(const uint8_t *boxd, uint32_t nd, const uint8_t *boxm, uint32_t nm,
                  const uint16_t slots[20][6]);
void text_import(int curId, int color, const uint8_t *buf256, int bufPos, int keep, int talkAnims,
                 int charsetCol);
void loop_import(int b, int h);          /* _screenB, _screenH */
void gfx_import(const uint32_t *bits, int bgRedraw);
void sound_importLoaded(int sound);
void sound_importReset(void);
int  world_objectRoom(int obj);          /* the room whose OBCDs hold the object; 0: none */
void world_importInventory(int slot, int obj, const uint8_t *obcd, uint32_t n);
void world_importFlob(int slot, const uint8_t *flob, uint32_t n);
void world_importReset(void);
void script_afterLoad(void);             /* the port's: the script slots in use counted */
void loop_afterLoad(void);
void gfx_afterLoad(void);
void text_afterLoad(void);
void actor_cameraMoved(void);
void redrawVerbs(void);
void text_pauseBanner(void);
void updateCursor(void);
void plat_warpMouse(int x, int y);       /* _system->warpMouse: the platform's cursor there */

/* --- res.c: resources in place, and the blocks inside them (resource.cpp) ---------- */
#define MKTAG(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((c) << 8) | (d))
const uint8_t *res_get(int type, int n);           /* getResourceAddress: RT_ROOM ... RT_CHARSET */
int res_exists(int type, int n);                    /* the game has it (its place is known) */
int  res_isLoaded(int type, int n);                /* in the cache (always without one) */
/* The cache's reads (res.c), by the block's place in the game's files (GameImage file 0 the
 * index, 1.. the data files; the offset in the file): its size, header included (0: none),
 * and its bytes.  The memory's image, or a disc (csrc/cd: the extent table); a disc read may
 * write up to RES_SLACK - 1 bytes past the end, so res_get allocates them too. */
uint32_t plat_resourceSize(int file, uint32_t offs);
void plat_readResource(uint8_t *dst, int file, uint32_t offs, uint32_t size);
#define RES_SLACK 32
/* a CD title's file 3: the flobjects' copies made at build time (world.c flob_bind) */
#define FLOB_FILE 3
#define OBCD_PACK_KEY 0xF0000000UL   /* + (room << 13): its OBCD blocks, in file 3 (tools/snm_cd.py obcd_packs) */
const uint8_t *res_charsetFont(int id);            /* _fontPtr: the CHAR block + 29 (v4: + 17) */
int  text_curCharset(void);                        /* _charset->getCurID() */
int  sound_isInUse(int sound);                     /* Sound::isSoundInUse */
const uint8_t *res_room(int room);                 /* the room block (v4 RO, v5 ROOM) */
/* the block holding the room's RMIM and OBIMs: its ROOM, or its JIMG in its bank (mapped:
 * only for the room being entered or shown, or a room kept whole) */
const uint8_t *res_roomImages(int room);
const uint8_t *res_room_offs(int room, uint32_t offs); /* a resource of the room's file */
const uint8_t *res_script(int n);                  /* the SC / SCRP block */
const uint8_t *res_sound(int n);                   /* the SO / SOUN block */
int      res_headerSize(void);                     /* _resourceHeaderSize: 6 or 8 */
uint32_t res_blockSize(const uint8_t *block);      /* a block's size, header included */
/* findResource / findResourceData: the first sub-block of 'block' with this tag (v4: the
 * 2-character tag newTag2Old gives), header included / its data; 0 if none */
const uint8_t *findResource(uint32_t tag, const uint8_t *block);
const uint8_t *findResourceData(uint32_t tag, const uint8_t *block);
/* ResourceIterator: the sub-blocks of 'block' with one tag, in order */
typedef struct { const uint8_t *block; uint32_t pos, size; } ResIter;
void resIter_init(ResIter *it, const uint8_t *block);
const uint8_t *resIter_next(ResIter *it, uint32_t tag);
/* The game's 16- and 32-bit fields, in line (session 7).  On the 68000 (big endian; a word or
 * a long at any even address) a field at an even address is one move and, little endian, a
 * byte swap: byte by byte, a block's walk cost ~2000 clk a block on the Jaguar (resIter_next,
 * 0.44 s of the golf's entry).  The PC, and odd addresses, byte by byte. */
typedef uint16_t __attribute__((may_alias)) u16_alias;
typedef uint32_t __attribute__((may_alias)) u32_alias;
static inline uint16_t rd16(const uint8_t *p)
{
#ifdef __mc68000__
    if (!((uintptr_t)p & 1)) {
        const uint16_t v = *(const u16_alias *)p;
        return (uint16_t)((v >> 8) | (v << 8));
    }
#endif
    return (uint16_t)(p[0] | (p[1] << 8));
}
static inline uint32_t rd32(const uint8_t *p)
{
#ifdef __mc68000__
    if (!((uintptr_t)p & 1)) {
        const uint32_t v = *(const u32_alias *)p;
        return (v >> 24) | ((v >> 8) & 0xFF00u) | ((v << 8) & 0xFF0000u) | (v << 24);
    }
#endif
    return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint32_t rd32be(const uint8_t *p)
{
#ifdef __mc68000__
    if (!((uintptr_t)p & 1))
        return *(const u32_alias *)p;
#endif
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | (p[2] << 8) | p[3];
}

/* --- script.c ---------------------------------------------------------------------- */
void runScript(int script, int freezeResistant, int recursive, const int32_t *lvarptr);
void runObjectScript(int object, int entry, int freezeResistant, int recursive, const int32_t *vars);
void stopScript(int script);
void stopObjectScript(int script);
void stopObjectCode(void);
void runAllScripts(void);
void runExitScript(void);
void runEntryScript(void);
void killScriptsAndResources(void);
void freezeScripts(int flag);
void unfreezeScripts(void);
void decreaseScriptDelay(int amount);
int  isScriptInUse(int script);
int  isScriptRunning(int script);
int  isRoomScriptRunning(int script);
void doSentence(int verb, int objectA, int objectB);
void checkAndRunSentenceScript(void);
void beginCutscene(const int32_t *args);
void endCutscene(void);
void abortCutscene(void);
void beginOverride(void);
void endOverride(void);
void updateScriptPtr(void);
uint8_t  fetchScriptByte(void);
unsigned fetchScriptWord(void);
int      fetchScriptWordSigned(void);
int  readVar(unsigned var);
void writeVar(unsigned var, int value);
void push(int a);
int  pop(void);
int  resStrLen(const uint8_t *src);
void executeOpcode(uint8_t op);
#define VAR(n) (g.vars[(n)])

/* --- ops_v5.c --------------------------------------------------------------------- */
const char *opcodeName(uint8_t op);        /* the running version's table */
void opcodes_execute(uint8_t op);
const char *opcodeName_v6(uint8_t op);     /* ops_v6.c (opcodes_v6_gen.h) */
void opcodes_execute_v6(uint8_t op);

/* --- boxes.c ----------------------------------------------------------------------- */
void boxes_resetRoom(const uint8_t *room);
int  getNumBoxes(void);
int  getBoxFlags(int box);
void setBoxFlags(int box, int val);
int  getBoxScale(int box);
void setBoxScale(int box, int scale);
int  getScale(int box, int x, int y);
int  getScaleFromSlot(int slot, int x, int y);
int  getMaskFromBox(int box);
void setScaleSlot(int slot, int x1, int y1, int scale1, int x2, int y2, int scale2);
BoxCoords getBoxCoordinates(int box);
int  checkXYInBoxBounds(int box, int x, int y);
int  getClosestPtOnBox(BoxCoords box, int x, int y, int16_t *outX, int16_t *outY);
int  getNextBox(int from, int to);
void createBoxMatrix(void);
int  boxes_setBoxSet(int arg);                      /* o6_setBoxSet */
int  findPathTowards(const Actor *a, int box1, int box2, int box3, Point *foundPath);

/* --- actor.c: Actor (walking, directions, animation state) and the camera ------------ */
void actor_init(Actor *a, int mode);
void actor_put(Actor *a, int x, int y, int room);
void actor_hide(Actor *a);
void actor_show(Actor *a);
void actor_animate(Actor *a, int anim);
void actor_startAnim(Actor *a, int f);
void actor_setCostume(Actor *a, int c);
void actor_setWalkSpeed(Actor *a, int sx, int sy);
void actor_startWalk(Actor *a, int destX, int destY, int dir);
void actor_setDirection(Actor *a, int direction);
void actor_turnToDirection(Actor *a, int newdir);
void actor_faceToObject(Actor *a, int obj);
void actor_stopMoving(Actor *a);
void actor_adjustXYToBeInBox(Actor *a, int x, int y, int *ox, int *oy);
int  actor_inCurrentRoom(const Actor *a);
void walkActors(void);
void actor_setupScale(Actor *a);

/* --- costume.c: the classic costumes, as far as the logic sees them ------------------ */
const uint8_t *res_costume(int n);
void costume_reset(CostumeData *c);
void costumeDecodeData(Actor *a, int frame, unsigned usemask);
void actor_animateCostume(Actor *a);
void actor_drawCostume(Actor *a);
int  getActorFromPos(int x, int y);
void playActorSounds(void);

/* --- gfx.c: the drawing bookkeeping (usage bits, draw queue, redraw flags) ----------- */
void gfx_reset(void);
void gfx_clearUsageBits(void);
int  gfx_testUsageBit(int strip, int bit);
int  gfx_testAnyUsageBits(int strip);
void gfx_markActorRect(int left, int right, int top, int bottom, int dirtybit);
void markRectAsDirty(int virt, int left, int right, int top, int bottom, int dirtybit);
void drawLine(int x1, int y1, int x2, int y2, int color);
void restoreBackground(int left, int top, int right, int bottom, int backColor);
void gfx_handleDrawing(void);
void gfx_handleActors(void);
int  gfx_bgNeedsRedraw(void);
void addObjectToDrawQue(int object);
void clearDrawObjectQueue(void);
void markObjectRectAsDirty(int obj);
void gfx_kernelRedraw(void);                       /* o6 kernelSetFunctions 6 */
void gfx_drawObject(int idx, int scrollType);      /* drawObject (o6_stampObject) */
void enqueueObject(int number, int x, int y, int w, int h, int scaleX, int scaleY, int image,
                   int mode);                      /* v6 blast objects */
void drawDirtyScreenParts(void);                   /* the blast objects, then the platform's */
void showActors(void);
int  newDirToOldDir(int dir);
int  oldDirToNewDir(int dir);
void setCameraAt(int x, int y);
void setCameraFollows(Actor *a, int setCamera);
void actorFollowCamera(int act);
void moveCamera(void);

/* --- world.c: rooms, objects, inventory, strings ------------------------------------ */
void startScene(int room);
void startSceneEgo(int room, Actor *a, int objectNr);
int  getObjectIndex(int object);
int  whereIsObject(int object);
int  getOwner(int obj);
int  getVerbEntrypoint(int obj, int entry);
void setObjectName(int obj, const uint8_t *name);
const uint8_t *getNewName(int obj);
void nukeLocalObjectNames(void);
void resetNewNames(void);
void putOwner(int obj, int owner);
int  getState(int obj);
void putState(int obj, int state);
int  getClass(int obj, int cls);
void putClass(int obj, int cls, int set);
int  isValidActor(int id);
Actor *derefActor(int id);
void updateObjectStates(void);
int world_objsTop(void);          /* the room's object slots from here on are all free */
int  findObject(int x, int y);
int  findInventory(int owner, int idx);
int  getInventoryCount(int owner);
void addObjectToInventory(int obj, int room);
void setOwnerOf(int obj, int owner);
void runInventoryScript(int i);
int  getObjectOrActorXY(int object, int *x, int *y);
int  getObjectOrActorWidth(int object, int *width);
void getObjectXYPos(int object, int *x, int *y, int *dir);
int  getObjX(int obj);
int  getObjY(int obj);
const uint8_t *getOBCDFromObject(int obj);
const uint8_t *findObjectImageInRoom(int obj, int room);
const uint8_t *findObjectCodeInRoom(int obj, int room);  /* foCodeHeader: the OBCD */
void loadFlObject(int object, int room);
const uint8_t *flob_peek(int obj, int room);   /* a CD title: the FLOB from the disc (cached) */
#define NUM_FLOBSRC 256                        /* the flobject copies a disc may have */
void nukeFlObjects(int min, int max);                       /* o6 kernelSetFunctions 104 */                    /* SO_LOAD_OBJECT */
const uint8_t *getOBIMFromObjectData(const ObjectData *od);
const uint8_t *flob_base(int object);                      /* a flobject script's base */   /* findObjectInRoom(foImageHeader) */
uint32_t getOBCDOffs(int object);

/* --- sound.c: ScummVM's Sound, the queue in front of the player ------------------- */
void sound_init(void);
void sound_queue(int sound);
void sound_stop(int sound);
void sound_stop_all(void);
int  sound_running(int sound);
void sound_process(void);
void sound_kludge(const int32_t *list, int num);
void sound_doCommand(int num, const int32_t *args);
int  sound_speechIsPlaying(void);                    /* iMUSE: the music lowered while it talks */   /* o6 kernelSetFunctions 122 */   /* o5_soundKludge: iMUSE commands */
void sound_updateMusicTimer(void);
const uint8_t *res_sound_ad(int sound);            /* the AD chunk's data, or 0 */
/* the voice and MONSTER.SOU's effects (sound.c, P5): mode 1 an effect, 2 the voice */
void sound_talkSound(uint32_t offset, uint32_t length, int mode, int channel);
void sound_speechTick(int delta);                  /* before each round, before the music */
void sound_stopTalkSound(void);
void sound_stopTalk(void);                         /* stopTalk's: the voice off, _digiSndMode 0 */
int  sound_talkieOn(void);                         /* _digiSndMode & DIGI_SND_MODE_TALKIE */
int  text_talkingActor(void);                      /* text.c: getTalkingActor */
void text_runTalkScript(Actor *a, int frame);      /* text.c: runActorTalkScript */
/* the platform's MONSTER.SOU.  plat_souEntry: the entry at VCTL offset vctl, its num mouth
 * sync times and its length in jiffies (1; 0 without the file), from the file
 * (sound_souFromFile over plat_readSou: n bytes at offset, fewer at the end) or a table
 * (csrc/cd/soutab.c).  The entry's samples played until plat_talkStop; an effect on a channel. */
int  plat_souEntry(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies);
int  sound_souFromFile(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies);
int  plat_readSou(uint32_t offset, uint8_t *dst, int n);
void plat_talkStart(uint32_t vctl);
void plat_talkStop(void);
void plat_sfxStart(uint32_t vctl, int channel);
int  plat_sfxFinished(void);

/* --- player_ad.c: the original AdLib driver (ScummVM Player_AD) -------------------- */
#define AD_CALLBACK_FREQUENCY 472                  /* ad_onTimer calls per second */
void ad_init(void);
void ad_startSound(int sound, const uint8_t *res);
void ad_stopSound(int sound);
void ad_stopAllSounds(void);
int  ad_getMusicTimer(void);
int  ad_getSoundStatus(int sound);
void ad_onTimer(void);
void plat_opl_write(int reg, int val);             /* platform: one OPL2 register write */
/* sound.c: the music timer the platform drives (v4 Player_AD 472 Hz, v5 iMUSE's AdLib driver
 * 250 Hz), and the v5 sound resources' load state (o5_resourceRoutines) */
int  sound_timerFrequency(void);
void sound_onTimer(void);
void sound_loadResource(int sound);
void sound_nukeResource(int sound);
void plat_ad_lock(int on);                         /* platform: Player_AD's mutex */

/* --- text.c: messages and the charset metrics ------------------------------------------ */
void text_init(void);
void initCharset(int charsetno);
void printString(int m, const uint8_t *msg);
void actorTalk(const uint8_t *msg);
void displayDialog(void);
void stopTalk(void);
int  text_hasMask(void);
void text_clearCharsetMask(void);
int  text_isTalking(int act);
int  text_fontHeight(void);
int  text_getStringWidth(int arg, const uint8_t *text);
void drawVerb(int verb, int mode);
int  getVerbSlot(int id, int mode);                 /* ops_v5.c, shared with ops_v6.c */
void verb_dropImage(VerbSlot *vs);              /* nukeResource(rtVerb) */
void setVerbObject(int room, int object, int verb);
void killVerb(int slot);
void verbMouseOver(int verb);
void handleMouseOver(void);
int  findVerbAtPos(int x, int y);

/* --- palette.c: the palette and its effects ------------------------------------------- */
void resetPalette(void);
void setDirtyColors(int min, int max);
void setPalColor(int idx, int r, int gr, int b);
void applyGrayscaleToPaletteRange(int min, int max);   /* Sam & Max's noir */
void swapPalColors(int a, int b);
void copyPalColor(int dst, int src);
int  remapPaletteColor(int r, int gr, int b, int threshold);
void setCurrentPalette(int palindex);
void palette_resetRoom(void);
void initCycl(const uint8_t *ptr);
void stopCycle(int i);
void cyclePalette(void);
void palManipulateInit(int resID, int start, int end, int time);
void palManipulate(void);
void setShadowPalette(int redScale, int greenScale, int blueScale, int startColor, int endColor,
                      int start, int end);
void darkenPalette(int redScale, int greenScale, int blueScale, int startColor, int endColor);
void updatePalette(void);

/* --- cursor.c: the mouse cursor ------------------------------------------------------ */
void resetCursors(void);
void setBuiltinCursor(int idx);
void animateCursor(void);
void setCursorHotspot(int x, int y);               /* v6 */
void setCursorTransparency(int a);
void grabCursor(int x, int y, int w, int h);
void setCursorFromImg(int img, int room, int imgindex);
/* bomp.cpp bompDecodeLine (setZero): one BOMP line of len pixels, 255 included */
void bompDecodeLine(uint8_t *dst, const uint8_t *src, int len);
/* the platform's part of the v6 cursors: a virtual screen's pixels (its own coordinates, no
 * xstart), w x h into dst; useIm01Cursor: the object image's strips drawn into the main
 * screen's visible corner over colour 255 (one buffer, no z-planes), w x h grabbed into
 * dst, the corner put back */
void plat_readVirtScreen(int virt, int x, int y, int w, int h, uint8_t *dst);
void plat_clearCharsetMask(void);         /* the mask buffer's plane 0 zeroed */
extern int v6_saveSound;                  /* _saveSound: the music goes into a temporary state */
void plat_useIm01Cursor(const uint8_t *im, int w, int h, uint8_t *dst);

/* --- loop.c ----------------------------------------------------------------------- */
/* image.c: the game image from the game's own (decrypted) files, read in place */
void image_index(GameImage *img, const uint8_t *idx, uint32_t size);          /* v4 000.LFL */
void image_disk(GameImage *img, int d, const uint8_t *data, uint32_t size);   /* v4 DISKnn.LEC */
void image_charset_v4(GameImage *img, int id, const uint8_t *file);           /* v4 90x.LFL */
/* v5: the index (.000) and the data file (.001), both decrypted */
void image_v5(GameImage *img, const uint8_t *idx, uint32_t isize, const uint8_t *data, uint32_t dsize);
/* v6 (Sam & Max): the same containers (SAMNMAX.000 / .001) */
void image_v6(GameImage *img, const uint8_t *idx, uint32_t isize, const uint8_t *data, uint32_t dsize);
void scumm_init(const GameImage *img);

/* heap.c: the resource heap (ScummVM's ResourceManager over one fixed arena) */
enum {
    RT_STRING = 1,                          /* dynamic (kept in a save, never expired): v6 arrays */
    RT_INVENTORY,                           /*   an inventory object's OBCD */
    RT_FLOBJECT,                            /*   a flobject: 8 bytes, its OBCD, its OBIM */
    RT_VERB,                                /*   a verb's picture (its OBIM) */
    RT_OBJNAME,                             /*   an object's new name (setObjectName) */
    RT_ROOM, RT_FIRST_CACHED = RT_ROOM,     /* cached (copies of the game's blocks, expired) */
    RT_SCRIPT, RT_COSTUME, RT_SOUND, RT_CHARSET,
    RT_FLOBSRC,                             /*   a CD title's flobject copy from the disc */
    RT_SCRATCH,                             /* the port's: a save's bytes (heap_scratch) */
    RT_COUNT
};
void heap_reset(void);                      /* everything goes */
void heap_resetDynamic(void);               /* the dynamic resources go, the cache stays */
void heap_setSize(uint32_t bytes);          /* the arena used (before heap_reset) */
uint32_t heap_size(void);
uint8_t *heap_create(int type, int idx, uint32_t size);    /* createResource, zeroed; may expire */
uint8_t *heap_createFill(int type, int idx, uint32_t size, uint32_t zeroFrom);  /* zeroed from zeroFrom */
void heap_nuke(int type, int idx);                          /* nukeResource */
uint8_t *heap_address(int type, int idx);                   /* 0: not loaded */
void heap_touch(int type, int idx);                         /* its counter to 1 (just used) */
void heap_lock(int type, int idx);                          /* a preference, see heap.c */
void heap_unlock(int type, int idx);
int  heap_isLocked(int type, int idx);
void heap_markOld(int type, int idx);                        /* the scripts' nuke */
void heap_pin(int type, int idx);                           /* never expired until unpinned */
void heap_unpin(int type, int idx);
void heap_rename(int type, int from, int to);
uint8_t *heap_scratch(uint32_t size);       /* one block for a while, pinned; may expire */
void heap_scratchFree(void);
uint8_t *heap_scratchAt(int idx, uint32_t size); /* 0 a save's bytes, 1 the temporary state */
uint8_t *heap_scratchTry(int idx, uint32_t size); /* the same, 0 when there is no room */
uint32_t heap_blockSize(const uint8_t *p);       /* a block's bytes (heap_create's address) */
void heap_scratchFreeAt(int idx);
void heap_scratchShrink(int idx, uint32_t size); /* its first size bytes kept, the rest freed */
uint32_t heap_used(void);
void heap_countLoad(void);
void heap_stats(uint32_t *used, uint32_t *peak, uint32_t *loads, uint32_t *expired,
                uint32_t *expiredBytes);
int  scumm_resInUse(int type, int idx);     /* res.c: ScummEngine::isResourceInUse */
void plat_heapFreed(const uint8_t *p, uint32_t size);      /* before the block is reused */

/* ops_v6.c: the v6 arrays (script_v6.cpp) */
void v6_readArrayFromIndexFile(void);       /* the AARY block: defineArray for each */
int  v6_readArray(int array, int idx, int base);
void v6_writeArray(int array, int idx, int base, int value);
void scumm_initScreens(int b, int h);
int  scumm_mainScreenHeight(void);
int  scumm_virtscrHeight(int virt);
int  scumm_virtscrTop(int virt);
void clearClickedStatus(void);
void fadeIn(int effect);
void fadeOut(int effect);
int  scumm_findVirtScreen(int y);                  /* 0 main, 1 text, 2 verbs, -1 none */
void scumm_mouseMove(int x, int y);                /* platform input: game screen coordinates */
void scumm_mousePos(int *x, int *y);               /* the mouse, for the platform's cursor */
/* a key, as ScummVM's _keyPressed (its ASCII; 27 ESC, 13 Return, 9 Tab), seen by the next
 * loop round's processInput */
void scumm_keyPress(int ascii);
/* the Jaguar keypad (0-9, 10 '*', 11 '#') as the key of the verb at its place (keypad.c);
 * 0 = no verb there */
int  scumm_keypadKey(int key);
int  scumm_keypadArrow(int down);       /* the inventory arrow's key, 0: none (keypad.c) */
void scumm_mouseDown(int right);
void scumm_mouseUp(int right);
unsigned scumm_random(unsigned max);
void scummLoop(int delta);

#endif

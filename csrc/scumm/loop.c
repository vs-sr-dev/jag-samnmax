/* SPDX-License-Identifier: GPL-3.0-or-later
 * Transcribed from ScummVM (https://www.scummvm.org), the legal property of its
 * developers; the port's parts Copyright (c) 2026 Samuele Voltan.  See COPYING. */
/*
 * loop.c - start-up and the main loop.
 * ScummVM scumm.cpp: resetScumm, runBootscript, go, scummLoop, scummLoop_updateScummVars;
 * vars.cpp: resetScummVars (v4); input.cpp: processInput (the mouse); verbs.cpp: checkExecVerbs;
 * script.cpp: runInputScript; gfx.cpp: initScreens, findVirtScreen.
 */
#include <string.h>
#include "scumm.h"
#include "arith.h"
#ifdef __m68k__
#include "rng_jump.h"
#endif

static struct { int x, y; } mouse, virtualMouse;

/* the virtual screens (initScreens): 0 main, 1 text, 2 verbs; top line and height */
enum { kMainVirtScreen = 0, kTextVirtScreen = 1, kVerbVirtScreen = 2, kBannerVirtScreen = 3 };
static struct { int topline, h; } virtscr[4];

/* the buttons as ScummVM's event handler leaves them (input.cpp: msDown, msClicked) */
enum { msDown = 1, msClicked = 2 };
static int leftBtnPressed, rightBtnPressed, mouseAndKeyboardStat;
enum { MBS_LEFT_CLICK = 0x8000, MBS_RIGHT_CLICK = 0x4000, MBS_MOUSE_MASK = 0xC000,
       MBS_MAX_KEY = 0x0200 };
enum { kVerbClickArea = 1, kSceneClickArea = 2, kKeyClickArea = 4 };

/* --- the platform's input events (ScummEngine::parseEvent) ------------------------------ */
void scumm_mouseMove(int x, int y)
{
    mouse.x = x;
    mouse.y = y;
}

static int keyPressed;                       /* _keyPressed: the key of the next round */

void scumm_keyPress(int ascii)
{
    keyPressed = ascii;
}

/* where the platform draws the cursor: the mouse as the input left it */
void scumm_mousePos(int *x, int *y)
{
    *x = mouse.x;
    *y = mouse.y;
}

void scumm_mouseDown(int right)
{
    if (right)
        rightBtnPressed |= msClicked | msDown;
    else
        leftBtnPressed |= msClicked | msDown;
}

void scumm_mouseUp(int right)
{
    if (right)
        rightBtnPressed &= ~msDown;
    else
        leftBtnPressed &= ~msDown;
}

/* Common::RandomSource::getRandomNumber (ScummVM common/random.cpp), bit for bit */
unsigned scumm_random(unsigned max)
{
    g.randSeed ^= g.randSeed >> 13;
    g.randSeed ^= g.randSeed << 21;
    g.randSeed ^= g.randSeed >> 11;
    /* the 68000's mulu.w and divu.w forms (arith.h, tools/arith_check.c): the same numbers */
    return (unsigned)ar_modu(ar_mul32((uint32_t)g.randSeed, 0xDEADBF03u), (uint32_t)max + 1);
}

int scumm_mainScreenHeight(void)
{
    return virtscr[kMainVirtScreen].h;
}

int scumm_virtscrHeight(int virt)
{
    return virtscr[virt].h;
}

int scumm_virtscrTop(int virt)
{
    return virtscr[virt].topline;
}

/* initScreens: the logic keeps each virtual screen's top line and height; the screens
 * themselves are the platform's */
void scumm_initScreens(int b, int h)
{
    virtscr[kBannerVirtScreen].topline = 80;        /* v < 7, not FM-Towns */
    virtscr[kBannerVirtScreen].h = 12;
    virtscr[kMainVirtScreen].topline = b;
    virtscr[kMainVirtScreen].h = h - b;
    virtscr[kTextVirtScreen].topline = 0;
    virtscr[kTextVirtScreen].h = b;
    virtscr[kVerbVirtScreen].topline = h;
    virtscr[kVerbVirtScreen].h = g.screenHeight - h;
    plat_initScreens(b, h);
}

/* handleMouseOver (verbs.cpp): the verb under the mouse is drawn highlighted */
void handleMouseOver(void)
{
    if (g.cursor.state > 0)                  /* _completeScreenRedraw: the GUI's only */
        verbMouseOver(findVerbAtPos(mouse.x, mouse.y));
}

/* clearClickedStatus (input.cpp) */
void clearClickedStatus(void)
{
    keyPressed = 0;
    mouseAndKeyboardStat = 0;
    leftBtnPressed &= ~msClicked;
    rightBtnPressed &= ~msClicked;
}

/* The screen effects (gfx.cpp): 1-6 transitionEffect(effect - 1), 128 dissolveEffectSelector
 * (DOS: dissolveEffect(8, 4)), 129 none, 130-133 scrollEffect(133 - effect), 134
 * dissolveEffect(1, 1), 135 dissolveEffect(1, main height).  The drawing is the platform's;
 * which effect runs, and _screenEffectFlag, are the logic's. */
static void checkScreenEffect(int effect, const char *who)
{
    (void)who;
    if ((effect >= 1 && effect <= 6) || (effect >= 128 && effect <= 135) || effect == 0)
        return;
    plat_error("Unknown screen effect");
}

/* dissolveEffect (gfx.cpp), the order: a permutation of the blocks of the main screen drawn
 * from the GAME's random source (_rnd), so a dissolve moves every later random number: it
 * runs here, with ScummVM's calls; the platform draws the blocks in that order.  Offsets fit
 * 16 bits (y * 320 + x < 320 x 200). */
static void dissolveEffect(int width, int height)
{
    const int vw = 320, vh = virtscr[kMainVirtScreen].h;
    int w = vw / width, h = vh / height, i, x, y, n;
    uint16_t *offsets;

    if (vw % width)
        w++;
    if (vh % height)
        h++;
    n = w * h;
#ifdef __m68k__
    /* The Jaguar shows the dissolve's last picture only (jag_gfx.c plat_dissolve): the order
     * is not drawn, only the random source's state after its n - 1 numbers matters to the game,
     * so the source jumps there (rng_jump.h; a pixel dissolve took the 68000 seconds) */
    g.randSeed = rng_advance(g.randSeed, (uint32_t)(n - 1));
    plat_dissolve(width, height, 0, n);
    return;
#endif
    offsets = plat_dissolveBuffer(n);
    if (width == 1 && height == 1) {
        for (i = 0; i < vw * vh; i++)
            offsets[i] = (uint16_t)i;
        for (i = 1; i < n; i++) {
            int j = (int)scumm_random((unsigned)(i - 1));
            offsets[i] = offsets[j];
            offsets[j] = (uint16_t)i;
        }
    } else {
        /* offsets2: the identity order, read as the permutation is built; offsets[j] is only
         * ever written at j < i, so offsets2[i] is the order's own entry i */
        for (i = 0, x = 0; x < vw; x += width)
            for (y = 0; y < vh; y += height)
                offsets[i++] = (uint16_t)(y * 320 + x);
        /* offsets2[i] = (i % h) * height * 320 + (i / h) * width, counted along (no division
         * a block: session 5) */
        int col = 0, row = 1;                    /* i / h, i % h for i = 1 */
        if (row == h) {
            row = 0;
            col = 1;
        }
        for (i = 1; i < n; i++) {
            int j = (int)scumm_random((unsigned)(i - 1));
            offsets[i] = offsets[j];
            offsets[j] = (uint16_t)(row * height * 320 + col * width);
            if (++row == h) {
                row = 0;
                col++;
            }
        }
    }
    plat_dissolve(width, height, offsets, n);
}

static void screenDissolve(int effect)
{
    if (effect == 128)
        dissolveEffect(8, 4);                /* dissolveEffectSelector: DOS */
    else if (effect == 134)
        dissolveEffect(1, 1);
    else if (effect == 135)
        dissolveEffect(1, virtscr[kMainVirtScreen].h);
}

/* fadeIn: the palette first, then the effect */
void fadeIn(int effect)
{
    updatePalette();
    checkScreenEffect(effect, "fadeIn");
    plat_fadeIn(effect);
    screenDissolve(effect);
    g.screenEffectFlag = 1;
}

/* fadeOut: v < 7 sets the camera's last position to the current one (the new room starts
 * "not scrolled": a message printed in its first frame shows at once when the camera lands
 * where it was, room 74 from 38); the effect runs only after a fadeIn (_screenEffectFlag) */
void fadeOut(int effect)
{
    int run = g.screenEffectFlag && effect != 0;
    g.camera.last_x = g.camera.cur_x;
    if (run)
        checkScreenEffect(effect, "fadeOut");
    plat_fadeOut(effect, run);                /* the black screen first */
    if (run)
        screenDissolve(effect);
    g.screenEffectFlag = 0;
}

/* scummLoop_handleEffects */
static void handleEffects(void)
{
    cyclePalette();                          /* v >= 4 */
    palManipulate();
    if (g.doEffect) {
        g.doEffect = 0;
        fadeIn(g.newEffect);
        clearClickedStatus();
    }
}

int scumm_findVirtScreen(int y)
{
    int i;
    if (g.forceBannerVirtScreen)
        return kBannerVirtScreen;
    for (i = 0; i < 3; i++)
        if (y >= virtscr[i].topline && y < virtscr[i].topline + virtscr[i].h)
            return i;
    return -1;
}

/* processKeyboard (input.cpp), what MI1 DOS meets with the original interface: '.' ends the
 * line being said (VAR_TALKSTOP_KEY is not a v4 variable: always on; v5 while it is not 0), ESC jumps to the
 * cutscene's override (when VAR_CUTSCENEEXIT_KEY is set), any other key goes to the scripts;
 * Return and Tab are the left and right clicks while the cursor is on. */
static void processKeyboard(int key)
{
    if (VAR(VAR_PAUSE_KEY) != 0 && key == VAR(VAR_PAUSE_KEY)) {
        /* the original GUI: the cursor off, the banner until a key, the cursor back */
        const int oldCursorState = g.cursor.state;
        g.cursor.state = 0;
        plat_showMouse(0);
        text_pauseBanner();
        g.cursor.state = oldCursorState;
        return;
    }
    /* talkstopKeyEnabled: v5 VAR_TALKSTOP_KEY (0 turns '.' into a key for the scripts) */
    if (key == '.' && (g.game->version <= 4 || VAR(VAR_TALKSTOP_KEY) != 0)) {
        g.talkDelay = 0;
        if (sound_talkieOn())                /* a voice: stopTalk */
            stopTalk();
    } else if (key == 27 && VAR(VAR_CUTSCENEEXIT_KEY) != 0) {
        abortCutscene();
        mouseAndKeyboardStat = VAR(VAR_CUTSCENEEXIT_KEY);
    } else {
        mouseAndKeyboardStat = key;
    }
    if (mouseAndKeyboardStat == 13 && g.cursor.state > 0)
        mouseAndKeyboardStat = MBS_LEFT_CLICK;
    else if (mouseAndKeyboardStat == 9 && g.cursor.state > 0)
        mouseAndKeyboardStat = MBS_RIGHT_CLICK;
}

static void processInput(void)
{
    int lastKeyHit = keyPressed;
    keyPressed = 0;

    if (mouse.x < 0) mouse.x = 0;
    if (mouse.x > g.screenWidth - 1) mouse.x = g.screenWidth - 1;
    if (mouse.y < 0) mouse.y = 0;
    if (mouse.y > g.screenHeight - 1) mouse.y = g.screenHeight - 1;

    virtualMouse.x = mouse.x + g.mainXStart;
    virtualMouse.y = mouse.y - virtscr[kMainVirtScreen].topline;
    if (virtualMouse.y < 0)
        virtualMouse.y = -1;
    if (virtualMouse.y >= virtscr[kMainVirtScreen].h)
        virtualMouse.y = -1;

    mouseAndKeyboardStat = 0;
    if ((leftBtnPressed & msClicked) && (rightBtnPressed & msClicked)) {
        mouseAndKeyboardStat = 0;            /* both buttons: ESC, as the original (v4+) */
        lastKeyHit = 27;
    } else if (leftBtnPressed & msClicked)
        mouseAndKeyboardStat = MBS_LEFT_CLICK;
    else if (rightBtnPressed & msClicked)
        mouseAndKeyboardStat = MBS_RIGHT_CLICK;

    leftBtnPressed &= ~msClicked;
    rightBtnPressed &= ~msClicked;
    if (lastKeyHit)
        processKeyboard(lastKeyHit);
}

static void runInputScript(int clickArea, int val, int mode)
{
    int32_t args[NUM_SCRIPT_LOCAL];
    int verbScript = VAR(VAR_VERB_SCRIPT);
    memset(args, 0, sizeof(args));
    args[0] = clickArea;
    args[1] = val;
    args[2] = mode;
    if (verbScript)
        runScript(verbScript, 0, 0, args);
}

int findVerbAtPos(int x, int y)
{
    int i = NUM_VERBS - 1;
    for (; i > 0; i--) {
        const VerbSlot *vs = &g.verbs[i];
        if (vs->curmode != 1 || !vs->verbid || vs->saveid || y < vs->y || y >= vs->bottom)
            continue;
        if (vs->center) {
            if (x < -(vs->right - 2 * vs->x) || x >= vs->right)
                continue;
        } else {
            if (x < vs->x || x >= vs->right)
                continue;
        }
        return i;
    }
    return 0;
}

static void checkExecVerbs(void)
{
    int i, zone;
    if (g.userPut <= 0 || mouseAndKeyboardStat == 0)
        return;
    if (mouseAndKeyboardStat < MBS_MAX_KEY) {
        for (i = 1; i < NUM_VERBS; i++) {
            VerbSlot *vs = &g.verbs[i];
            if (vs->verbid && vs->saveid == 0 && vs->curmode == 1 && mouseAndKeyboardStat == vs->key) {
                runInputScript(kVerbClickArea, vs->verbid, 1);
                return;
            }
        }
        runInputScript(kKeyClickArea, mouseAndKeyboardStat, 1);
    } else if (mouseAndKeyboardStat & MBS_MOUSE_MASK) {
        const int code = (mouseAndKeyboardStat & MBS_LEFT_CLICK) ? 1 : 2;
        if (g.game->id == GID_SAMNMAX) {
            /* "simplified for SAMNMAX": every click is the scene's (bug #13761, the names
             * shot during the credits) */
            runInputScript(kSceneClickArea, 0, code);
            return;
        }
        zone = scumm_findVirtScreen(mouse.y);
        if (zone < 0)
            return;
        i = findVerbAtPos(mouse.x, mouse.y);
        if (i != 0)
            runInputScript(kVerbClickArea, g.verbs[i].verbid, code);
        else
            runInputScript(zone == kMainVirtScreen ? kSceneClickArea : kVerbClickArea, 0, code);
    }
}

static void resetScummVars(void)
{
    VAR(VAR_SOUNDCARD) = g.soundcard;        /* setSoundCardVarToCurrentConfig */
    VAR(VAR_VIDEOMODE) = 19;                 /* VGA */
    VAR(VAR_HEAPSPACE) = 1400;
    VAR(VAR_FIXEDDISK) = 1;
    if (g.game->version >= 5)
        VAR(VAR_INPUTMODE) = 3;              /* the mouse */
    VAR(VAR_DEBUGMODE) = g.debugMode;
    if (g.game->version >= 5)
        VAR(VAR_FADE_DELAY) = 3;
    VAR(VAR_CHARINC) = 4;
    VAR(VAR_TALK_ACTOR) = 0;                 /* setTalkingActor(0) */
    if (g.game->version == 6) {
        VAR(VAR_V6_EMSSPACE) = 10000;
        VAR(VAR_VOICE_MODE) = g.voiceMode;   /* syncSoundSettings */
        VAR(VAR_ROOM_WIDTH) = g.screenWidth;
        VAR(VAR_ROOM_HEIGHT) = g.screenHeight;
    } else {                                 /* ScummEngine_v5::resetScummVars */
        VAR(VAR_V5_TALK_STRING_Y) = -0x50;
        VAR(VAR_CURRENT_LIGHTS) = 1 | 2 | 8; /* actor base palette | room lights on | actor colours */
    }
}

void scumm_init(const GameImage *img)
{
    int i, trace = g.trace, soundcard = g.soundcard, debugMode = g.debugMode, bootParam = g.bootParam;
    int voiceMode = g.voiceMode;
    int copyProtection = g.copyProtection, noBoot = g.noBoot;
    uint32_t seed = g.randSeed;
    memset(&g, 0, sizeof(g));
    g.copyProtection = copyProtection;
    g.noBoot = noBoot;
    g.trace = trace;
    g.soundcard = soundcard;
    g.debugMode = debugMode;
    g.bootParam = bootParam;
    g.voiceMode = voiceMode;
    g.randSeed = seed ? seed : 1;            /* RandomSource::setSeed: 0 becomes 1 */
    g.img = img;
    g.game = img->game;
    g.numGlobalObjects = img->numGlobalObjects;
    g.numActors = g.game->id == GID_SAMNMAX ? 30 : 13;   /* scumm.cpp: _numActors */
    g.screenWidth = 320;
    g.screenHeight = 200;
    resetCursors();                          /* ScummEngine_v5's constructor */
    g.currentScript = 0xFF;
    resetNewNames();
    gfx_reset();

    /* the global object table (readGlobalObjects: v4 3 bytes of class then owner/state per
     * object; v5 the owner/state bytes, then the LE32 classes) */
    for (i = 0; i < g.numGlobalObjects; i++) {
        const uint8_t *c = img->objClass + 4 * i;
        uint8_t os = img->objOwnerState[i * img->objStride];
        g.classData[i] = c[0] | (c[1] << 8) | ((uint32_t)c[2] << 16) |
                         (img->objClassBytes == 4 ? (uint32_t)c[3] << 24 : 0);
        g.objectOwnerTable[i] = os & OF_OWNER_MASK;
        g.objectStateTable[i] = os >> OF_STATE_SHL;
    }

    /* the resource heap; v6: the cache of the game's blocks (a disc's game: P3), the charsets
     * loaded and pinned for good (ScummVM loads them on demand; they are 20 KB, and the
     * text's pointers may then live as long as they like), the global arrays (AARY) */
    g.resCache = g.game->version >= 6;
    heap_reset();
    if (g.resCache)
        for (i = 0; i < NUM_CHARSETS; i++)
            if (res_exists(RT_CHARSET, i) && res_get(RT_CHARSET, i))
                heap_pin(RT_CHARSET, i);
    if (g.game->version >= 6)
        v6_readArrayFromIndexFile();

    /* ScummEngine::init: without the copy protection, Indy4 boots with -7873 (its boot script
     * skips the protection then); MI1's skip is in o_startScript.  The port keeps the
     * protection (g.copyProtection = 1); the oracle runs skip it, as ScummVM's default. */
    if (!g.copyProtection && g.game->id == GID_INDY4 && g.bootParam == 0)
        g.bootParam = -7873;

    /* resetScumm */
    for (i = 0; i < 256; i++)
        g.roomPalette[i] = (uint8_t)i;
    g.roomPaletteGen++;
    for (i = 0; i < NUM_ACTORS; i++) {           /* after readIndexFile: clears classData[i] */
        g.actors[i].number = (uint8_t)i;
        actor_init(&g.actors[i], -1);
    }
    for (i = 0; i < NUM_VERBS; i++) {
        g.verbs[i].color = 2;
        g.verbs[i].charset = 1;
        g.verbs[i].right = (int16_t)(g.screenWidth - 1);
        g.verbs[i].oldLeft = -1;
    }
    g.camera.leftTrigger = 10;
    g.camera.rightTrigger = 30;
    g.camera.mode = 0;
    mouse.x = 104;
    mouse.y = 56;
    leftBtnPressed = rightBtnPressed = mouseAndKeyboardStat = 0;
    g.newEffect = 129;
    g.fullRedraw = 1;
    scumm_initScreens(16, 144);
    g.palManipCounter = 0;
    resetPalette();                          /* resetPalette(true): the roomPalette is the identity */
    g.cursor.animate = 1;

    text_init();                             /* the string slots' defaults */
    sound_init();                            /* setupMusic: the player exists before the boot */
    resetScummVars();

    /* runBootscript: script 1 with boot parameter 0 (none when a save is loaded instead: go()) */
    if (!g.noBoot) {
        int32_t args[NUM_SCRIPT_LOCAL];
        memset(args, 0, sizeof(args));
        args[0] = g.bootParam;
        runScript(1, 0, 0, args);
    }
}

/* scummLoop, the v4 path. */
void scummLoop(int delta)
{
    PROF(0);
    VAR(VAR_TIMER) = delta;
    VAR(VAR_TIMER_TOTAL) += delta;
    VAR(VAR_TMR_1) += delta;
    VAR(VAR_TMR_2) += delta;
    VAR(VAR_TMR_3) += delta;

    if (delta > 15)
        delta = 15;
    decreaseScriptDelay(delta);

    g.talkDelay -= delta;
    if (g.talkDelay < 0)
        g.talkDelay = 0;

    PROF(1);
    processInput();

    /* scummLoop_updateScummVars */
    VAR(VAR_CAMERA_POS_X) = g.camera.cur_x;
    VAR(VAR_HAVE_MSG) = g.haveMsg;
    VAR(VAR_VIRT_MOUSE_X) = virtualMouse.x;
    VAR(VAR_VIRT_MOUSE_Y) = virtualMouse.y;
    VAR(VAR_MOUSE_X) = mouse.x;
    VAR(VAR_MOUSE_Y) = mouse.y;
    VAR(VAR_DEBUGMODE) = g.debugMode;

    sound_updateMusicTimer();

    /* scummLoop_handleSaveLoad (load_game:), then a load's _completeScreenRedraw.  v6
     * (ScummEngine_v6 and the base's v6 parts): the pre-save/load script before, the post one
     * after ("for SAMNMAX, to properly save the cursor ... to restore the cursor"); a game loaded
     * before the first round runs the post one here (_loadFromLauncher). */
    if (g.loadFromLauncher && g.game->version == 6 && g.currentRoom) {
        g.loadFromLauncher = 0;
        runScript(VAR(VAR_POST_SAVELOAD_SCRIPT), 0, 0, 0);
    }
    if (g.saveLoadFlag) {
        const int flag = g.saveLoadFlag;
        int ok;
        if (g.game->version == 6 && g.currentRoom)
            runScript(VAR(VAR_PRE_SAVELOAD_SCRIPT), 0, 0, 0);
        if (g.saveTemporaryState) {
            /* the temporary state, in memory (ScummVM's slot 99 file); VAR_GAME_LOADED says how
             * it went (GAME_PROPER_SAVE 201, GAME_PROPER_LOAD 203: Indy4's script 119) */
            static uint32_t tempLen;
            uint8_t *packed;
            uint32_t packedMax;
            if (flag == 1) {
                /* the platform's buffer (the CD title: 80 KB of the cache, cut to the state's
                 * size after); when it has no room for that, the state measured (a pass more)
                 * and a buffer of its size (session 12: Sam & Max's map, PLAY10) */
                plat_tempStateBuffers(&packed, &packedMax, 0);
                tempLen = packed ? scumm_save(packed, packedMax) : 0;
                if (!tempLen) {
                    const uint32_t need = scumm_saveSize();
                    plat_tempStateBuffers(&packed, &packedMax, need);
                    tempLen = packed && need ? scumm_save(packed, packedMax) : 0;
                }
                ok = tempLen != 0;
                heap_scratchShrink(1, tempLen);  /* the CD title's block: only what it holds */
                if (!ok)
                    plat_error("the temporary state does not fit");
                VAR(VAR_GAME_LOADED) = 201;
            } else {
                plat_tempStateBuffers(&packed, &packedMax, tempLen);
                ok = tempLen && packed && scumm_load(packed, tempLen);
                if (!ok)
                    plat_error("no temporary state to load");
                plat_tempStateDone();            /* the platform's buffer may go */
                VAR(VAR_GAME_LOADED) = 203;
            }
            if (g.trace)
                plat_trace("SAVELOAD");
        } else {
            ok = plat_saveLoad(flag);
        }
        g.saveTemporaryState = 0;
        if (g.game->version == 6 && g.currentRoom)
            runScript(VAR(VAR_POST_SAVELOAD_SCRIPT), 0, 0, 0);
        if (ok && flag != 1) {
            clearClickedStatus();
            if (g.completeScreenRedraw)      /* ScummEngine_v5: the text mask is clear */
                redrawVerbs();
        }
        g.saveLoadFlag = 0;
    }
    if (g.completeScreenRedraw) {
        handleMouseOver();
        g.completeScreenRedraw = 0;
        g.fullRedraw = 1;
    }

    PROF(2);
    runAllScripts();
    PROF(3);
    checkExecVerbs();
    checkAndRunSentenceScript();

    if (g.quit)                              /* shouldQuit(): o5_systemOps' quitGame */
        return;

    if (g.currentRoom != 0) {
        PROF(4);
        walkActors();
        moveCamera();
        PROF(5);
        updateObjectStates();
        PROF(6);
        displayDialog();
        /* scummLoop_handleDrawing -> redrawBGAreas: a scroll takes the text away */
        if (g.camera.cur_x != g.camera.last_x && text_hasMask())
            stopTalk();
        PROF(7);
        gfx_handleDrawing();
        PROF(8);
        gfx_handleActors();                  /* scummLoop_handleActors */
        g.fullRedraw = 0;
        handleEffects();
        handleMouseOver();                   /* oldEgo != VAR_EGO: unused before v7 */
        updatePalette();
        drawDirtyScreenParts();
        PROF(9);
        playActorSounds();
    } else {
        displayDialog();                     /* v > 3 */
        drawDirtyScreenParts();
    }
    PROF(10);
    sound_process();                         /* scummLoop_handleSound */
    g.camera.last_x = g.camera.cur_x;
    animateCursor();
    plat_showMouse(g.cursor.state > 0);
    PROF(11);
}

/* --- save and load: _screenB / _screenH (initScreens' arguments) ---------------------------- */
static int loadedB, loadedH;

/* a ScummVM save's _screenB and _screenH (csrc/pc/svm_import.c) */
void loop_import(int b, int h)
{
    loadedB = b;
    loadedH = h;
}

void loop_saveLoad(Ser *s)
{
    int b = virtscr[kMainVirtScreen].topline, h = b + virtscr[kMainVirtScreen].h;
    SER(s, b);
    SER(s, h);
    SER(s, mouse.x);                         /* not restored by ScummVM's original GUI; the */
    SER(s, mouse.y);                         /* platform puts its cursor there, or moves it */
    if (s->loading) {
        loadedB = b;
        loadedH = h;
    }
}

void loop_afterLoad(void)
{
    scumm_initScreens(loadedB, loadedH);
}

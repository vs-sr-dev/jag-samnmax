# Sam & Max's special cases in ScummVM, and what the port does with them

Session 2, 2026-11-28. Source: ScummVM's source (master f0e3f05), `engines/scumm`, every line
with `GID_SAMNMAX` outside `he/`: **65 occurrences in 20 files**. The enhancement flags are in
`engines/enhancements.h`:

| bit | name | value |
|---|---|---|
| 0 | `kEnhGameBreakingBugFixes` | 1 |
| 1 | `kEnhMinorBugFixes` | 2 |
| 2 | `kEnhTextLocFixes` | 4 |
| 3 | `kEnhVisualChanges` | 8 |
| 4 | `kEnhAudioChanges` | 16 |
| 5 | `kEnhTimingChanges` | 32 |
| 6 | `kEnhSubFmtCntChanges` | 64 |
| 7 | `kEnhRestoredContent` | 128 |
| 8 | `kEnhUIUX` | 256 |

**Rule (the user's decision D):** only the fixes that unblock the game are kept, the rest as in
the original. So **the oracle runs with `enhancements=1`** (only `kEnhGameBreakingBugFixes`), not
with `0` as FOA does. ScummVM's dialog too treats it as "always on" (`dialogs.cpp:1092`).

## 1. Engine behaviour for Sam & Max (no flag): transcribed

They are the way the original interpreter behaves in this game; ScummVM always applies them.

| where | what |
|---|---|
| `scumm.cpp:1821` | **30 actors** (`_numActors`) |
| `vars.cpp:206` | `VAR_V6_SOUNDMODE = 9`, `VAR_CHARSET_MASK = 123` |
| `actor.cpp:458` | `setupActorScale`: with the box `kBoxIgnoreScale` (0x20) the scale stays the scripts' one (Mystery Vortex) |
| `actor.cpp:2350` | **stable actor sort**: at equal y the actor's number counts |
| `object.cpp:720` | **objects drawn in forward order** (1 → n), not reverse |
| `object.cpp:830` | objects with the `IgnoreBoxes` class: `dbDrawMaskOnAll` (inventory, dialogue icons) |
| `room.cpp:87` | `processSound()` between the exit script and the entry script (bug #1132, the convention music: iMUSE's state must be up to date) |
| `room.cpp:233` | `startScene` with an arrival object: the camera jumps to the actor |
| `verbs.cpp:667` | the click always goes to `runInputScript(kSceneClickArea, 0, code)`: no verb areas |
| `sound.cpp:665` | a new sound effect stops the one on the same channel (`777777 + _queuedSfxChannel`) |
| `string.cpp:144` | the channel of the voice escape is `VAR(VAR_V6_SOUNDMODE)`; channel 2 does not play (the game's "cache": empty messages) |
| `palette.cpp:991` | `setShadowPalette`: the shadow table goes back to identity before the computation |
| `palette.cpp:1693` | `updatePalette`: ScummVM's noir mode (`readVar(0x8000)`) — see §3 |
| `imuse/imuse.cpp:52` | `_newSystem` |
| `imuse/imuse.cpp:351` | `musicVolumeReduction` (CD version): the music is lowered while someone speaks |
| `imuse/imuse.cpp:867, 882` | `doCommand` 17 and 18: `ImSetTrigger`/`ImClearTrigger`, `ImCheckTrigger` |
| `imuse/imuse.cpp:935, 945` | `getParam`: beat and measure; the jump (cmd 1) |
| `imuse/imuse.cpp:688` | piece 82 started while 81 plays: 81's trigger is removed (a ScummVM fix, but without a flag: kept so as to stay equal to the oracle) |
| `scumm.cpp:2639-2686` | iMUSE: no GS, `PROP_SCUMM_OPL3`, `sysexHandler_SamNMax` |
| `script_v6.cpp:1048` | `setCursorImg(0, 93)` ignored (broken ScummVM saves): harmless, kept |

`PROP_SCUMM_OPL3`: our OPL2 is two-operator like `FM2.MSD`; the oracle build has to be forced to
the OPL2 to compare register by register (feasibility §6).

## 2. Fixes that unblock the game: kept

| where | flag | what |
|---|---|---|
| `script_v6.cpp:827` | `kEnhGameBreakingBugFixes` | script 101, `ROOM_VAL(97) == 1`, jump of 1 → -18: a jump missing from the script makes the game hang (it happens in the original too) |

It is the game's only `kEnhGameBreakingBugFixes`. The engine's others (`script_v6.cpp:412` FT,
`:2442` COMI, ...) belong to other games.

## 3. The noir mode: the original branch

With `kEnhMinorBugFixes` off ScummVM imitates the original (`VAR(77)` and
`applyGrayscaleToPaletteRange`); with it on, it uses its own method (`readVar(0x8000)`,
`setDirtyColors`). The port follows **the original branch**:
- `palette.cpp:427` (`setPaletteFromPtr`: `VAR(77) = 0`);
- `palette.cpp:1192, 1400, 1467` (grey on the colours touched if `VAR(77) == 1`);
- `script_v6.cpp:1896` (`setPalette` of script 64: `setCurrentPalette`);
- `script_v6.cpp:2956` (`kernelSetFunctions` 114, the branch without the enhancement).

`palette.cpp:1693` (`noirMode` from `readVar(0x8000)` in `updatePalette`) is to be reread at
transcription time: it must be understood whether variable 0x8000 stays at zero in the original
branch.

## 4. Enhancements: not kept (the game as the original)

| where | flag | what |
|---|---|---|
| `scumm.cpp:1850` | `kEnhUIUX` | `_bootParam = -1`: skips the fake loading of the sounds at startup (bitvar230). **To be looked at for the cache**: the preloading fills the heap at startup |
| `script.cpp:731`, `script_v6.cpp:1218`, `string.cpp:86, 293` | `kEnhTimingChanges` | the introduction's timing (script 65): **the Italian version runs too fast** in some places, in the original; left as it is |
| `script_v6.cpp:892` | `kEnhRestoredContent` | room 59, Wally's and Rex's buttons |
| `script_v6.cpp:2577` | `kEnhRestoredContent` | room 11, a line of the clerk's |
| `script_v6.cpp:3466` | `kEnhMinorBugFixes` | room 35 (World of Fish): the doubled fishing line |
| `script_v6.cpp:3476` | `kEnhMinorBugFixes` | room 47: pieces of Bruno stay on the screen |
| `actor.cpp:1738` | `kEnhMinorBugFixes` | room 16: the tank's transparency one pixel to the left |
| `string.cpp:1678` | `kEnhMinorBugFixes` | room 52: lines attributed to Max (French/German) |
| `string.cpp:1710` | `kEnhMinorBugFixes` | room 56, German only |

## 5. Outside the port

- Mac and FM-Towns: `macgui/*`, `imuse/drivers/macintosh.cpp`, `scumm.cpp:1397-1469` (the Mac
  executables' names).
- Detection and help: `detection*.h`, `help.cpp`, `scumm.cpp:1290` (the file names).
- `scumm.cpp:383`: ScummVM's EGA mode.
- `input.cpp:1204`: Ctrl-K, the free memory.
- `string.cpp:1451`: right-to-left text.
- `gfx_gui.cpp:2245, 4864`: ScummVM's GUI that imitates the original one (fade 134; the floppy's
  joystick string). **To be reread when the original menu is done** (decision P1 #4 of
  feasibility §5.2): there `showMainMenu` is ScummVM's reconstruction.

## 6. To remember

- The enhancements **without** `GID_SAMNMAX` (common v6 code: costumes, gfx, boxes) stay off with
  `enhancements=1`: nothing to do.
- FOA's and MI1's regression tests stay with `enhancements=0`, as their runs do.

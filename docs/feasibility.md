# Sam & Max Hit the Road on the Jaguar, from CD: feasibility study and plan of attack

Session 1, 2026-11-28 (night). **PC research only, no tests on hardware.**

**Conclusion: feasible, as a CD title "in the Jaguar CD manner" in the 2 MB of DRAM, with voices
and the Italian dub.**
- Space is no longer a problem: the `.jcd` will be ~250 MB.
- The real constraint is the DRAM. The budget of §3 leaves **~760 KB for the resource cache**.
  ScummVM runs this game with a 550 KB threshold.
- The largest piece of new work is the **resource cache**. FOA's engine reads everything in
  place from the cartridge, and from CD that cannot be done.
- Next, by weight: the v6 VM (a stack language, all new), streamed voices and sound effects,
  the original menu with saves.

Sources:
- The game's files (GOG, the game folder), measured with `tools/snm_survey.py`.
- The user's dump of the original Italian CD: the files and the independent study that comes
  with them.
- The FOA port (the FOA port's repository, jag-indianajonesfoa: `docs/feasibility.md`,
  `docs/todo.md`, `tools/memory_map.py`, `src/gpu_room.s`).
- The JaguarDocs knowledge base (the KB: `metodi/gamedrive_cd.md`, `hw/06`, the annotated CD
  BIOS).
- ScummVM's source (engines/scumm and audio/).
- A v6-against-v5 inventory made by an agent on ScummVM and on FOA's engine, with descumm -6
  over all 1 804 script blocks: summarised in §5.

Labels: **[MEASURED]** a fact measured here on the files; **[HARDWARE]** from the KB; **[CODE]**
read in ScummVM or in the port; **[ESTIMATE]**; **[HYPOTHESIS]**; **(GD only)** where we rely on
a GameDrive behaviour that a real Jaguar CD might not have.

---

## 1. The copy of the game

- **The GOG copy is the 1995 Italian CD, byte for byte.** `SAMNMAX.000`, `.001` and
  `MONSTER.SOU` have the same SHA-1 in the GOG copy and in the user's CD dump ("Versione
  CD1.0, 05-01-95"). ScummVM recognises it: MD5 of `SAMNMAX.000`
  `0f6f2e716ba896a44e5059bba1de7ca9` = `samnmax`, CD, `IT_ITA` (`scumm-md5.h:76`). [MEASURED]
- **Texts and voices are in Italian**: the 2.5 hours of `MONSTER.SOU` are the Italian dub
  (the dump's study, ch. 07 and 14). A single language, as in FOA.
- **The dump has what the GOG copy lacks**:
  - `SAMNMAX.EXE`, the original interpreter (LE under DOS/4GW);
  - the iMUSE drivers `FM2.MSD` (OPL2), `FM4.MSD` (OPL3), `GMIDI.MSD` and `ROLAND.MSD`;
  - the digital drivers `SB*.WSD` and the shell `SAMNMAX.RSC`.

  In DOSBox they serve as a **second oracle**, "as the original", where ScummVM reconstructs:
  AdLib timbres, menus, timings.
- **BYOA** like the previous ports: the build reads the user's copy and distributes nothing of
  the game (§9).

## 2. The data, measured

`python tools/snm_survey.py <game folder>`. [MEASURED] unless stated otherwise.

| | Sam & Max CD (IT, v6) | FOA floppy (v5), for comparison |
|---|---|---|
| containers | `.000` index (9 080 B) + `.001` data (13 789 910 B), XOR `0x69`, big headers | same |
| data | **13.15 MiB**: costumes **8.02**, rooms 3.95, sounds 0.98, scripts 0.18, fonts 0.02 | 9.23 MiB |
| rooms | 85 (95 entries in `DROO`), **all 200 high**: 42 at 320, 16 at 480, the widest **1 104** | 96, up to 1 280 × 200 |
| strip codecs | 14-18, 28, 38 and the v6 MAJMIN family 104-108, 124-128 (objects: also 1, 25, 27, 34-38, 48) | basic, MAJMIN 64-68 |
| z-planes | 0: 22 rooms, 1: 35, 2: 19, **3: 9** | up to 3 |
| object images | 950; **103 in BOMP** (rooms 1, 36, 68, 69, 79, 93) | no BOMP |
| costumes | **348, classic COST format** (no AKOS); median 20 KB, the largest **65 KB** | 240, 1.59 MB |
| MAXS | 400 vars, 512 bitvars, 189 local objects, **60 arrays**, 15 verbs, **70 flobjects**, 40 inventory, 122 scripts, 95 sounds, **349 costumes**, 1 100 global objects | 800 vars, 1 395 objects |
| music | 92 `MIDI` (`MDpg` + SMF format 2, **General MIDI only**) + 2 `SOU` with `ROL`/`ADL` | iMUSE with an `ADL ` per tune |
| voices | `MONSTER.SOU` 200 MB: **3 381 VOCs, all at 22 222 Hz, 8-bit unsigned, mono, uncompressed**, 2.50 h; median 47 KB (2.1 s), p99 251 KB, maximum 2.1 MB (96 s) | none |
| digital sound effects | **also in `MONSTER.SOU`**: 117 distinct recordings, 4.8 MB, median 16 KB; 2.7 MB without the longest (2.1 MB) | none |

Notes on the data:
- **The text→voice link** is an `FF 0A` escape repeated 4 times in the string, carrying the
  offset in `MONSTER.SOU` and the length of the `VCTL` (always 10). The dump's study counts
  4 741 of them, with 3 369 distinct offsets, all on a `VCTL`.
  - Voices (`talkActor`/`talkEgo`) and sound effects (`printDebug` with `sound()`) share no
    offset: 3 252 voices, 117 sound effects.
  - A `VCTL` is always `0F FF`: no lip-sync in the data.
- **An 18 998-byte hole in `MONSTER.SOU`** at 188 584 068 (16-bit big-endian PCM that nothing
  points to). Harmless: the voices are reached by offset.
- **The heaviest LFLFs are heavy because of the costumes they contain, not the room.** Number
  54 contains 23 of them for 870 KB, number 35 29 for 706 KB. The largest ROOM block is
  116 KB (103 KB of images).
  - Adding up the costumes that each room's scripts load gives an upper bound (they are not
    all resident together): median 160 KB, **maximum ~1.0 MB in room 54**, 832 KB in room 35
    [CODE, static count].
  - The real peak is measured with the oracle (§8, risk 1).
- **The game itself knows how much memory it needs.** The startup check (room 1, local
  script 5) judges the heap: < 500 KB "Unplayable", < 1 024 "Ugly", < 1 400 "Dicey". ScummVM
  fakes 1 400 for it (`vars.cpp:799`) and meanwhile works with a **550 KB** threshold: above
  it, it unloads the least used resources down to 400 KB (`scumm.cpp:1867-1875`,
  `resource.cpp:1159`) [CODE]. The original under DOS/4GW could keep more in memory to avoid
  CD reads.
  - So the game's "judgement" does not measure the working set: it says how much cache DOS
    wanted in order to read little from the CD.
  - The operational figure is ScummVM's: the game plays with 400-550 KB of resident resources.

## 3. The constraint: 2 MB of DRAM

A CD title lives entirely in DRAM:
- no cartridge banks: a CD title cannot write them (KB §1.6) [HARDWARE];
- the code arrives from the disc at `$4000` (KB §1.3) [HARDWARE].

FOA today uses 1.92 MB and leaves 80 KB (`build/layout.txt`), but it reads all its resources
from the cartridge. From that map, removing what v6 does not use and adding what the CD
requires:

| region | KB | where the number comes from |
|---|---|---|
| `$0000-$3FFF`: vectors, HAL, the GD's CD BIOS area (`$2400` Memory Track, `$2C00` TOC, `$3000` BIOS) | 16 | KB §1.3-1.4: must be left intact |
| 68000 stack | 16 | FOA 32 |
| 68000 + C code (only the v6 branch compiled) | 384 | FOA 64 + 256; the v6 VM is larger than ops_v5 [ESTIMATE] |
| C .bss (1 100 objects, 30 actors, iMUSE, tables) | 160 | FOA 144 |
| GPU queue, cel blocks, colour table | 26 | FOA |
| room buffer, 1 104 × 200 at 8 bits | 216 | FOA 250 (1 280 × 200) |
| z masks, 3 planes over the visible window | 33 | FOA |
| 320 × 200 composition buffer | 63 | FOA |
| text surface | 63 | FOA |
| two displayed screens | 125 | FOA |
| image cursor (up to 16 KB) and miscellany | 20 | ScummVM `setCursorFromImg` |
| audio: OPL ring and tables (9), **voice ring 64**, **sound-effect ring 32**, **CD transfer buffer 16** | 121 | KB §1.5: 64 KB ring tested on hardware |
| sampling profiler (development builds only) | 40 | FOA |
| **fixed total** | **~1 283** | |
| **resource cache (heap)** | **~765** | |

What disappears compared with FOA:
- the v4/v5 verb screen and text screen, because v6 has `setScreen(0,200)` and a single
  virtual screen (128 KB);
- BigPEmu's log (64 KB);
- the GUI's three screens and the 320 KB of save buffers, which **become temporary and are
  taken from the heap**: to save, reloadable resources are unloaded, and the CD brings them
  back afterwards.

Levers if the heap is not enough, in order of cost:
1. no profiler in the playing build: +40 KB;
2. a room buffer "in the ScummVM manner", 328 × 200 with the strips re-decoded by the GPU on
   scrolling: +150 KB, at the price of a GPU decode at every scroll;
3. a single displayed screen plus the composition buffer: +63 KB, with a risk of tearing.

**Margin: ~765 KB against ScummVM's 550, so ~1.4×.** For room 54 what counts is the measured
peak, not the sum of the costumes (§8).

The v6 arrays (`defineArray`, 45 `dimArray` in the scripts), the flobjects (70) and the
inventory live in the heap as non-unloadable dynamic resources, as in ScummVM.

## 4. The disc: layout of the `.jcd`

The format and the rules are the KB's (§1.1-1.5): raw 2 352-byte sectors, byte-swapped longs,
one track after the boot track, reads with markers.

| track | content | size |
|---|---|---|
| 1 (session 0) | silent audio, 2 s (needed: the GD wants a session 0) | 0.3 MB |
| 2 (boot) | `ATRI` × 16 + header + `$20` + address `$4000` + length + **the engine** (68000 + C blob + GPU/DSP kernels) | ~0.4 MB |
| 3 (data) | the converted index + **every resource preceded by its own marker** (16 longs, value = the resource's id: no false matches between neighbours), in LFLF order (room by room, as in the `.001`) | ~14 MB |
| 4 (voices and sound effects) | 3 381 recordings without VOC headers, raw 8-bit PCM, each from the start of a 16 KB block with its marker (the T-CD-12 scheme) | ~230 MB (~27 MB of padding) |
| 5 (last) | 67 zero frames (`--last zero`) | 0.2 MB |

- **The build makes the tables**:
  - resource → (M:S:F, length) for track 3;
  - `MONSTER.SOU` offset → (first block, samples) for track 4.

  The engine looks up the offset of the `FF 0A` escape in that table (3 369 voices, ~27 KB)
  and replaces `talkSound`.
- **The GD's imprecise start is absorbed by the markers** (`CD_initm`): first 512 bytes of
  zeros, then the data from the 512-byte block that contains the position [HARDWARE]. This also
  holds on a real drive, which has the same imprecision: Atari's games did it this way.
- **Contiguous rooms** (a room's resources close together on the disc) are only needed by a
  real Jaguar CD, with seeks of hundreds of ms. The GD seeks in 1.6 ms **(GD only)**.
- **Timings** [ESTIMATE from the KB, 352 KB/s]:
  - entering a room (ROOM up to 116 KB + scripts + costumes to load, typically 150-300 KB):
    **0.4-0.9 s**;
  - a costume loaded mid-scene (65 KB at most): 0.19 s;
  - a sound effect (median 16 KB): 50 ms before it is heard.

  These are 2x CD timings: the original's.
- **The development cycle**: a 250 MB `.jcd` over USB (~220 KB/s) takes ~19 minutes. So the
  development images:
  - **have no track 4**, or only the voices of the rooms under test;
  - are ~15 MB, ~70 s of upload.

  The complete image is copied with the SD card in the PC, onto the good card (KB §1: the
  Netac blocked CD titles).

## 5. The engine: what changes from FOA

The base is FOA's engine (`csrc/scumm`, `src/gpu_room.s`, `src/dsp_audio.s`), already designed
as a "mini ScummVM" with per-version branches (FOA's decision 3). The user's warning is
confirmed: **v6 departs from v5 more than v5 departs from v4.**

### 5.1 What is reused as it is [CODE]
- **The script core** (`script.c`): slots, nesting, freeze, cutscenes, sentences, local
  variables, `runAllScripts`, `runInputScript`.
- **The strip codecs**: every code used is already handled, on the PC (`gfx_ref.c`) and on
  the GPU (`jag_gfx.c`/`gpu_room.s`). No HE codecs.
- **z-planes, costume scaling, boxes, walking** (`boxes.c`, `actor.c`), palette cycles,
  `darkenPalette`, `palManipulate`.
- **iMUSE + AdLib driver + MIDI parser + OPL2 on the DSP**, identical to ScummVM register for
  register in FOA. `_newSystem` and the triggers are already transcribed (switched off).
- **The oracle chain**: `scumm_pc`, `oracle_scummvm.ps1`, ScummVM's debug build, the CRCs on
  COM8, `gpu_cel_check`/`gpu_strip_check`.

### 5.2 The new work, largest first [CODE] + [ESTIMATE]

| # | piece | weight | what it extends |
|---|---|---|---|
| 1 | **resource cache and CD loader**: ScummVM's manager in place of the in-place reads (load on demand, `lock`/in use, LRU unloading), copies for flobjects and inventory. **Every pointer that today stays valid forever** must be checked: strips and OBIMs read by the GPU, script IPs, MIDI tracks playing, cel `src`, fonts, verb images. Nothing the GPU may still read is freed: the queue must be empty past the fence | L | `res.c`, `image.c`, `world.c`, `sound.c`, `jag_gfx.c` |
| 2 | **the v6 VM**: 158 handlers in the table (`script_v6.cpp`), **~120 used by the game**; stack, 16-bit arrays (`defineArray` makes every non-string array int: to be copied), strings in arrays, `kernelSetFunctions` (superBlastObject, shadows, iMUSE, noir…), waits that re-execute. `ops_v5.c` is not reused: a new `ops_v6.c` and the table from `gen_opcodes.py` | L | `script.c`, `tools/gen_opcodes.py` |
| 3 | **voices and sound effects**: streaming from track 4, the speech queue and the sound-effect queue, the end of the line with the sample, two PCM channels on the DSP together with the OPL2 (§6) | L | `sound.c`, `text.c`, `dsp_audio.s`, new `cd.c` |
| 4 | **original menu and v6 saves**: the interpreter's menu (ScummVM `showMainMenu` in `gfx_gui.cpp`), the scripts before and after saving (vars 61/62), arrays and flobjects in the save | M-L | `saveload.c`, `text.c` |
| 5 | **BOMP and blast objects** (`bomp.cpp`, `enqueueObject`/`drawBlastObjects`): decoding, scaling, shadow, redraw and restore every frame. The inventory is made this way | M | new, next to `gfx.c`; on the GPU |
| 6 | **image cursors**: BOMP and IM01 strips, transparency (94 uses), hotspot; objects taken from rooms 93 (the verb cursors) and 94 (92 inventory icons) while another room is current | M | `cursor.c` |
| 7 | **v6 data reader and the `.jcd` tool**: 38-byte MAXS, `AARY`, `PALS` instead of `CLUT`, v6 `CDHD`, COST + 8, `SOUN`/`MIDI`; the tracks and tables of §4 | S-M | `game2jag.py`, `v5jag.py` → `v6jag.py`, the KB's `mk_jcd.py` (copied) |
| 8 | **v6 costumes and actors**: formats `0x60`/`0x61` (cel redirection), the 8 sounds per costume, the shadow over the whole cel (bit `0x20`: an error in `costume.c` today), **30 actors**, stable sorting | S-M | `costume.c`, `actor.c`, `gpu_room.s` |
| 9 | **v6 palette**: `PALS`, 7-argument `setShadowPalette`, colour swapping and copying, `palManipulateInit` from `PALS`, the "noir" mode | S | `palette.c` |
| 10 | **Sam & Max's iMUSE and input**: `_newSystem` switched on, `sysexHandler_SamNMax`, the `doCommand` branches, lowering the music volume during speech, the `MIDI` tag; input is simpler than FOA's (everything goes to the verb script) | S | `imuse.c`, `sound.c`, `loop.c` |

### 5.3 Traps already seen in the code [CODE]
- **The port's constants are below what Sam & Max needs**: `NUM_COSTUMES` 256 → 349,
  `NUM_ACTORS` 13 → 30, `NUM_FLOBJECTS` 16 → 70, `NUM_STRINGS` 50 → 60, VM stack 150 → 256.
- **The variables are compile-time constants**, while v6 has its own layout
  (`ScummEngine_v6::setupScummVars`).
  - **Var 9 is `VAR_V6_SOUNDMODE`** (1 196 uses), and the port writes `VAR_CURRENT_LIGHTS`
    there and reads it in the costumes.
  - The variables must be resolved per version at run time, or per game at build time.
- `readVar` always handles the `0x2000` index; ScummVM only up to v5.
- The port's `beginOverride` does not clear `VAR_OVERRIDE`; ScummVM does from v5 up. To be
  checked in v6.
- **63 `GID_SAMNMAX` cases in ScummVM**, many behind the `kEnh*` flags. The oracle runs must
  fix the `enhancements` setting, and what to keep must be decided case by case: fixes of
  game-blocking bugs yes, "enhancements" no.
  - Notable: objects drawn in reverse order, stable sorting of the actors, `processSound`
    between exit and entry scripts, a new sound effect stopping the one on the same channel.

## 6. Who does what: 68000, GPU, DSP, Blitter

- **68000**: the interpreter, actors and costumes (cel preparation), iMUSE and the AdLib driver
  (as in FOA: ~25 % of the 68000 with full music), the resource cache, and **a single CD
  module** (`cd.c`).
  - It is the only one to call the CD BIOS, because almost every call interrupts the read in
    progress and waits for the GD with no ceiling [HARDWARE].
  - It does not block: resource reads are split into pieces (e.g. 32 KB), and between one
    piece and the next the audio rings are filled.
  - Only the main loop calls it, never an interrupt.
- **GPU**, in two roles in two banks:
  - **Bank 0: the GD's CD interrupt handler.** 176-292 bytes copied by `CD_init*`, vector at
    `$F03010`, saves r24-r27 on the r31 stack and clobbers r28-r30 [HARDWARE, annotated
    listing].
  - **Bank 1: FOA's kernels** (strips, masks, cels, glyphs, rectangles, + BOMP), which today
    run in bank 0.
  - **IMASK forces bank 0** [NETLIST + HARDWARE, `hw/06` §8, T-GPU-13 closed]. With the kernels
    moved to bank 1, the CD interrupt interrupts them without touching their registers: the
    scheme of FOA's OPL2 on the DSP.
  - **The GPU's RAM is the bottleneck**: FOA fills it (4 084 / 4 096 bytes), the CD handler
    with its variables and stack wants ~350 fixed bytes, and BOMP asks for space. **Loading
    the kernels per phase**, already FOA's risk 2, becomes mandatory here.
  - The cost of the CD on the GPU: 18.7 % while the GD is sending data [HARDWARE]. For the
    voices that is ~15 % of the time, so ~3 % on average.
- **DSP**: FOA's OPL2 + **a mixer of two 8-bit PCM channels** (voice, sound effect) + I2S
  output. The rate is to be chosen with a measurement (§8, decision B):
  - FOA outputs at 10 134 Hz (SCLK 40) because the full OPL2 cannot sustain more on the DSP
    [HARDWARE];
  - the voices are at 22 222 Hz;
  - **proposal: output at 21 867 Hz (SCLK 18, the one of T-CD-12), OPL2 synthesised at half
    rate and doubled, voices and sound effects resampled 22 222 → 21 867** (fixed step,
    linear interpolation);
  - a cheaper alternative: everything at ~11 kHz, with the voices filtered and decimated by
    half. Speech loses clarity.
- **Blitter**: copies and fills, always from the GPU's queue, as in FOA.
- **JERRY**: during reads the BIOS forces JINTCTRL to `$0101` [HARDWARE]. FOA's engine uses no
  JERRY interrupts (checked: no access to JINTCTRL or to the timers in `src/`), and the DSP's
  internal I2S coexists with the reads [HARDWARE, T-CD-12].

### The music
- **All the tunes are General MIDI**: the FM arrangement was done by the `FM2.MSD` driver at
  play time (the dump's study, ch. 08).
- ScummVM does the same with its GM → AdLib table (`g_gmInstruments`, already in the port's
  `adlib.c:660`) and sets `PROP_SCUMM_OPL3` for this game.
- Our OPL2 on the DSP is 2-operator, like `FM2.MSD`: faithful to the original "AdLib". To
  compare against ScummVM, the oracle build must force the OPL2.
- The original timbres of `FM2.MSD` can be extracted and compared with ScummVM's
  (decision C).

### The saves
- Two ways, both available to a CD title:
  - **Memory Track** (API at `$2400`, emulated by the GD in `MTRACK\<TITLE>\`): the way of a
    real Jaguar CD, never tried by a program of ours (an open question of the prompt);
  - **files on the SD card** through the GD BIOS, as FOA (`JMISAVE0.SAV`) **(GD only)**.
- A FOA save weighs ~22 KB compressed. Sam & Max's will be of the same order plus the arrays
  [ESTIMATE]: it fits in the real Memory Track (128 KB).
- **Proposal: first a Memory Track probe; if it works, that is the way.**

## 7. The real Jaguar CD (not the target, but it remains possible)

- **What ties us to the GD**: seeking with no head (voices and sound effects interleaved,
  costumes mid-scene), its CD BIOS at `$3000` in place of Atari's, no encryption of the boot
  track.
- **What remains Jaguar CD**: 2 MB, data from the disc at 2x, markers, the DSP for audio.
- On real hardware we would need:
  - the boot track's signature;
  - a comparison of Atari's `CD_read` (`ref/bios/`) with the GD's;
  - a layout and timings designed for real seeks (the contiguous rooms of §4 already go that
    way).

  It is outside the plan: "GD only" is marked where needed and no doors are closed.

## 8. Risks, in the order they would cost if discovered late

1. **The real working set in the heavy rooms (54, 35, 47, 25).** If the peak exceeds
   ~765 KB, the levers of §3 must be pulled or the cache revised.
   - It is closed **at once, on the PC**: ScummVM's debug build prints `_allocatedSize` and
     the loads every round, on runs that go through those rooms.
   - Then `scumm_pc` with a fixed heap of the Jaguar's size.
   - **Closed in session 2 (2026-11-28)**, with a recorded play-through by the user from the
     start to the end (`docs/todo.md`, "The working-set measurements"):
     - the resources really in use, plus the dynamic ones, never exceed **251 KB**
       (Highway Surfin');
     - the entry scripts, however, lock in memory all the room's costumes: with ScummVM's
       rigid locks this reaches 1 162 KB (World of Fish).

     So P3's cache treats the lock as a preference: it keeps those costumes while there is
     room and re-reads them from the CD under pressure.
2. **The resource cache in FOA's engine**: a forgotten pointer that survives an unload is a
   bug that shows only after hours of play.
   - Countermeasure on the PC: a "poisoned" heap that fills the freed memory at every unload,
     and a small heap to force unloads. The oracle runs must stay identical.
3. **The GPU's RAM**: bank 1, resident CD handler, per-phase kernels, BOMP. To be tried on
   hardware early: a kernel decoding strips **while** a CD read is running, with CRCs against
   the PC.
4. **The DSP**: OPL2 + two PCM channels at ~22 kHz without starving the I2S.
   - Measure with `dsp_check.py` (FOA's JRISC interpreter), then on hardware with the
     underrun counter (`SND_STARVE`).
5. **The 68000**: v6 VM + iMUSE + cache + the loader.
   - The minigames (Highway Surfin', Wak-A-Rat) and the crowded rooms (30 actors) must be
     measured as in FOA, room by room.
6. **The development cycle**: small images without voices (§4); writing the `.jcd` to the SD
   card over USB, and the contiguity of the file written by the GD (the KB's T-CD-09, open).
7. ScummVM's special cases (63) and the `kEnh*` "enhancements": to be read from the list, not
   discovered by playing.

## 9. Licences and data

As FOA, which has `COPYING`, `COPYING.LGPL` and `LICENSE`:
- an SPDX header in every file:
  - **MIT** for our own code;
  - **GPL-3.0-or-later** for the transcriptions from ScummVM;
  - **LGPL-2.1-or-later** for the OPL2 that follows Nuked OPL3;
- FOA's `LICENSE` refers to a `README.md` that FOA's repo does not have: here it must be
  written.
- **No game files in the repository.**
  - The build reads the machine's paths from `local.ini` (never versioned): `SNM_DIR` for the
    GOG copy; `SNM_CD` for the dump, read-only, only for `SAMNMAX.EXE` and the drivers as an
    oracle.
  - It writes the derived files (converted data, `.jcd`) to `build/` and `cart/`, excluded in
    `.gitignore` by folder before by extension: `TESTMIDI` and `TESTWAVE` have no extension,
    as the dump's study warns.
- The built `.jcd` files contain the game: **they are not published**.

## 10. Plan of attack

The PC first, then hardware, as FOA. Every step has a check.

**P0, on the PC (this session): done.** Data measured, v6 inventory, this document,
`tools/snm_survey.py`.

**P1, the base and the deciding measurement.**
1. The repository: FOA's engine copied here (FOA's repo is read-only), with its licences,
   `local.ini.example`, `.gitignore`, `README.md`. The v4/v5 branches stay: MI1 and FOA on the
   PC are the engine's regression tests (`sweep_cmp.py`, `foa_regress.py`).
2. **The working set** (risk 1): ScummVM's oracle build with the heap printout, runs from the
   start to rooms 54, 35, 47 and 25 (boot param or saves the user made in ScummVM).
3. The v6 reader (`v6jag.py`) and `scumm_pc` starting Sam & Max up to the first script.

**P2, the v6 VM on the PC**: `ops_v6.c`, the generated table, per-version variables; traces
against ScummVM (`enhancements` fixed) from boot through the intro, then the first playable
room (the office).

**P3, the cache on the PC**: fixed heap of ~765 KB, poisoned; a loader that simulates the CD
(the timings of §4); P2's runs must stay identical with the small heap.

**P4, the picture on the PC**: `PALS`, BOMP and blast, image cursors, `0x60`/`0x61` costumes,
shadows, noir. Pixel for pixel against ScummVM (`-Pixels`).

**P5, the audio on the PC**: Sam & Max's iMUSE (sysex, commands, volume during speech) against
the OPL stream of the oracle build forced to OPL2; voices and sound effects with their queues;
the model of the DSP mixer in `dsp_check.py`.

**H0, the port's first `.jcd`** (step 3 of the prompt), in parallel with P2 as soon as the
reader exists:
- a program that reads the converted index from track 3 and sends it on COM8 with its CRC;
- then **a room drawn by the GPU in bank 1 while a CD read is running** (risk 3);
- for the user: launch the `.jcd` from the menu, say what is seen (described each time), a
  photo.

**H1**: the interpreter on the Jaguar from CD, CRCs of the traces on COM8 against `scumm_pc`,
as FOA's M0-M2; the real cache with the real loader.

**H2**: streamed voices and the DSP mixer with the OPL2. For the user: listen to Sam's first
line.

**H3**: music, menu, saves (Memory Track probe first), then the game played with the pad, room
by room, with the log on COM8.

## 11. Decided (the user, session 1, 2026-11-28)

1. **A: the engine is copied here from FOA** and grows in this repository (for now).
2. **B: audio output at ~22 kHz**, if the DSP can take it. Note: in FOA the 10 134 Hz did not
   come from the cartridge but from the DSP's load (MI1's OPL2 starved the I2S at 11 kHz on
   hardware). So: OPL2 at half rate (SCLK 18 → 10 934 Hz of synthesis, doubled), voices and
   sound effects at 21 867 Hz. First measured with `dsp_check.py`, then on hardware with
   `SND_STARVE`.
3. **C: left to my choice.** We start with ScummVM's GM → AdLib timbres (`g_gmInstruments`,
   already in the port), because they give the register-for-register oracle for all of iMUSE.
   When the music is identical to ScummVM on the PC:
   - the timbre table of `FM2.MSD` is extracted from the user's CD;
   - it is compared with ScummVM's;
   - if it differs, it is offered for listening as a build option. It stays the default if it
     sounds closer to the 1995 game to the user.
4. **D: of ScummVM's enhancements (`kEnh*`), only the fixes of game-blocking bugs**; the rest
   as the original.
5. **E: Memory Track if it works.** It is evaluated as soon as there is a first playable room,
   trying to save at once; otherwise files on the SD card as FOA.

The questions as they were posed:

- **A. The engine**: copy it here from FOA and let it grow in this repository (proposal: FOA's
  repo is read-only by rule, and FOA's note foresaw this step "when Sam & Max arrives"), or a
  separate repository for the engine only, shared by the ports.
- **B. The audio**: output at ~22 kHz with the OPL2 at half rate (proposal: clean voices), or
  everything at ~11 kHz as FOA (simpler, more muffled voices). The DSP must be measured before
  deciding anyway.
- **C. The sound of the music**: ScummVM's GM → AdLib timbres (comparable with the oracle,
  the proposal to begin with), or at a later stage the original ones of `FM2.MSD` extracted
  from the user's CD (more faithful to the 1995 game, but without a register-for-register
  oracle, except `SAMNMAX.EXE` in DOSBox).
- **D. ScummVM's enhancements** (`kEnh*`): proposal, only the fixes of game-blocking bugs, the
  rest as the original.
- **E. The saves**: Memory Track (proposal, after a probe) or files on the SD card as FOA.

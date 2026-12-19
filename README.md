# jag-samnmax — Sam & Max Hit the Road on the Atari Jaguar

A port of **Sam & Max Hit the Road** (LucasArts, 1993), the CD "talkie" release, to the Atari
Jaguar as a **CD title**: a `.jcd` disc image that a RetroHQ GameDrive launches from its SD card.
The game runs in the Jaguar's 2 MB of DRAM with everything read from the disc as it is needed:
a SCUMM v6 interpreter for the 68000, a resource cache in DRAM, the rooms, costumes and blast
objects drawn by the GPU, the AdLib music (iMUSE) synthesised on the DSP, the voices and the
digital sound effects streamed from the disc and mixed by the DSP.  The interpreter is
ScummVM's SCUMM engine transcribed to C (and its picture code to the Jaguar's processors),
checked line by line and pixel by pixel against ScummVM itself.

It shares its engine with [jag-indianajonesfoa](https://github.com/vs-sr-dev/jag-indianajonesfoa)
and [jag-monkeyisland](https://github.com/vs-sr-dev/jag-monkeyisland) (working name JaguarMI,
hence the `JMI_` build switches): one interpreter, "a mini ScummVM", for SCUMM v4, v5 and v6.
Monkey Island 1 and Fate of Atlantis stay its regression tests on the PC.

**Bring your own adventure (BYOA)**: this repository holds no part of the game.  The build reads
your own copy of the game and puts it on the disc image it makes; that image is for your own
use and must not be shared.

## Status

**The whole game has been played through on a real Jaguar**, from the office to the end
credits (an Atari Jaguar with a RetroHQ GameDrive, December 2026): every room, the minigames,
the voices with subtitles, the music, the sound effects.  Saving and loading work (to the
GameDrive's SD card).  On the PC the same interpreter is identical to ScummVM over every recorded
run (trace, screens, palettes, cursor, the cache's behaviour); on the Jaguar, identical to the PC.

It is played, finished, and not yet polished.  What is missing or to optimise, plainly:

**Missing**
- **The original's save/load menu**: for now one save slot, PAUSE held + 1 saves, PAUSE held + 2
  loads.
- **Only the release checked**: the Italian CD-ROM (whose data files are byte-identical to the
  Italian GOG install).  Other languages of the CD release have the same format and should work,
  but have not been played.  The floppy release (no voices) is not supported.
- **The music is ScummVM's AdLib arrangement** of the General MIDI songs (the original's own
  FM driver, `FM2.MSD`, is not used): the few odd notes one hears are ScummVM's too.
- **The audio runs at ~10.9 kHz** (what the DSP affords beside the OPL2 synthesis); the voices
  are resampled from 22 kHz.

**To optimise / to investigate**
- **Slow scenes**: the Bigfoot party (room 53, ~2.7× its time budget: a flat profile of scripts,
  strips, costumes and music), the golf (room 25, 1.1-2.2×), John Muir's (room 44, ~1.3×),
  Highway Surfin' with its music.  Costumes are still drawn by the 68000; moving `paintCel` to
  the GPU is the next big step.
- **The temporary state** (the map with a new place, the screensaver, some cutaways): ~3.5 s to
  load back, ~4.5 s to save (with the room change).  Room entries take 1-3 s.
- **A CD read seen stuck ~30 s inside the GameDrive** once in a whole play-through; the reads now
  give up after 5 s and retry.  Why the GameDrive stalls is not known.

The development log, what each session found and how it was checked:
[docs/todo.md](docs/todo.md); the feasibility study (the data, the memory, the decisions):
[docs/feasibility.md](docs/feasibility.md); what ScummVM does for Sam & Max that the port had to
follow: [docs/scummvm_samnmax.md](docs/scummvm_samnmax.md).

## What you need

- **The game**: Sam & Max Hit the Road, CD release (DOS): `SAMNMAX.000`, `SAMNMAX.001` and
  `MONSTER.SOU` (the voices and sound effects), from the CD-ROM or an installed copy (GOG,
  Steam).  Read only: the build never writes into the game's folder.
- **A Jaguar and a RetroHQ GameDrive** that launches `.jcd` CD images from its SD card.  The ROM
  calls the GameDrive's BIOS for the CD reads, the saves (to the SD card) and the log (over its
  USB port, a COM port on the PC).  It does not run on a Jaguar CD unit or in an emulator.
  The full image is ~115 MB (the voices are ~98 MB of it).
- **Tools**: RMAC (the Jaguar assembler) and the Jaguar SDK's include files; a 68000 GCC (the
  build runs `m68k-elf-gcc` from a marsdev toolchain in a Docker image named `marsdev-32x`, see
  `csrc/build_jag.sh`); Python 3 with Pillow, numpy, scipy, pyserial and pyusb; for the PC checks,
  MSYS2's gcc.
- Copy `local.ini.example` to `local.ini` and set the paths of your machine (`RMAC`, `JAGINC`
  and `SNM_DIR` are enough for the image).

## Build and run

```
set JMI_PLAY=1
set JMI_VOICES=all
build.bat C:\path\to\the\game          the image: build\jaguarmi.jcd
```

`build.bat` decrypts the game's index and data file, lays out the data track (`tools/snm_cd.py`:
every resource the engine loads as one extent of the disc, the flobjects and the objects'
code packed for the cache), converts the voices and effects of `MONSTER.SOU` once
(`tools/snm_voices.py`, into `build/snm/voices`), builds the interpreter and the boot image and
writes the `.jcd` (`tools/cd_build.py`).  Copy `build\jaguarmi.jcd` to the GameDrive's SD card
(any name ending in `.jcd`) and launch it from the GameDrive's menu.  With `SNM_DIR` in
`local.ini`, `build.bat` alone.  `python tools\jaggd.py listen` shows the ROM's log.

Build switches (environment variables, see `tools/memory_map.py`): `JMI_PLAY=1` the game played
with the pad (otherwise a check build that replays recorded input and logs CRCs over COM8);
`JMI_VOICES` `all`, `none` (the default: a 16 MB image with subtitles only) or a list of voice
entries; `JMI_INPUT`, `JMI_TRACE`, `JMI_CHECKS`, `JMI_LOADSAVE` / `JMI_LOADAT` (a save on the disc,
loaded at a round), `JMI_TIMEREP`, `JMI_PCPROF` / `JMI_PPROOM` (the sampling profiler).  A PLAY
build writes every input to COM8, so that a play that stops can be replayed on the PC
(`tools/play_inputs.py`).

## Playing with the pad

Sam & Max is played with the mouse alone; the pad is the mouse.

| pad | in the game |
|---|---|
| D-pad | the cursor |
| A | left button |
| B | right button (cycles the cursor's verbs: walk, look, pick up, talk, use) |
| C | ends the line being said (`.`) |
| OPTION | skips a cutscene (ESC) |
| keypad 1 | `q`: leaves Highway Surfin' |
| PAUSE | the game's pause |
| PAUSE held + 1 / 2 | save / load (one slot, until the original's menu is in) |
| PAUSE held + 3 | the scripts' state to the log (for a play that seems stuck) |
| `*` + `#` | back to the GameDrive's menu |

## How it is checked

`build/pc/scumm_pc` (`sh tools/build_pc.sh`) is the same interpreter on the PC with ScummVM's
own renderer transcribed (`csrc/ref/`) and the GameDrive simulated (`--cd`, `csrc/pc/cd_sim.c`,
the cache over poisoned memory).  `tools/oracle_scummvm.ps1` runs ScummVM itself (an oracle
build: ScummVM with `tools/scummvm_oracle.patch` and `tools/scummvm_snm.patch`, which print the
trace, the resource heap and the music, with fixed seeds and rounds instead of real time) on
recorded input and on ScummVM saves (`csrc/pc/svm_import.c` reads them);
`tools/trace_cmp.py`, `tools/screen_cmp.py` and `tools/imuse_cmp.py` compare it with `scumm_pc`,
and `tools/snm_regress.sh` replays every recorded run.  On the Jaguar, the check builds log CRCs
of the trace and of every buffer over COM8 (`tools/trace_crc.py`, `tools/pal_crc.py`), compared
with `scumm_pc`'s.  The GPU's code runs in a JRISC simulator against ScummVM's decoders
(`tools/gpu_strip_check.py`, `tools/gpu_cel_check.py`), the DSP's OPL2 against its C model
(`tools/opl2/dsp_check.py`, at every build), the voice mixer against `tools/voice_check.c`.

## Licences

- **GPL-3.0-or-later** ([COPYING](COPYING)): what is transcribed from ScummVM — `csrc/scumm/`
  (but `keypad.c`, `heap.c`, `arith.h`, `checkhash.h`, `rng_jump.h`), among them iMUSE, its MIDI
  parser and the AdLib driver; `csrc/ref/`, `csrc/pc/svm_import.c`, `csrc/jag/jag_gfx.c`,
  `src/gpu_room.s`, `tools/scumm_v4.py`, `tools/m0_ref.py`, `tools/gen_opcodes.py`,
  `tools/gpu_strip_check.py`, `tools/gpu_cel_check.py`; and `tools/scummvm_oracle.patch` and
  `tools/scummvm_snm.patch`, patches to ScummVM.  ScummVM is the legal property of its developers
  (https://www.scummvm.org).  A ROM built from this repository contains GPL code: it is GPL as a
  whole, its sources are these.
- **LGPL-2.1-or-later** ([COPYING.LGPL](COPYING.LGPL)): the YM3812 (OPL2) synthesised on the DSP,
  which follows Nuked OPL3 by Nuke.YKT — `src/dsp_audio.s`, `tools/opl2.py`,
  `tools/opl2/opl2_model.c`, `tools/opl2/opl2_model.h`.
- **MIT** ([LICENSE](LICENSE)), Copyright (c) 2026 Samuele Voltan: everything else (the Jaguar
  platform, the CD layer, the tools, the documents).

Each source file says which in its first lines (SPDX).

## Credits

- The ScummVM team: the SCUMM engine and iMUSE this interpreter is transcribed from, and
  scummvm-tools' descumm, used to read the game's scripts.
- Nuke.YKT: Nuked OPL3, the reference for the OPL2 on the DSP (and the `--wav` renderer of the
  PC harness, which links it when present; not part of the ROM).
- RetroHQ: the GameDrive and its BIOS, which the ROM calls (not included here);
  cubanismo's open_jaggd, whose description of the GameDrive's USB protocol `tools/jaggd.py`
  follows.

Sam & Max were created by Steve Purcell; Sam & Max Hit the Road is a LucasArts game, a trademark
of Lucasfilm Ltd.  This is a non-commercial fan project, not affiliated with or endorsed by Steve
Purcell, Lucasfilm, LucasArts, Disney, Atari, RetroHQ or ScummVM.

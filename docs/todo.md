# jag-samnmax — what to build next

State (2026-12-19, end of session 13): **the whole game has been played through on a real
Jaguar** (session 12, 2026-12-10: from the office to the end credits, as a CD title launched by
the GameDrive, every resource read from the disc through the cache).  Session 13 made the slow
stretches seen in those plays shorter: the totem deliveries' shadow palette on the GPU (0.46 ->
0.06 s a call), the serializer by struct tables (a load 4.3 -> 3.2 s, the 54 -> 55 -> 54 trips
7.0 + 5.4 -> 4.6 + 3.6 s), with the saves byte-identical to the old ones.  What is open is in
"Next (session 14)" below; the README sums it up.

How the project got here, in short:
- Session 1 (2026-11-28): the feasibility study only ([feasibility.md](feasibility.md), the
  decisions in §11).
- Session 2: the repository (the engine copied from the FOA port), the heap oracle, the working
  set measured, the v6 reader, `scumm_pc` booting Sam & Max; then the v6 VM and iMUSE, 12 minutes
  of the intro identical to ScummVM.
- Session 3: P4 on the PC (the intro and the office pixel-identical), H0 on hardware (our `.jcd`
  read by the Jaguar), ScummVM's saves read by `scumm_pc`.
- Session 4: click runs from saves in the heavy scenes, P3 (the resource cache), the saves
  converted to our format, H1a on hardware.
- Session 5: H1b, H1c, H1d on hardware: Sam & Max runs on the Jaguar as a CD title, identical to
  the PC.
- Sessions 6-9: the saves on the CD title, the heavy scenes from saves identical on hardware,
  performance (BOMP on the GPU, the v6 interpreter's frequent opcodes in line, the shadow
  palette by buckets), the voice logic identical to an oracle with speech.
- Session 10: the DSP (cheaper OPL2, 10.9 kHz output), the voices and effects streamed from the
  disc, the first full builds played by the user.
- Session 11: the cache's out-of-memory (fragmentation) fixed, the music driver halved.
- Session 12: the game finished on hardware; the temporary state, the second effects channel.
- Session 13: the shadow palette on the GPU, the faster serializer; the docs in English for
  publication.

## Next (session 14): start here

1. **The Bigfoot party (room 53)**: ~8 600 hl a round against a budget of 3 144 (SNM_PF, the
   profile of 400 rounds: `tests/h1/h1d_com8_2026-12-19_pf.log` in the working repository).
   A flat profile: the v6 interpreter 15 %, `plat_drawBitmap` 9 % (39 strips a round, ~8 000
   cycles of the 68000 each), the costumes 7 % (12 cels a round, 5 of them scaled, 25 000 source
   pixels), the music ~20 %, the resource lookups (`resIter_next`, `findResource`) 6.5 %, the
   colour cycling 3 %; the GPU is 41 % busy.  No single fix: `paintCel` on the GPU (also the
   golf's, room 25) and fewer resource lookups a round are the candidates.
2. **The temporary state, further**: a load is now ~1.6 s of serializer (`fields_load`, `get`,
   `memset`, `ser_int`) and 0.45 s of `pack_check` for a save from the SD card.  Lower needs a
   different format (blocks copied whole), not a faster loop.
3. **The golf (25), John Muir's (44), Highway Surfin'** with the music (sessions 10-11).
4. **Why the GameDrive stalls on a read** (play 13: one voice piece read stuck 30 s; `cd_read`
   now gives up after 5 s of video fields, PLAY14 checked on hardware in session 13).
5. **The original's save/load menu** (today PAUSE + 1 / + 2, one slot).
6. A ScummVM save exporter (from our format) would let the oracle run the game's later scenes.

## Session 13: what was done (2026-12-19)

1. **PLAY14 on hardware** (`1b3702a`, `cd_read`'s 5 s ceiling counting video fields): a short
   play, a load, rooms 54 -> 55 -> 53 -> 56, a save; every read 0 retries, no WATCH.
2. **Three profile builds that run by themselves** from saves on the disc (`JMI_LOADSAVE`,
   `JMI_LOADAT=1`, `JMI_PCPROF=2`, no voices: 16 MB images, ~1 min to write): the saves made on
   the PC by replaying the user's play 13 (`scumm_pc --slot` with the play's inputs, then
   `--save-at N`): SNM_PV from round 760 of the T13R run (after the last click the game runs a
   scripted sequence: the cushion delivered to the Bigfoot elder, the totem scene, two trips
   54 -> 55 -> 54), SNM_PF inside the Bigfoot party (round 5990 of play 13).
   - **A load from the disc: 4.3 s, ~80 % serializer** (`ser_int` 27 %, `get` 19 %, `pack_check`
     10 %, `memset` 10 %); the room rebuilt after it costs little.
   - **The delivery scene: 38 % `setShadowPalette`** (`shadow_buckets`), called every round for
     ~60 rounds, 176 targets against 240 candidates, ~12 800 comparisons, 0.46 s a call.
   - The party: see "Next" 1.
3. **`setShadowPalette` on the GPU** (`5b9d043`): `GQ_SHADOW` (`src/gpu_room.s gq_shadow`,
   152 bytes; 48 bytes of the GPU's RAM left beside the CD handler) runs ScummVM's linear scan
   (the lowest index wins a tie, as its strict `<`); the 68000 packs targets and candidates as
   `r << 20 | g << 10 | b` and drains the queue.  The PC keeps `shadow_buckets`
   (`plat_shadowMatch` returns 0); `-DSHADOW_CHECK` compares it with the linear scan (60 calls of
   the scene identical).  On hardware (SNM_SH, `JMI_CHECKS` bit 64: the 68000's search too,
   compared each call) 60 calls of 60 identical; ~0.06 s a call.  A memo of the answers was tried
   first and dropped: 39 % hits with 1 024 entries (3 284 distinct targets over the scene).
4. **The serializer by tables** (`3b520d9`): the actors, objects, verbs (version 6 on), script
   slots and every `SER_ARR` go through `fields_load` / `fields_save` (`SerField`: offset,
   width, signed, count), the stream's position and run of zeros in locals; `get` copies long
   literal stretches with one `memcpy`; `pack_check` skips literals a long at a time; a temporary
   state (the game's own) is not walked again.  The bytes are those of the field-by-field code:
   **32 states of 32 identical** (plays 1-4, 9, 10, 11, 13, T13R and the delivery; `-DSER_DUMP`,
   `SER_DUMP=DIR`), regression identical.  Hardware (SNM_PV2 against SNM_PV): a load 135 339 ->
   103 236 hl, the trip to 55 219 276 -> 146 016, the return 170 019 -> 111 720, the delivery's
   worst round 35 078 -> 11 924.
5. **For publication**: `tools/snm_regress.sh` reads the game from `local.ini` (`SNM_DIR`);
   `tools/snm_cd.py` makes the voices (`tools/snm_voices.py`) on a first build with voices; the
   README and these documents in English.

## Session 12 (2026-12-10): the game finished on the Jaguar

**The result: the user played Sam & Max to the end credits on hardware** (PLAY9-PLAY13 and the
T13R run; logs `tests/h1/h1d_com8_2026-12-10_play9.log` ... `_play13.log`, `_t13r.log`).

**Done, in order:**
1. **Bumpusville's virtual reality** (`9eacd70` from session 11): on hardware the key takes you
   back to the living room (PLAY9).
2. **Conroy's song at the menagerie broke off** (PLAY9): it is a MONSTER.SOU sound effect on
   ScummVM's channel 1 (`VAR_V6_SOUNDMODE`), the shocks on channel 0; ScummVM stops only the
   effect on the same channel (`stopID(777777 + channel)`), our DSP had one. **A second SFX
   channel in the DSP** (`354c15b`; ScummVM's channel 0, ~600 uses, on the DSP's channel 1; the
   others, 4 uses, on channel 2), then its ring **taken from the cache only while it plays** (cell
   `VCELL_BASE`, `d5c1070`). `dsp_check.py` (DSP_VOICE=1) and `tools/voice_check.c` with three
   channels.
3. **The 11-14 s rounds = the temporary state** (ScummVM's "slot 99"): global script 24 saves
   before the map with new icons and loads afterwards; likewise the screensaver, the wig scene,
   the mood ring. **The save in one pass** (format 7: the size only in the packed stream's header,
   `5b9b61d`; 6 and earlier still load) and `put` with tight loops (zeros counted by longs,
   `d5c1070`; saves identical byte for byte). Measured: Pause + 1 from 14.0 to 4.9 s (compression
   3.4 s); the map from 12.4 to 6.1 s (9.6 s when the state has to be measured: see 4); the return
   ~5 s (the load, not yet touched).
4. **The cache's out-of-memory stops** (PLAY10, PLAY11, PLAY12), all fragmentation:
   - the temporary state asked for 80 KB contiguous (a 419 KB cache in PLAY10: profiler and third
     ring): now it tries 80 KB (`heap_scratchTry`), if that is not there it measures itself (one
     more pass) and asks only for its size; after the save the block shrinks
     (`heap_scratchShrink`);
   - **the PC kept the temporary state in a buffer of its own**: the old "no OOM down to 400 KB"
     tests did not cover it. Now with `--cd` it lives in the cache as on the Jaguar;
   - **the dinosaur tooth** (PLAY11): `o6_pickupObject` of an object of room 59 in room 58 loaded
     the whole of 59 (75 KB) beside 58 (63 KB) to copy its OBCD. Now **the OBCD packs on the
     disc** (`0f02e68`: `tools/snm_cd.py obcd_packs`, file 3 at `OBCD_PACK_KEY + (room << 13)`, 79
     packs, at most ~5 KB, table +1.3 KB): `addObjectToInventory` reads them when the room is not
     in the cache;
   - **Pause + 1 hung** (PLAY12: the first 80 KB attempt went through `heap_scratch`, fatal): now
     `heap_scratchTry`, then the measurement, then "save: does not fit" and the game goes on
     (`55de574`). The SD card's slot is not touched before FOpen.
   - Tests: plays 1-4, 9, 10, 11 redone on the PC (a session script, `hsweep.sh`: plays with
     `--slot`, temporary state in the cache): **no OOM from 455 to 512 KB** (PLAY12-14: 494 KB).
     Rooms alone from the bottom (policy 1) were worse: discarded.
5. **The Bigfoot party**: not a bug. The costume is put on by using it **on Max** (object 35,
   `max-the-object`) in room 52: script 103 takes Sam and Max into the phone booth
   (`lobby-phone-booth`, 481). "Use A on B" sentences run A's verb with B as the parameter (global
   script 50). Tools: descumm of the OBCDs' `VERB` blocks (extracted by hand), the globals from
   `DSCR` (offset relative to the ROOM block).
6. **PLAY13's hang at the fourth totem** (music alive, screen frozen, no WATCH): **the T13R replay
   run** (`build/oracle/t13r.in`: PLAY13's inputs after its save at round 8805, `JMI_PLAY=1
   JMI_INPUT=build/oracle/t13r.in JMI_LOADAT=60`: loads the SD card's slot 0 and replays) got past
   the point, but told the rest: `WATCH: in a GameDrive call for 1800 fields: what 3` = **the read
   of a voice chunk that stayed 30 s inside the GameDrive**, 0 timed-out attempts. `cd_read`'s 5 s
   ceiling added up the VC steps between two polls of `GDCD_PTR`: a poll stuck in the BIOS for
   many fields counted at most one. **Now it counts `IRQ_TICK` too** (`1b3702a`, whichever of the
   two fires first; VC alone before the video interrupt). **To be tried on hardware (PLAY14).** Why
   the GameDrive stays stuck for tens of seconds on a read is still to be understood (the SD card?
   the firmware?).
7. **The watchdog** (`2bb9c86`): every GameDrive call notes what it is (1 COM8 line, 2 CD extent,
   3 stream chunk, 4 `gd_call`) and its parameters, the main loop its phase; after 30 s inside a
   call the watchdog writes it anyway.
8. **The listener** (the session's `listen.sh`): it restarted after 30 s of silence, and in the
   heavy scenes silences are normal; a restart while the Jaguar writes could stop its call. Now
   `STALL` 1800 s.

**The times seen in the plays** (budget 3144 hl at delta 6):
- John Muir (44), the stuffed heads: 128 % (33 strips a round, GPU 53 %, driver 50 hl a tick);
- the menagerie (47) during the song: 74-92 %; right after, 168 % (10 actors, 30 000 px);
- **the Bigfoot party (53): 213 %, 100 rounds of 100 late, ~40 strips a round** (the disco sky
  redraws the whole screen every round);
- **the vortex scene before the fourth totem (54): ~0.55 s a round, GPU at 10 %, 0 strips**:
  68000 computation (palette?), to be profiled with the T13R ROM + `JMI_PCPROF`.

**Next steps:**
1. **PLAY14 on hardware** (above). Then, if the GameDrive stops on a read again, the WATCH will
   tell us: to be looked at with the JaguarDocs knowledge base (`metodi/gamedrive_cd.md`).
2. **The state load** (~4-5 s on the return from the map, the screensaver, scenes): `get`,
   `ser_int`/`ser_arr` when reading; and when writing, `ser_arr` field by field (16 400 calls a
   pass: convert to blocks and send to `put`).
3. **The party (53)**: why 40 strips a round (a large object that changes state?); redraw only
   where it changes.
4. **The vortex (54)**: profile with the T13R ROM (`JMI_PCPROF=1 JMI_PPROOM=54`).
5. The golf (25), John Muir (44), Highway Surfin' with the music (from sessions 10-11).
6. An exporter of ScummVM saves (from our format) would help the oracle on late scenes (the saves
   in `build/svm/` go up to s14): to be evaluated.

## Session 11 (2026-12-09): the cache's OOM, the map, the music driver

**Done, in order:**
1. **Session 10's four plays redone on the PC.** `scumm_pc --slot FILE` and the `N save` /
   `N load` events in the input: `tools/play_inputs.py` reads the log (hex too) and writes the `I`
   lines and the saves from the `PLAY:` lines; the chain on slot 0 as on the SD card.
   **The OOM is fragmentation, not capacity**: the resources that cannot be expired (dynamic, in
   use, `RT_SCRATCH`) stayed in the middle of the arena and no hole was big enough any more.
2. **The fixes (commits `67575e9`, `2610f9e`):**
   - the flobjects (FLOB) from the disc: `tools/snm_cd.py` writes one extent per object of the
     rooms that lend them (`FLOB_ROOMS` 19, 31, 67, 69, 80-83, 93, 94), file 3, key
     `(obj << 15) + room`; `world.c` keeps them in the cache as `RT_FLOBSRC` (256 places) and no
     longer loads the whole room; `flob_peek` for `setCursorFromImg`. Table +2.7 KB; the bytes
     read from the disc the same as before, ~30 more small reads only on the first room change
     after a load;
   - where blocks go (`heap.c`, `fromTop`): dynamic, `RT_SCRATCH` and blocks under 8 KB at the top
     of the arena, the rest first fit from the bottom;
   - on an OOM the Jaguar prints the arena on COM8 (`plat_logf`), as the PC does.
   With all the regression runs and the four plays: no OOM down to 400 KB (before, it already
   stopped at 450); regression 21/21 at 420 and 495 KB, FOA 7/7.
3. **The music driver.** P11 (s11v with `JMI_APROF` and `JMI_PCPROF`): ~90 hl a tick with the
   profilers; **half of it was `musicVolumeReduction`** (Sam & Max only: every tick 16 libgcc
   divisions and multiplications). Now an exact `x / 255` without a division (commit `324550e`)
   and the loop over the 8 channels only when a volume changes (commit `ba57f33`). OPL writes
   identical to before in four runs (intro, office with the voice, s07a, s11v with the voice).
4. **P11B on hardware** (s11v without profilers, `tests/h1/h1d_com8_2026-12-09_p11b.log`, with
   `324550e`): **the driver 30-48 hl a tick** (a tick = ~126 hl: 24-38 % of the 68000; session
   10: 55-68). The user: "much smoother". Room entries (worst round): load 5.4 s, **map (10)
   1.2 s** (P11: 2.4), 37: 2.7 s, 40: 2.0 s. Room 37 with the music 4539-5852 hl a round
   (145-186 % of the budget; without music in session 9: 92-96 %); room 40 2537-2664 (under).
5. `worst frame 4294967277`: `jag_time` straddling its own interrupt goes back a few hl; now it
   is 0.
6. **`SNM_PLAY5.jcd` on the SD card** (all of the above except `ba57f33` from item 3 and item 5):
   the user's complete play-through, on the evening of 2026-12-09.

**The evening of 2026-12-09: the user's plays PLAY5-PLAY8** (logs `_play5.log` ... `_play8.log`):
- **Smoother** (the user): driver 33 hl a tick on average against 60-62 (the plays of
  2026-12-02); average round 3209 hl against 4281-5204. The golf (25) stays at 164-223 % of the
  budget (`paintCel` on the GPU).
- **11-14 s rounds** on some entries: the screensaver (room 67: 18 actors parading past), the map
  adding a new place (after Doug 13 s; after the golf a **permanent hang**, round 28876 of PLAY5;
  Frog Rock 11.8 s), the mood ring's zoom (29, 12.3 s), the stilt-walker costume. **It is not the
  CD** (PLAY7: 10 reads in 0.3 s, no timed-out attempt). On the PC the cache does at most 9-36
  expiries in those rounds (`HEAP_PROF=1 scumm_pc`): each expiry walks ~1175 table entries
  (`expireOne`) and the chain (~2 s estimated on the 68000, not 12). Round 694 (return from the
  mood ring, 5.7 s) is almost empty on the PC. **PLAY8 sends the profile of rounds over 2 s**
  (`slowReport` + `pp_dump`, `pcprof.py` with `build/snm/play8_syms`): to be read on the next
  run.
- **The save: 14 s** = size 4.1 s (`scumm_saveSize` redoes the packing only to count) + packing
  8.6 s + SD card 1.5 s. Remove the measurement (a fixed buffer or the size from an estimate),
  then the packing.
- **The watchdog in a GD call blocked the save** (PLAY6: the slot left at 0 bytes); `gdBusy`
  (commit `8da3044`): the watchdog keeps quiet inside gd_call, reads and COM8.
- **Bumpusville's virtual reality did not end** (PLAY7 and PLAY8, reproduced on the PC from the
  rebuilt save): v6's `stopObjectCode` must close only its own slot; ours (v4/v5) stopped all the
  scripts of object 459, the one with `loadRoom(48)` too. Fixed (`9eacd70`), regression 21/21.
  **To be tried on hardware.**
- `PAUSE + 3` in PLAY: the scripts' state on COM8 (for logic hangs).
- PLAY5's first start stopped at the office's load after ESC on the road (77 → 7): once only, not
  reproduced.
- Pad: Whack-a-Rat 35 of 40, but two rats on opposite sides are too far apart for the pad's
  cursor (acceleration): noted, not to be fixed now.

**Next steps:**
0. The PLAY5 play-through: OOM (now with the arena in the log), where it stops, the times.
1. **Room 37 with the music** (145-186 %): a P11C run with `ba57f33`; then the profile of 37 with
   the music (`JMI_PCPROF`). The driver is now spread out (ring ~10 hl, parser, voices, fader):
   measuring it properly would need a 68000 instruction counter on the PC (the blob in Unicorn).
2. The golf (25) and Highway Surfin' with the music.
3. `heap.c` `freeBlock` walks the chain on every release (1.35 % of the room entries' profile).

## Session 10 (2026-12-02, afternoon and evening): the DSP, the frequency, the voice from the disc

**Done, in order:**
1. **Sam & Max's music weighs ~3 times MI1's bar music** on the DSP (~15 operators of 18
   play; `dsp_check.py SECONDS snm ROUNDS --scummvm-save build/svm/sNN.raw`, new; `DSP_SKIP`).
   On hardware (World of Fish, `JMI_SOUND=3 JMI_TRACE=0 JMI_LOADSAVE=7 JMI_LOADAT=1 JMI_TIMEREP=12
   [JMI_SCLK=N]`, `audio:` lines): **A40 (10 134 Hz) at ~93 %, A36 (11 229 Hz) starved the I2S
   (~3 % of the interrupts: the "wobble" the user heard)**. Calibration: the hardware is ~1.1 ×
   the estimate for this music (`DSP_SLOW=1.1`), one wait loop ~33 clk.
2. **22 kHz dropped**: holding each sample twice at 22 kHz is the same staircase as an 11 kHz
   output (the DAC holds the sample), and the OPL2 would be at half rate anyway.
3. **The DSP 17-21 % lighter, exact sample for sample against the model** (`7f68bc0`): no
   rhythm mode (iMUSE only writes `$BD = 0`; the user: SnM running well matters more than the
   reusable kit), slots in channel order + a straight path for channels that are all audible
   (`ch_slow` out of line, the "two dead" first), envelopes: the attack step marked by bit 31,
   ATT3 and the limit skipped when the integer level does not change (76-87 % of the steps).
   DSP RAM: 900 bytes free (were 136; now 664 with the voice). On hardware: C40 from 5 to 16
   wait loops per sample in the densest stretch; **C37 and C36 without a lost sample**.
4. **Blind test P/Q** (10 134 against 11 111 Hz, held sample): the user hears P as "worse".
   **Decided: SCLK 37 = 10 934 Hz** (`fd6095d`, ~15 % margin at World of Fish); the voices
   **exactly** at that rate (`snm_voices.py`: 185/376 of 22 222 Hz, 4 ppm, `voices.bin`
   98.4 MB of SIGNED bytes; UP/DOWN in `soutab.bin`).
5. **The voice from the disc, played by the DSP** (`bc2b2bc`), on hardware (`SNM_V1.jcd`: intro
   + office with the clicks of `office1.in`, which presses ESC at rounds 100/400/702 and skips
   the cutscenes): **the user hears the whole lines**, 0 starved interrupts in 30 reports.
   - DSP (`prof_out`): one sample from the `VOI_RING` ring (32 KB) per output sample while
     rd < min(`VOI_WR`, `VOI_END`), × `VOI_VOL` (192 for now); the cells every 64 samples
     (`VOI_SEQ`/`VOI_START`/`VOI_SEEN`, `VOI_RD`). `DSP_VOICE=1 dsp_check.py` checks it.
   - Disc: 16 KB chunks behind `$CD800000 + k` markers (`cdtrack.add_stream`), in series;
     `JMI_VOICES` = none (default) | all | a file of VCTL offsets (development disc:
     `build/snm/voices_office1.txt`, 23 lines, 0.8 MB, from `scumm_pc`'s `talk N` on stderr).
     `VREG` + `soutab.bin` appended to `cdtab.bin` (boot image; cache 530 KB).
   - `csrc/cd/voice.c` (game-independent) + `tools/voice_check.c` (simulated DSP and drive:
     23 voices byte for byte, 7 stops halfway, also with 0.3 s rounds).
6. The "dissonant notes" the user hears are in ScummVM's GM → AdLib arrangement (they are
   there with Nuked on the PC too): they are not the DSP's.

7. **The sound effects of MONSTER.SOU** (`be64677`): a second channel in the DSP equal to the
   voice's (cells `VOI_CELLS + 32 ch`, rings `VOI_RING + ch * VOI_STRIDE`; a new effect stops
   the one playing), `plat_sfxStart`/`plat_sfxFinished` (no script looks at the SFX bit of
   `_digiSndMode`). Development disc `build/snm/voices_dev.txt` (intro, office, golf:
   76 sounds, 2.1 MB). On hardware: **V2 (office) "perfect sound effects"; G2 (golf) voices,
   sound effects and music right**; 0 starved interrupts, 0 gaps (V2: 107 chunks, G2: 129).
8. **Licence** (`ce3ca05`): the transcriptions from ScummVM are GPL-3.0-or-later (like JaguarMI
   `2a49fc2`). **To do in FOA** (`jag-indianajonesfoa`, read-only here): the same.
9. The dialogue stays on screen longer than the voice (voice AND text time, like the original):
   **the user leaves it so**, C skips it. The pad stays FOA's: D-pad the cursor, A confirms,
   B switches mode, C skips the line, OPTION ESC, Pause (+1 save, +2 load), `*`+`#` back to the
   GameDrive; the keypad is not needed (SnM is "mouse only").
10. **FINDING: with the music the 68000 is far more loaded than measured in session 9** (the
    timing runs were without music, `SOUNDCARD` 0). The iMUSE/AdLib driver in the video
    interrupt takes 48-68 half-lines per tick at 250 Hz: **~40 % of the 68000**. The golf with
    music: **~7 000 half-lines per round against 3 144 (~220 %)**; the disc reads of voices and
    sound effects only 1.7 % (9.3 s in ~9 minutes). Hence the longer silence between lines at
    the golf that the user noticed (the game runs slower, the voices do not).

11. **The user's first plays on hardware** (`SNM_PLAY1-3.jcd`, `JMI_PLAY=1 JMI_VOICES=all`,
    114.5 MB, ~8 minutes to write to the SD card): voices, sound effects, music right; **Pause +
    1 / + 2 work on the CD title** (slot 0 on the SD card: 29-40 KB, **save 12.1 s**, load
    3.0 s: to be sped up). Two stops fixed: the pause banner (`dd5b4e9`: the surfaces saved in a
    cache block while it is up) and the temporary state of Snuckey's minigames (`a5dd93a`:
    `heap_scratchAt(1)`, 80 KB from the save to the load; the minigame "works in and out").
    Keypad 1 sends `q` (exit from Highway Surfin', `GameDesc.keypadOne`: the user's choice,
    OPTION stays ESC). **Highway Surfin' is very slow** (~8 000 half-lines per round): to be
    measured with the music driver.
12. **A logic bug found by playing** (`3f92c78`): `setOwnerOf` called the inventory script with
    0 (FOA's v5 rule) instead of with the object (ScummVM, v6 and up). At the Lost & Found
    (room 15, script 207) the objects lost on the Cone of Tragedy went back to Sam but the
    inventory stayed empty. No oracle run passes there (21 of 21 identical before and after):
    **the user's plays find what the recorded runs do not cover**; with the earlier save
    reloaded, on hardware "inventory confirmed working".

**Next session, in order:**
0. **FIRST OF ALL: `FATAL: heap_create: out of memory` in the user's play 4**
   (`tests/h1/h1d_com8_2026-12-02_play4.log`, ~round 2 850, room 15 the Lost & Found or just
   out of it; "I was going back to a screen that had worked before"). The cache on the CD title
   is now 498 KB (587 at the start of the session: voice and sound-effect rings 64 KB,
   `soutab.bin` 24 KB): the resources that cannot be expired (dynamic, in use, locked,
   `RT_SCRATCH`) fragment it.
   **Replay the four plays on the PC** (`--cd build/snm/cd --heap 498 --voicemode 1 --soutab
   build/snm/voices/soutab.bin`; with `HEAP_POISON` the PC prints the arena at the OOM): the
   `I N ...` lines of the logs are `scumm_pc --input` (grep "^ *[0-9.]* I " after the hex
   decoding), the saves are a chain on slot 0 of the SD card:
   - play1 (`_play1.log`): from boot; saves at round 723, loads at 827; stops at the pause
     banner (~2 315, Highway Surfin');
   - play2: from boot, loads slot 0 (= play1 @723), saves at 800 and 1046; stops at the
     Snuckey's minigame (~1 100);
   - play3: loads (= play2 @1046) at round 71, saves at 3235 and 4293; Lost & Found without
     inventory (the `setOwnerOf` bug, fixed afterwards);
   - play4: loads (= play3 @4293) at round 55; Lost & Found ok; Pause ~2 549 (17.7 s still:
     the banner); OOM ~2 850.
   The Jaguar's PLAY is deterministic in rounds (same `round_delta`, voice timer in rounds),
   so the PC must replay the same. On the Jaguar: at the OOM print the arena on COM8 (blocks,
   type, index, in use / locked / pinned), as the PC does with `HEAP_POISON`.
   Then the fix and the regression (also at 498 KB and less: `sh tools/snm_regress.sh 498`).
0b. **The map takes long to open** (the user, play 4): measure the entry into the map room (10)
   with the music (`JMI_PPENTRY=1`), together with item 1.
1. **The music driver's cost on the 68000** (~40 %): a per-tick profile (`JMI_APROF=1`, `aprof`
   lines), then optimise it (the C of iMUSE and of the AdLib driver; the tick rate is
   ScummVM's, touching it would change the music). Re-measure the rooms WITH the music
   (`JMI_SOUND=3`). Then the golf (`paintCel` on the GPU).
2. **The user's plays**: where they stop (logs `tests/h1/h1d_com8_*_play*.log`; the `I` lines
   replay the play on the PC). The 12 s save: measure packing and the GD's `FWrite`
   separately.
3. **Check run with trace and voice** on hardware against `scumm_pc --voicemode 1 --soutab
   ...`: the logic with the voice (lengths from the table) equal to the PC.
4. The disc reads of voices and sound effects cost little (1.7 % at the golf: V2 193 reads in
   7.5 s, ~39 ms each), but each one stops the 68000: asynchronous reads (the GPU receives, the
   68000 goes on; no COM8 while a read is in flight) if the hitches are noticeable in play.
5. The volume of voice and sound effects (192/256) is fine for the user for now.
6. The old items below (golf `paintCel` on the GPU, etc.).

From session 9 (2026-12-02), in order:

1. ~~Re-measure the golf and Bumpusville~~ (done: golf unchanged 110-121 %, Bumpusville
   34-57 %; above). The golf remains the only room seen over budget: the real step is
   `paintCel` on the GPU (session 7, item 3), with the GPU already at 64-75 % there. A timing-only
   run is enough (`JMI_TRACE=0 JMI_TIMEREP=24`); the trace when the code changes.
2. **The voices (P5)**: the logic done (step 1, above). Left, in order:
   a. **more runs with the voice from the oracle**, in the heavy dialogue scenes (from the
      saves: `-SpeechRounds -SaveDir ... -LoadSlot N`; s07a, s13a);
   b. **MONSTER.SOU on the disc: DECIDED (the user, 2026-12-02) 11 kHz, repeated sample.**
      Listening test (7 lines of the intro; a throwaway script, `voci_test.py`): 22 kHz
      original, 11 kHz raised to 22 by linear interpolation, 11 kHz with the repeated sample.
      The user: **the linear one "muffled", a perceptible loss of quality; the repeated one
      almost indistinguishable from the 22k** (a touch metallic). So: halve with an anti-alias
      filter (windowed sinc, 63 taps, cut-off at 0.45 of the new Nyquist), 8 bits, ~100 MB; the
      DSP reads one sample every two outputs at 22 kHz, without interpolating (also the
      cheapest). The same for the sound effects of MONSTER.SOU. A test `.jcd` with a few voices
      for development (the full `.jcd` ~115 MB: ~8 minutes of writing to the SD card);
   c. ~~the line's header~~ **done (step 2, commit `a81d7ab`)**:
      `tools/snm_voices.py` checks every voice (VCTL 10 bytes = `0x0FFF`, one VOC block, tc
      211: **3381 voices, no exception**), halves them (`voices11.bin` 100.0 MB in 8 s) and
      writes `soutab.bin` (24 103 bytes: offset + N, one position every 32). `csrc/cd/soutab.c`
      looks it up; `sound.c` asks `plat_souEntry` (the PC: from the file, or `--soutab` from the
      table; the regression's `sp_office1` uses it). All 3381 voices checked in C (N, place,
      length). On the Jaguar the table will go into the boot image after CDTAB (~24 KB taken
      from the cache);
   d. **the DSP mixer. WARNING: today the DSP outputs at ~10.1 kHz** (`OPL_SCLK` 40: 26.59 MHz /
      (64 × 41) = 10 134 Hz). At that rate the voice loses everything above 5 kHz, worse than
      the "linear" one the user rejected. The output must be at ~22 kHz (session 1's decision
      B): `SCLK` 18 → 21 867 Hz, the OPL2 at half rate (10 933 Hz, +8 % of work compared with
      today: to be measured with `dsp_check.py`), the voice at 11 111 Hz with a step
      accumulator and the held sample (≈ the "repeated" of the test; every ~63 outputs one
      sample held only once). JagGOT's voice path in `dsp_audio.s` (SND_ADR/SND_LEN) is the
      basis. Then the streaming from the CD (a ring in DRAM filled by the 68000 with
      `cd_read`), the development `.jcd` (`--only` with the intro's voices), session 6's hang
      to keep an eye on.
3. ~~FOA from the cartridge on hardware~~ (done, 2026-12-02: `build.bat` without argument,
   `comlog.py run build/jaguarmi.j64 1500`; `tests/h1/h1d_foa_cart_2026-12-02.log`): trace 60
   checkpoints (15 175 lines), palettes 509, screens 184, fb 174, bb 5, z 3, cursor 337, all
   equal to the PC (`scumm_pc cart 1500 --soundcard 0 --debugmode 1`). FOA's blob: 261 228
   bytes of 270 336. **`comlog.py run` does not load if a listener holds COM8**: no bars on the
   Jaguar; stop it first (and after a CD title the GD sometimes wants a power cycle).
4. The entry into 37 stays at 2.6 s: the rest of the entry profile (`_pp37e.log`) is `cd_read`
   ~0.45 s, `resIter_next` ~0.4 s, the interpreter. The other entries: 36 1.7 s, 40 2.0 s.
5. The peak in Bumpusville's 43 (below, session 8 item 4).

From session 8 (2026-12-01), in order (item 2 done in session 9):

1. **The voices (P5)**: `MONSTER.SOU`, the DSP mixer, the CD read while the music plays.
   First decision: today the oracle runs with `-SpeechMute` (the lines end on the text timer)
   and `sound_speechIsPlaying()` always says no; with real voices the end of a line depends on
   the sample's length: the PC must compute it like the Jaguar (and an oracle with the voice
   on to compare against).
2. **The rooms over budget**: the Escher room (37) at 149-160 % and 4.8 s of entry, the
   golf (25) 111-121 %, 36 115 %, the map 112 %, Snuckey's 109 %. Profile 37
   (`JMI_PCPROF=1 JMI_PPROOM=37`, run s11v) and its entry (`JMI_PPENTRY=1`) before the cel
   geometry on the GPU (below, session 7 item 3): in 37 the cost is the 68000's,
   probably the interpreter (~575 opcodes per round) and the preparation of the scaled cels.
3. **FOA from the cartridge on hardware** after the back buffer's 320 pitch (`build.bat`
   without argument, `comlog.py run`, `pal_crc.py`).
4. The 63 404 hl peak at round ~1400 of s13a in room 43 (a CD read halfway through?).

From session 7 (2026-11-30), in order (item 1 done in session 8):

1. **Bumpusville** (`s13a`, 570 thousand lines: ~1 h of trace on hardware; a high
   `JMI_CHECKFROM` or a shorter run) and the **Mystery Vortex** from the saves (s11, s12): the
   heavy scenes not yet seen on hardware. Measure their timings too (rooms, entries).
2. **The voices (P5)**: `MONSTER.SOU`, the DSP mixer, the CD read while the music plays
   (session 6's unreproduced hang, below, is a clue to keep an eye on there).
3. The golf stays at **111-121%** of the budget. The next real step is moving the cel geometry
   (`paintCel`) and the building of the blocks onto the GPU; the dirty rectangles and the
   state (`drawTop/Bottom`, usage bits) stay with the 68000. A big job (~one session), exact
   against the PC. Small tweaks to the C now yield ~3% each.
4. The intro (room 1) is still at 6492 hl per round: profile it (`JMI_PPROOM=1`) to see whether
   it is the BOMP or the loading of the sounds (before the BOMP it was 4534).
5. Faster loading (3.3 s): a block format (session 6, "The load time"). Then the player's
   saves: the Memory Track (decision E), the menu.
6. See on hardware the cursors' black (a **black** outline away from the elements, index 0 →
   `cur_black`); the new stubs (`readVirtScreen`: `grabCursor`).

From session 6 (2026-11-30), still open:

1. **The hang in the first play with the pad** (session 6, `JMI_PLAY=1 JMI_LOADAT=1
   JMI_LOADSAVE=10`): stuck at round 58, right after two right clicks, **the music stopped**,
   the log frozen mid-line (`I 58 mov` + `R`), no watchdog line. Not reproduced (log
   `tests/h1/h1d_com8_2026-11-30_play.log`). The second play "already seems perfect" (the
   user); the user reported the drops with more actors (golf: session 7).

Earlier, from session 5:

1. **The real CD loader in the engine.** Done on the PC (2026-11-29, evening); **H1c green on
   hardware**.
   - **The CD layer, game-independent**:
     - `tools/cdtrack.py`: extents (file, offset, size) → data track (16 marker longs
       `$CD000000 + n` in front of each, zeros up to the long) and `cdtab.bin` ('CDTB',
       16 bytes per extent sorted by file and offset: file, offset, size, marker position). It
       checks that the marker runs are only theirs; `gd_read` redoes the GD's rule;
     - `csrc/cd/cdtab.c`: the table in C (binary search);
     - `src/cd.s` (68000, callable from C): `cd_open(handler)` = `CD_initm` once + track 3
       from the TOC; `cd_read(pos, marker, dst, size)`: frame = pos / 2352, `CD_read`, wait for
       `CD_ptr` with a 5 s ceiling, then the GD stopped; `cd_hl` the timings.
   - **Sam & Max**: `python tools/snm_cd.py` → `build/snm/cd/track3.bin` + `cdtab.bin`: 653
     extents (85 rooms, 120 scripts, 94 sounds, 348 costumes, 4 charsets, index, LOFF), 13.8
     MB (5885 frames), table 10 KB; each one read back with the GD's rule.
   - **The engine**: with the cache, `res.c` asks the platform for a place (file, offset):
     `plat_resourceSize`, `plat_readResource(dst, file, offs, size)`; it allocates `RES_SLACK`
     (32) extra bytes (the GD writes up to 31 past the end); the charsets now have their place
     (`charset_room/offs`). Without the cache (FOA, MI1) nothing changes: FOA 6 of 6, MI1 99 of
     99.
   - **`scumm_pc --cd build/snm/cd`** (`csrc/pc/cd_sim.c`): the simulated GD (512 bytes of
     zeros, the 512-byte block, the 16 marker longs, the stop every 32 bytes) and **the game
     image poisoned after boot**, so a read left "in place" would diverge.
     `CD=build/snm/cd sh tools/snm_regress.sh [HEAP]`: **19 runs of 19 identical with 765 KB
     and with 420 KB** (up to 230 disc reads in one run, 3.4 MB, 10.5 s at 2x; with 765 KB
     the golf does 119, 6.4 s over 2400 rounds).
   - **H1c on hardware, on the SD card: `H1C_CD.jcd`** (`python tools/mk_h1c_jcd.py`,
     `tests/h1/h1c_cd.s`): the GPU server in bank 1, `cd_open`, then `src/cd.s` reads all
     653 extents in order and 256 at random (sum, a 64-byte guard beyond the 32 of slack,
     timings). Expected: `H1CA n=0000028D bad=0 tmo=0 guard=0 first=FFFFFFFF`, `hl`
     ~1.23 M (~39 s); `H1CB n=00000100` the same.
     **Green (2026-11-29, evening; `tests/h1/h1c_com8_2026-11-29_run1.log`)**:
     - `H1B flag=424E4B31 msf=00000407`: bank 1, the data track at 00:04:07;
     - `H1CA n=0000028D bad=0 tmo=0 guard=0 first=FFFFFFFF`: **all 653 extents right, no
       write beyond the 32 bytes of slack**; `hl` 1 381 308 = 43.9 s for 13.8 MB (308 KB/s,
       88% of the 352: ~8 ms of seek + waiting for the GD to stop per extent); the longest,
       597 (116 025 bytes), in 0.338 s = 336 KB/s;
     - `H1CB n=00000100`, same zeros: 256 at random (jumps forwards and backwards), 5.25 MB in
       16.8 s, 65.6 ms per read on average; the longest, 603 (111 423 bytes), in 0.322 s.
     - In practice: a SnM room (~100 KB with scripts and costumes in several reads) costs
       ~0.3-0.5 s of CD, as the PC estimated (`--heapstats`'s `cd:` at 2x: a little
       optimistic, ~12%).
   - **Done (2026-11-29, night): H1d**, Sam & Max as a CD title on hardware (section above).
   - **Now: P4's stubs on the Jaguar**, in the order the introduction meets them:
     `plat_drawBomp` done (exact, slow: to be sped up), then `plat_useIm01Cursor`,
     `plat_readVirtScreen`, `plat_virtPixel`, `plat_clearCharsetMask`, `dbDrawMaskOnAll`,
     the `0x20` shadow; the cursors' black (above). Longer runs of the introduction
     (`JMI_TRACE`), then the office. And the room entry times (1.1-1.7 s) to break down.
   **Done (2026-11-29, evening): the Jaguar blob links again.** The `.bss` overflowed `CBSS` by
   291 756 bytes (`heap.c`'s 256 KB static arena from session 2, plus ~30 KB of v6).
   Now the arena on the 68000 is the `RES_HEAP` region of `memory_map.py` (cartridges: 64 KB;
   FOA uses at most 11 KB of it in the oracle runs), `CBSS_SIZE` 184 KB (177 068 used).
   **The blob is 259 096 bytes of 262 144: `ROM_CBLOB_SIZE` must be enlarged soon.** On
   hardware FOA's ROM with the new server (bank 1, parking): 26 trace checkpoints of 26, 93
   screens, 127 palettes and 155 cursors all equal to the PC (`build/logs/jaguarmi_192956.log`,
   `pal_crc.py [--sc|--cur] -- cart 1500 --soundcard 0 --debugmode 1`); `foa_regress.py
   --no-px` 6 of 6. For Sam & Max `RES_HEAP` will be the cache (~765 KB) in the CD title's map.
   (Docker Desktop: if D: does not mount, "mkdir /run/desktop/mnt/host/d: file exists", the
   engine, `com.docker.backend`, must be stopped too, not only the window, then reopened.)
2. **Highway Surfin'**: the oracle `hv_s13b` (s13 → map → surf, clicks during the minigame) was
   identical up to round 543 (inside room 68 since 418) when the session ended: redo it
   up to 2400 (a higher `-Secs`: the trace there is huge; or `-DebugLevel 1` for the screens
   only) and add it to `tools/snm_regress.sh`. Then a run with the arrows: check how the
   oracle sends the special keys (`key N` = ScummVM keycode) and how our engine receives them
   (331/333).
3. **The Mystery Vortex** (s11 → 36-40) and Frog Rock (s12 → 41) with the clicks: the heavy
   scenes not yet tried with input.
4. Left open: on the landing (room 8, `build/oracle/office3.in`) the clicks on the stairs
   (object 82, verb 7 → room 9) do not go down after the bullets cutscene with Bosco
   (rounds 1714-1817; the user confirms that afterwards one goes down). With the saves it
   blocks nothing, but it is a clue to understand (the verb after the room change? a click to
   repeat?).
5. The pad (to be discussed with the user): ESC required on some screens, the two mouse
   buttons, the arrows and Highway Surfin''s `q`.

Commands of this session's runs (round oracle, with trace and screens; `-DebugLevel 1` when the
screens are enough: without the trace it runs ~2× faster; two oracles at once slow each other
down):
```
powershell -File tools\oracle_scummvm.ps1 -Secs 1800 -Tag snm_office1 -GameDir "<game folder>" -GameId samnmax -Extra CD -ScummVM <scummvm-snm-dbg>\scummvm.exe -Enhancements 1 -Music adlib -SpeechMute -ImuseRounds -Rounds 3000 -InputFile build\oracle\office1.in -Offscreen -Dump "1600,2000"
build\pc\scumm_pc.exe "<game folder>" 3000 --soundcard 3 --debugmode 1 --input build\oracle\office1.in --sccrc --palcrc --curcrc > build\pc\office1.txt
python tools\screen_cmp.py build\oracle\snm_office1.out build\pc\office1.txt
python tools\trace_cmp.py build\oracle\snm_office1.out build\pc\office1.txt --vars
```
There is only one oracle, `scummvm.exe` (with the `cur` line, the real mouse ignored in round
runs); `scummvm_cur.exe` is an old copy, not to be used.

## Session 9: what was done (2026-12-02, afternoon)

**Room 37's profile on hardware** (`JMI_PCPROF=1 JMI_PPROOM=37 JMI_PPDELTA=6 JMI_TRACE=0
JMI_INPUT=build/oracle/s11v.in JMI_LOADAT=1 JMI_LOADSAVE=11 JMI_TIMEREP=14`,
`tests/h1/h1d_com8_2026-12-02_pp37.log`, symbols in `build/snm/pp37_syms`): **~57 % of the 68000
is the interpreter** (`executeScript` 12.6, `opcodes_execute_v6` 12.3, the trampoline
`opcodes_execute` 8.3, `push`/`pop`/`readVar`/`writeVar`/`fetchScriptWord*` ~20); costumes ~9,
`jag_gfx.c` ~7. On the PC room 37 runs **511 opcodes a round** (local script 200 alone 244):
`pushWordVar` 146, `pushWord` 75, `writeWordVar` 55, `ifNot` 54, then jumps and comparisons. The
cost was the overhead: v6 opened a 140-byte frame and saved 3 registers on every opcode, and each
went through 3-4 calls. Count per round: `scumm_pc`'s `--frames` + a script that counts the
`Script` lines between two `FRAME`s.

**`executeScript_v6`** (`csrc/scumm/script.c`): the script pointer and the VM stack in
registers; inline push/pushVar/write, dup/not/pop/abs, arithmetic and comparisons,
if/ifNot/jump, inc/dec of variables; every other opcode, and any of these headed for an error
(stack out of bounds, division by zero) or for SnM's tweak on `jump` (offset 1), goes to
`opcodes_execute_v6` as before **without consuming anything**. The same trace lines (so the trace
on hardware checks the new path). `didexec` written on entry and after every generic opcode (the
inline opcodes do not change the slot).

**The entry into room 37** (`JMI_PPENTRY=1` now honours `JMI_PPROOM`; `_pp37e.log`): 5.5 s with
the profiler, **`setShadowPalette` 44 %** (2.4 s): two calls (`rgb 100 100 100`, 0-255 against
16-255; `rgb 80 80 255`, 192-254), ~76 thousand comparisons at ~420 cycles. Now bucketed by
6-bit red, searched outward from the target's red while the red distance ≤ the best sum (beyond
that nothing wins or ties); on an equal sum the lowest index, as the scan's strict `<`. Against
the linear scan: **200 000 random cases (28.5 million colours), 0 different** (palettes with many
duplicates, scales 0/255/300/negative, empty ranges).

**On hardware, `SNM_V6B.jcd`** (s11v, 1400 trace rounds + 1400 timed;
`tests/h1/h1d_com8_2026-12-02_v6b.log`): trace 1955 checkpoints of 1955 (500 310 lines),
palette 585, screens 1269, fb 1246, bb 539, z 222, cursor 26: **all equal to the PC**.
Reference: `scumm_pc "<game folder>" 1400 --soundcard 0 --debugmode 1 --cd build/snm/cd
--heap 587 --load-at 1 build/snm/cd_saves/s11.sav --input build/oracle/s11v.in`
(**`--soundcard 0`**: the check builds run without AdLib; with 3 the trace diverges right after
the load). PC: SnM 19 of 19, FOA 6 of 6.

| room | session 8 | session 9 |
|---|---|---|
| 11 Snuckey's | 3415-3429 (109 %) | **1626 (52 %)** |
| 10 the map | 3516 (112 %) | **~2920 (93 %)** |
| 36 the car park | 3581-3643 (114-116 %) | **2169-2657 (69-85 %)** |
| **37 the Escher room** | **4685-5025 (149-160 %)** | **2889-3004 (92-96 %)** |
| entry into 37 | 150 117 (4.8 s) | **81 214 (2.6 s)** |
| entry into 40 | 65 869 (2.1 s) | 61 214 (1.9 s) |

**Timings with the new interpreter, golf and Bumpusville** (`SNM_T10.jcd`, `SNM_T13.jcd`: the
timed phase only, `JMI_TRACE=0 JMI_TIMEREP=24`; `_t10.log`, `_t13.log`):
- **golf, room 25: 3465-3816 hl (110-121 %), as in session 7**: ~50 opcodes a round, the
  interpreter does not matter here. **The GPU is 64-75 % busy**: `paintCel` on the GPU has
  ~25-35 % of headroom, to keep in mind for the design;
- **Bumpusville 42: 1390-1788 (44-57 %; was 65-80 %), 43: 1071-1795 (34-57 %; was 61-91 %)**;
  entry into 43 55 857 (1.8 s); the peak halfway through 43 (round ~1400) now 30 345 (was
  63 404).

**Workflow** (two runs lost today): do not stop the listener or write to the SD card without
asking the user (a run may already have started); after a `Stop-Process` of the listener, COM8
can stay denied ("Access denied") for minutes: check that the log is receiving within the first
minute.

**P5, step 1: the speech logic** (evening; the user's decisions: **voice + subtitles** as the
default mode, yes to the oracle patch). Where speech touches the state in ScummVM (v6): the end
of a line (`processSfxQueues`: the mixer has finished and, with subtitles, `_talkDelay` is 0 too
→ `stopTalk`), the lips (`_curSoundPos`, a 60 Hz timer, against the VCTL's sync times, +10 in
v6 → `runActorTalkScript` start/stop), `CHARSET_1` (when a message is finished, `stopTalk` only
without voice), the music ducked (`speechIsPlaying` in iMUSE). And: **with text only, ScummVM
does not even play the sound effects of MONSTER.SOU** (which do not touch the logic).
- **The rule** (oracle, PC, Jaguar): the voice timer advances by the round's jiffies (`delta`)
  before every round, before the music's ticks; the voice is finished when it reaches the length
  in the VOC header, ⌈samples × 60 × (256 − tc) / 1 000 000⌉ jiffies. MONSTER.SOU (GOG,
  200 MB): 3186 VCTL voices, each one VOC block tc 211 (22 222 Hz), 8 bit.
- **The oracle**: `oracle_speech_rounds` (`-SpeechRounds` of `oracle_scummvm.ps1`;
  `tools/scummvm_snm.patch` regenerated by `git diff` of `refs/scummvm-snm-src`), line `SPEECH
  start OFF samples N len J`. Two runs in parallel identical (the IMUSE lines too; only the
  pointers of `getResourceAddress` and the mixer's messages differ). The oracle build must be
  made from the MSYS2 shell: MSYS2's `bash.exe -lc` with `MSYSTEM=UCRT64` (from Git Bash,
  MSYS2's `make` loses TMP: "Cannot create temporary file in C:\WINDOWS\").
- **The engine** (`sound.c` at the bottom, `text.c`): `sound_talkSound`, `startTalkSound`,
  `processSfxQueues` (now inside `sound_process` = `processSound`: end of round,
  `soundKludge(-1)`, SnM's startScene), `sound_stopTalk` in `stopTalk`, code 10,
  `debugMessage` (sound effects, channel `VAR_V6_SOUNDMODE`), the '.' key, no printing of a
  voiced message without subtitles. Platform: `plat_readSou` (the PC from
  `GAME_DIR/MONSTER.SOU`), `plat_talkStart/Stop`, `plat_sfxStart`, `plat_sfxFinished` (the PC
  plays nothing, for now); `sound_speechTick` in the PC's and the Jaguar's loops. **The Jaguar:
  `g.voiceMode = 2`** (before it stayed 0, "voice only", harmless while nothing started) and
  stubs until MONSTER.SOU is on the disc.
- **`sp_office1`** (intro + office, 1500 rounds, `--voicemode 1`, 21 lines spoken): trace
  105 824 lines, screens 1039, palette 615, cursor **identical to the oracle**; it diverges from
  text only at line 43 642 (an `o6_wait`): the lines now end with the voice. In
  `snm_regress.sh`. Text only: 19 of 19 as before. FOA's blob: 263 712 of 270 336.
- **Aside, found along the way**: the OPL writes of the PC and the oracle **do not match even
  with text only** (the first note: ScummVM's `40 b0` against our `40 B3`; and the tick base
  1461/1443 against 1408). SnM's music was compared only at the level of iMUSE calls
  (session 2): a thread to pull separately (a different volume or attack level?).

## Session 8: what was done (2026-12-01, evening)

**On hardware, from saves** (all with trace, palette, screens, fb, bb, z, cursor equal to the
PC; reference `scumm_pc ... --cd build/snm/cd --heap 587 --load-at 1 build/snm/cd_saves/sNN.sav
[--input ...]`; logs `tests/h1/h1d_com8_2026-12-01_*.log`):
- **Bumpusville** (`s13a`, 2400 rounds, rooms 42 and 43): 572 169 lines, palette 922, screens
  994, bb/z 40, cursor 33; 46 CD reads. Save 13 is in 42, 43 arrives at round 916;
- **Snuckey's, the inside** (`s11` without input, 800 rounds; save 11 is in **room 11**, not in
  the Vortex): 240 278 lines, screens 484;
- **room 27** (`s12`, 800 rounds): 80 697 lines, palette 210, screens 658;
- **the Mystery Vortex** (`s11v`, new, `build/oracle/s11v.in`, routed with the user): from
  Snuckey's WALK to the door (12), USE on the DeSoto (**four right-clicks**: eye, hand = PICK UP,
  mouth, hand with the green balloon = USE, finger = WALK) → the map (10, round 239) → the spiral
  (36, round 464) → the door in the cave (37, the Escher room, round 826) → the shop's door
  (40, the upside-down museum, round 1364). ScummVM and the PC identical (`hv_s11v`, 555 703
  lines; in `snm_regress.sh`); the cache works here: peak 560 KB, 14 expiries, 56 reads.
  On hardware: 574 641 lines, palette 1585, screens 2269, fb 2246, bb 1539, z 1222, cursor 29.

**Two fixes found through the Vortex**:
- `_shadowMode & 0x20` (the Escher room): every coloured pixel of the cel becomes
  `shadowTable[*dst]`; the Jaguar sends the cel with a palette of 13s and the table (`gq_cel`'s
  v5 shadow already does exactly this): no new code on the GPU;
- **the Jaguar's back buffer with ScummVM's layout**: pitch 320 (+4 lines), the wide room
  wrapping into the next line, as `FRONTBUF` and `MASKBUF` already did. Before, it had the room's
  pitch: from round 1180 (the camera at the far right) 2 pixels differed in strip 59 of room 37,
  codec 127 transparent (TRNS 5): the unwritten pixel showed what strip 19 had written 320
  pixels to the left, one line below (`0x18`, `0x12`). This also applies to FOA (same layout in
  ScummVM): **FOA to retest from the cartridge on hardware**.

**Tools**: `JMI_TIMEREP=N` (the timed phase, N reports of 100 rounds; before, fixed at 4);
`JMI_DUMPAT=N` (at the end of round N the system screen and the bb's window over COM8, lines
`Ds`/`Db`) + `tools/dump_cmp.py LOG PC.pgm` (against `scumm_pc --ppm DIR --ppm-idx`);
`gpu_strip_check.py --shift S` (the image shifted by S bytes, as in a cache block);
`room_objs.py N [--cam X]` to choose the clicks. The COM8 listener (a scratch `listen.sh`) stops
by itself on "back to the GameDrive"/FATAL/HALT. Three `.jcd`s written to the SD card together:
the user launches them one after the other; after a CD title the USB sometimes needs a power
cycle.

**The timings** (timed phase, budget 3144 hl at delta 6):

| room | mean hl a round | % budget | entry (worst round) |
|---|---|---|---|
| 42 Bumpusville | 2043-2513 | 65-80 % | (from the save) |
| 43 Bumpusville | 1904-2875 | 61-91 % | 62 333 (2.0 s); another peak 63 404 at round ~1400 |
| 27 | 1101-1290 | 35-41 % | – |
| 11 Snuckey's (standing still) | 3415-3429 | **109 %** | – |
| 10 the map | 3516 | **112 %** | 30 375 (1.0 s) |
| 36 the Vortex car park | 3581-3643 | **114-116 %** | 59 870 (1.9 s) |
| **37 the Escher room** | **4685-5025** | **149-160 %** | **150 117 (4.8 s)** |
| 40 the upside-down museum | 2168-2241 | 69-71 % | 65 869 (2.1 s) |

Room 37 is the slowest room seen so far, and it is the **68000**: GPU only 15-20 % busy, 5-6
cels a round (3-4 scaled: Sam and Max are rescaled every round even when standing still, the
user), 15-30 KB of blits; **~575 opcodes a round** in the PC's trace (310 thousand lines in 538
rounds; Bumpusville ~240, golf ~50): the room's animated objects are scripts. Room 36 instead has
the GPU at 47-50 % (~54 KB a round of background and update). Snuckey's has 9 cels and 5
background strips a round.

## Session 7: what was done (2026-11-30, afternoon and evening)

**The golf, room 25** (sampling profiler, `JMI_PCPROF=1 JMI_PPROOM=25 JMI_TRACE=0
JMI_INPUT=build/oracle/s10a.in JMI_LOADAT=1 JMI_LOADSAVE=10`; `tests/h1/h1d_com8_2026-11-30_pp25*.log`):
- **~60% of the 68000 in the costumes**: `plat_drawCel` 17%, `actor_drawCostume` 17%, the usage
  bits ~12%, `resetActorBgs` ~5%. On the PC (temporary counters) every round **11.4 actors
  drawn, 37 limbs, 30 cels**.
- **The 68000 on hardware costs ~100 clk an instruction** in this code: every word read,
  written or fetched is a DRAM access (~10 clk on its own, and the 68000 runs at 13-37% when the
  GPU uses the DRAM: KB `tests/results/2026-11-22/RISULTATI.md`, T-MEM-13). The gain comes from
  removing instructions and accesses, not from looking for a hot loop (the cost is spread over
  the whole function).
- **Diagnostic `JMI_CELSKIP=1`** (the GPU skips the cels, the picture is wrong): room 25 only
  drops to 3365-3629 hl. The cels' DRAM traffic weighs ~12% on the 68000; the rest is C.
- Done (exact, commit `e053864`): the shadow table compared **once per pass** of
  `processActors` (`CelDraw.pass`, `costume_beginPass`), colour 13 looked up once per actor
  (`CelDraw.palShadow`); the cel's palette by pointer and 8 stores in the block; `rd16` inline;
  the usage bits in `markRectAsDirty` with one OR per strip; `resetActorBgs` with pointers;
  SnM's actor order with an insertion sort (keys (y, number) all different: the same order as
  the double loop); the renderer's state from a pointer in a register (little).
- **Result** (`_s10c`, `_s10d`, without profiler): room 25 **3504-3803 hl** (was 4333-4730),
  i.e. 111-121% of the budget. GPU 64-69% busy.

**The room entries** (`JMI_PPENTRY=1`: the profiler counts only from `startScene` to the end of
that round; `_ppent*.log`). The entry into the golf was 2.2 s of waiting for the CD, 0.76 s of
`memset`, 0.53 `heap_create`, 0.44 `resIter_next`:
- **the scripts' loads (`SO_LOAD_SCRIPT/COSTUME/ROOM`) read nothing**: the block is read where
  it is needed (`res_get`). The golf's entry script "loaded" 851 KB of costumes into a cache of
  587: read, expired, read again. s10a: **76 reads / 1.18 MB instead of 136 / 2.35**, entry
  320 KB instead of 851; office1 1.10 MB instead of 1.95; no round worse (`CDSIM_LOG=1 scumm_pc
  --cd ... --frames`: every read on the PC). Reading only what fits without expiring was worse
  (1.81 MB). The reads are not in ScummVM's trace and no script asks whether a block is loaded:
  the logic does not change;
- `heap_createFill`: a block that the disc fills is not zeroed (only the margin at the tail);
- `rd16`, `rd32`, `rd32be` inline, on the 68000 a `move` at an even address;
- **entry into the golf: 94 340 hl (3.0 s; was 186 030, 5.9 s)**; `cd trace` of the s10a run 80
  reads, 1137 KB (was 137, 2077).

**BOMP on the GPU** (commit `5244a9e`): in all runs SnM uses only BOMPs 256×136 unscaled and
48×48 at scales 255/225/180/128, shadow 0, rounds 46-124 of the intro. `gfx.c`: `bomp_lines` (the
lines' path: y scaling, clipping, `setupBompScale`) + `bomp_drawLine` (the line as in
bomp.cpp: the PC and the shadows). The Jaguar queues one line per command (`GQ_BOMP`,
`src/gpu_room.s gq_bomp`: the runs with `loadb`, x scaling, 255 transparent, end at clipRight;
the scale tables in a ring of 8). **No `btst` on the GPU** (never seen working, KB hw/06) and
the colour register read before every `loadb` (TOM 13). **208 bytes** remain free in the GPU's
RAM. Intro, 900 rounds (`_bomp2.log`): **trace 270 checkpoints, palette 824, fb 535, screens
621, bb 113, z 61: all equal to the PC**; room 1 at **6492 hl a round** (was 25 835).

**The session's checks on hardware**: golf s10a 2400 rounds (`_s10c`, `_s10d`: trace 450
checkpoints, palette 1768, fb 1636, screens 1633, bb 11, z 10, cursor 25), FOA from the
cartridge 685 rounds (`tests/h1/h1d_foa_cart_2026-11-30.log`, before the lazy loads), intro 900
rounds. PC: SnM 19 of 19, FOA 7 of 7 after every step.

**Tools**: `pcprof.py` takes only the code labels from `main.lst` (`WID4`, an EQU, covered
`cd_read`'s wait loop); `pcprof.py` wants the files from the same build as the log (`--syms DIR`
to keep them). The COM8 listener (`jaggd.py listen` in a reconnect loop): stop it yourself at
the end of the run and restart it if the log does not grow for 30 s; a loop left alive grabs the
port from the next run (twice today), and once the port died without an error (round 71 of the
intro, the Jaguar went on).

## Session 6: what was done (2026-11-30)

**Saves on the CD title** (feasibility §3: from the cache):
- `saveload.c` packs and unpacks the zeros **while it serialises** (`Ser.pk`: `put`/`get` on
  the "JMIZ" stream; on save two passes, one that counts, one that writes): no more buffer for
  the unrolled state, which in Sam & Max reaches **147 KB** (more than `SAVE_RAW`'s 128; packed
  39-59 KB). The format is the same: the 12 converted saves come out identical to the byte.
  `scumm_save(out, max)`, `scumm_load(in, len)`, `scumm_saveSize()` (a bound: +8 bytes, the size
  in the header changes the zeros); `pack_check` walks the stream before touching the state (a
  truncated file is "not a save", the game continues).
- `SAVE_RAW` gone from the map (FOA gains 128 KB of DRAM). On the CD title the packed buffer is a
  cache block for the duration of the call: `heap_scratch(n)` / `heap_scratchFree()` (type
  `RT_SCRATCH`, pinned, neither dynamic nor cached: never saved, never expired). `scumm_pc --cd`
  does the same.
- **Test saves on the disc**: `tools/snm_cd.py` puts `build/snm/cd_saves/sNN.sav` (our format)
  in file 2 of the data track, at NN × 256 KB; `JMI_LOADSAVE=NN JMI_LOADAT=1` loads it at round 1
  (trace phase **and** timed phase). The `.sav`s: `scumm_pc ... --scummvm-save build/svm/sNN.raw
  --save-at 1 OUT`. The PC's reference: `scumm_pc ... --cd build/snm/cd --heap 586 --load-at 1
  build/snm/cd_saves/sNN.sav --input ...` (from round 2 identical to the run from
  `--scummvm-save`, and so to the oracle).
- PC: 19 runs of 19 from the simulated CD; save-and-reload halfway through a run identical at 6
  points (World of Fish, Bumpusville, golf) with the 587 KB cache.

**On hardware, World of Fish** (`tests/h1/h1d_com8_2026-11-30_s07b.log`, `JMI_TRACE=2200
JMI_INPUT=build/oracle/s07a.in JMI_LOADAT=1 JMI_LOADSAVE=7`): the first run (`_s07a.log`)
identical up to round 30, then `FATAL: dbDrawMaskOnAll`; written (`plat_drawBitmap`: the
object's ZP01 queued as `GQ_MASK` on all planes, 0 included, as ScummVM). The second:
**trace 686 checkpoints / 175 481 lines, palette 1233, screens 1261, front buffer 1260, room
buffer 26, z-planes 19, cursor 53: all equal to the PC**; 48 CD reads, 0 retries. Timed phase
in room 35: **1755-1790 hl a round against 3144** (56%), the worst 3008, GPU 22-28%, 0 lines
lost by the OP: World of Fish runs in real time.

**The load time** (profiler only inside `load_disc`, `JMI_PCPROF=1 JMI_TRACE=0`;
`tests/h1/h1d_com8_2026-11-30_prof*.log`): 5.6 s → 5.1 → **3.8 s** (119 624 hl; the CD read
0.22 s). Removed the file's CRC from the log (0.65 s); `get`/`put` on local variables; inline
shortcuts in `ser_int` (a field inside a run of zeros, or of literal bytes); `ser_arr` for
`SER_ARR` (the elements inside a run of zeros with one `memset`): the calls to `ser_int` per load
from 18 355 to 11 664. **The limit is the 68000**: ~900 cycles a field (contended bus), ~10 µs a
byte in the copy loops. To get below ~2 s needs a block format (the structures copied whole, in
big endian on the Jaguar) or the fields grouped.

**On hardware, the golf** (`JMI_TRACE=2400 JMI_INPUT=build/oracle/s10a.in JMI_LOADAT=1
JMI_LOADSAVE=10`; the PC at 586 KB: peak 570 KB, 85 expiries, 1.48 MB expired, 136 reads): the
first run (`_s10a.log`) identical up to round 1780 (308 checkpoints, palette 1304, screens
1346, fb 1349, cursor 24), then `FATAL: useIm01Cursor` (the bucket of balls as the cursor,
round 1761). Written: the GPU decodes the IM01's strips (`GQ_STRIP`, no copy to the front) into
the `CURSORn` that is neither shown nor passed, over a fill of 0xFF, then copied into the
cursor. The second (`_s10b.log`, `JMI_CHECKFROM=1700`): **trace 450 checkpoints / 115 028
lines; from round 1700 palette 525, screens 329, fb 329, room buffer 3, z-planes 3, cursor 10
(the bucket included): all equal to the PC**; 137 CD reads, 2 MB, 0 retries. The load of save
10: 104 912 hl (3.3 s). The run's last click is at round 1762: after it, the scene waits (the
user saw it as "stuck").

**Ready, not yet seen on hardware** (built into the runs after World of Fish):
- **the cursors' black**: on the hand-over to the OP the image's 0 becomes another CLUT index
  with the same RGB16 colour (`cur_black`: 86 of SnM's 87 palettes have one; the second of room
  7 does not: the nearest), 0xFF becomes 0; the 68000 does the copy, only when the image changes
  or (if it has black) the palette; on the other hand-overs the buffer stays;
- **P4 stubs**: `plat_virtPixel`, `plat_readVirtScreen` (after `gq_drain`, from
  `FRONTBUF`/`TEXTVS`...), `plat_clearCharsetMask` (a fill of plane 0 in the queue). (Before,
  `readVirtScreen` and `useIm01Cursor` silently gave a transparent cursor.)

## Session 4: what was done (2026-11-28, evening)

**Sam & Max regression in one command: `sh tools/snm_regress.sh [HEAP_KB]`** (all the oracle
runs in `build/oracle` against `scumm_pc`; the save `.raw` files in `build/svm` come from
`python tools/scummvm_save.py raw`). **Today 19 runs of 19 identical** with 765 KB.

1. **Runs with clicks in the heavy scenes, from saves** (input files in `build/oracle/`,
   oracle `hv_sNNa`):
   - `s07a.in`, World of Fish (35): inventory, look, pick up, the dialogue with the fisherman
     (icons at the bottom): **2200 rounds identical** after one fix (below);
   - `s13a.in`, Bumpusville (42) → the living room (43) with the robot vacuum cleaner: **2400 rounds,
     570 156 lines identical** after the second fix;
   - `s10a.in`, the golf course (24 → 25): the brawl, Max thrown into the air, the alligators:
     **2400 rounds identical**;
   - to choose the clicks: `python tools/room_objs.py ROOM --cam X` (the named objects, their
     verbs and on-screen centre; the camera from `scumm_pc --state`), then `scumm_pc --ppm`.
   - **The interface, corrected**: in the inventory the top row is eye (62,35) = look,
     fist (100,35), mouth (137,35) = talk, **green balloon (180,35) = Use** (the user),
     box (220,35) = close; a chosen icon leaves the inventory open.
   - The two fixes found:
     - **the text outline colour**: from v5 on, ScummVM copies `_charsetData[charset]` into the
       colour map at every text (`displayDialog`, `drawString`, escape 14); charset 2, used by
       the descriptions, has an all-zero map: black outline (the user confirms), ours was green;
     - **the text speed after a load**: ScummVM's `syncSoundSettings` rewrites
       `VAR_CHARINC = 9 - talkspeed` (without the key: 6, so 3) over the save's value; the user
       had changed the speed during the play (s04, s05, s13, s14 have 5).
       `scumm_pc --talkspeed N` (default 6) applies it after a save is imported.
2. **Highway Surfin' (68) does not use kernel 211** (no call anywhere in `SAMNMAX.001`;
   ScummVM's comment was misleading). It is reached from s13: Use on the car (272,104) → map
   (room 10) → (80,155). The room's verb script (`LSCR 202`) receives **events**:
   left click = jump (`var158`), right = steer (script 207), keys 331/333 (arrows) =
   steer, 338 = jump, 113 `q` = quit. Without input the minigame runs by itself for ~1580
   rounds and returns to the map. Run `s13b.in` (clicks during the surfing) against the oracle
   `hv_s13b`: see "Next session" below.
   - **For the pad (to be discussed with the user)**: needed are ESC (some screens require it),
     Highway Surfin''s arrows and `q`, the two mouse buttons. The arrows: our engine wants them
     as 331/333; the oracle's `key N` sends ScummVM's keycode (to be verified).
3. **ScummVM saves in our format** (for the Jaguar): `scumm_pc --scummvm-save X
   --save-at 1 OUT` then `--load OUT 1`: **12 of 12 resume identical** (s04: only the screen
   of rounds 1-2, the full redraw of the load shows the animated flags one round early).
   Format now version 6, 39-59 KB compressed (before: 18-20): it holds the copies of the
   flobjects (their images) and of the inventory, as in ScummVM (which saves 11-16 KB of them).
   **Fallback if the Memory Track gets tight**: the flobjects can be rebuilt from their room at
   load time (`flobRoom` is saved) instead of being saved.
4. **P3, the resource cache (`csrc/scumm/heap.c`, `res.c`)**, modelled on ScummVM's
   `ResourceManager`, enabled for v6 (`g.resCache`; FOA and MI1 read in place):
   - **dynamic** (saved, never expired): arrays, OBCD copies of the inventory (rtInventory),
     the flobjects' FLOB (8 bytes + OBCD + OBIM), verb images (rtVerb), new names
     (rtObjectName). Before, they were pointers into the image: with the cache a room can
     disappear;
   - **cached** (rooms, scripts, costumes, sounds, charsets): `res_get` loads them
     (`plat_readResource`: on the PC a copy from the image, on the Jaguar it will be the CD) and
     expires them **LRU** (one use stamp per resource: ScummVM's counters in a full heap were
     all at 1 and the cache "thrashed", 1500 reads in 800 rounds);
   - **never expired**: in use (`scumm_resInUse` = `isResourceInUse`: current room, running
     script, costume of an actor in the room, sound playing or queued, current charset) and
     pinned (`heap_pin`: a room while a piece of it is being copied; the charsets forever);
   - **script locking is a preference**: locked ones go last; script `load`, `nuke` and `lock`
     now reach the cache;
   - the box matrix copied into RAM (`BOX_MATRIX_SIZE` 4096: MI1 39 exceeds 2000);
   - on the PC freed memory is filled with `$A5` (`HEAP_POISON`), `--heap KB`, `--heapstats`;
   - on the Jaguar `plat_heapFreed` waits for the GPU (`gq_drain`) before reusing a block.
   - **Measurements**: with 765 KB the runs load 15-130 blocks and expire almost nothing, except
     the golf course (peak 761 KB: the rooms lock a lot). With 400-420 KB the introduction, the
     office and the golf course expire 100-200 blocks onto poisoned memory and **stay
     identical**. 300 KB is not enough: room 35 + three big costumes + the 65 KB of room 94
     (icons), fragmented. **Margin on the Jaguar: ~1.8×.**

## Session 3: what was done (P4 on the PC)

The method: the oracle with `-Rounds N -Dump "R,..."` (the `sc`/`pal` hashes every round, the
PPM frames of those rounds) against `scumm_pc --sccrc --palcrc`, `tools/screen_cmp.py`; at the
first differing round, the two frames side by side. New: `scumm_pc --ppm-idx` also saves the
indices (a fade with a black palette hides what the hash sees).

The differences found, in order (each one moves the first differing round further on):
1. **v6 has no lights**: `isLightOn` read `VAR(9)`, which in v6 is `VAR_V6_SOUNDMODE`; the
   back buffer never reached the front buffer. Now `getCurrentLights()` (on the Jaguar too).
2. **The blast objects** (the flying LucasArts logos): `enqueueObject` (kernel 118/119,
   `o6_drawBlastObject`), drawn before `drawDirtyScreenParts` and removed right after
   (the strips restored, `USAGE_BIT_RESTORED`); `drawBomp` with scaling
   (`bigCostumeScaleTable`, now in `costume.c`) and shadows 0/1 (3 stops: not seen).
3. **Costumes `0x60`/`0x61`**: two bytes before the cel's pixels, which can point to the
   pixels of another cel (the introduction's scientist was misplaced and dirty).
4. **Sam & Max's objects in forward order** (1 → n, without the state test outside
   `drawRoomObject`); `dbDrawMaskOnAll` for class 22 (`IgnoreBoxes`).
5. **Strings from arrays** (`getString(var)`, escape 7): in v6 the variable holds an array,
   and its data are printed. The titles on the road (script 121) were empty.

Then, without waiting for a differing round:
- **cursors from images**: `setCursorFromImg` (BOMP of room 93: the verbs; SMAP strips of
  94: the inventory icons, `useIm01Cursor`), `setCursorHotspot`, `setCursorTransparency`,
  `grabCursor`. The cursor buffer is 1 KB (ScummVM: 8 KB; Sam & Max's cursors are at most
  32×32 or 40×24);
- `getPixel` (`o6_getPixel` and kernel 113, with ScummVM's bounds check): **script 39 (the
  screen saver) now runs**; 30 000 rounds without stopping;
- `stampObject`, `clearCharsetMask` (clears plane 0 of the mask), the costumes' `0x20` shadow
  (every pixel from the shadow table);
- a single-buffer `drawBitmap` without `xstart` (`getBasePtr`, as in ScummVM);
- the Sam & Max cases of §1 of [scummvm_samnmax.md](scummvm_samnmax.md) that were missing:
  the stable sort of the actors, every click to the scene (`kSceneClickArea`),
  `kBoxIgnoreScale`, the shadow table reset to identity, the sound queue between the exit
  script and the entry script;
- `_saveSound` decides whether the music goes into a temporary state (ScummVM saves neither
  `_curActor` nor `_curVerb`: they stay in memory, as with us).

**On the Jaguar these are stubs or stops for now** (P4 on hardware): `plat_drawBomp`,
`plat_useIm01Cursor`, `plat_readVirtScreen`, `plat_virtPixel` (stops), `plat_clearCharsetMask`,
`dbDrawMaskOnAll` (stops), the `0x20` shadow (stops), the cursor larger than 16×16 (the OP's
sprite; stops). The fixes in the common code (lights, `0x60`, order, strings) apply there too.

Read first: `PROMPT_INIZIALE.md`, then `docs/feasibility.md` (§3 the DRAM budget, §4 the
`.jcd`, §8 the risks, §10 the plan, §11 the decisions), then this file.

## Session 2: what was done

1. **The repository** (git, branch `main`):
   - FOA's engine copied from the FOA port's repository (jag-indianajonesfoa) as it was on
     2026-11-27 (`csrc/`, `src/`, `tools/`, `build.bat`, `.gitattributes`, `COPYING`,
     `COPYING.LGPL`, `LICENSE`); not `include/`: it is all generated (`memory_map.py`,
     `opl2.py`);
   - `README.md` (the `LICENSE` cites it), `local.ini.example` with `SNM_DIR`, `SNM_CD`, `KB`,
     `SCUMMVM_SNM`;
   - `.gitignore`: the data by folder and by extension, plus FOA's generated files. Checked
     with `git check-ignore` before the first commit.
2. **The heap oracle**:
   - a separate ScummVM clone, so as not to touch FOA's:
     - sources: f0e3f05 with FOA's patch, plus `tools/scummvm_snm.patch`;
     - a separate build (`build.sh` inside it, MSYS2 UCRT64);
   - the patch prints:
     - `res+`/`res-` for every resource created or freed, `exp` for every expiry;
     - after every round a `heap` line: total, peak within the round, screens (`rtBuffer`),
       non-reloadable resources, reloadable ones, and reloadable ones locked or in use;
     - `oracle_heap_max`/`_min` change the thresholds;
   - `tools/oracle_scummvm.ps1`, new options:
     - `-Heap`, `-HeapMax`, `-HeapMin`;
     - `-SaveDir`/`-LoadSlot`: starts from a save, **copied** and renamed `oracle.sNN`;
     - `-Enhancements` (Sam & Max: 1), `-DebugLevel`;
     - `-SpeechMute`: repeatable runs, because the line ends with the text;
   - `tools/heap_report.py`: room by room, the heap peak without the screens, the "floor"
     (locked + in use + dynamic), the loads and the reloads;
   - `tools/clicks.py`: abbreviated clicks → oracle input file.
3. **The first measurements** (see below).
4. **The v6 reader** `tools/v6jag.py`:
   - `index`: MAXS, AARY (16 global arrays), directories;
   - `list`: every resource;
   - `check`: the sizes against the oracle's `res+`. **All equal** over 5 runs:
     rooms, scripts, costumes and charsets are the whole block, a sound is the content of
     its `SOUN` (-8 bytes).
5. **`scumm_pc` boots Sam & Max**:
   - `gameSamnmax` (v6) and `image_v6`, on top of the v5 containers;
   - `NUM_COSTUMES` 352;
   - the VM stack at 256 with ScummVM's checks;
   - `readVar`'s `0x2000` indirection only up to v5;
   - `gen_opcodes.py` also generates the v6 table (`opcodes_v6_gen.h`, 160 opcodes);
   - `ops_v6.c` has the four pushes.

   The boot does `runScript(1)`, `pushWord`, then stops on `o6_cursorCommand`: **lines
   identical to ScummVM's trace**. The regression stays clean: FOA 7 of 7, MI1 99 of 99.
6. **The `GID_SAMNMAX` cases**: [scummvm_samnmax.md](scummvm_samnmax.md). There are 65 and
   **only one** fix unblocks the game, so the Sam & Max oracle runs with
   `enhancements=1`.

## The working-set measurements (risk 1)

**The finding: the entry scripts of the heavy rooms lock all of the room's costumes in memory**
(`lockCostume` + `loadCostume`, counted over the branches of each room's `ENCD`):

| room | locked on entry |
|---|---|
| 35 World of Fish | **690 KB**, 29 costumes, always |
| 54 hot tub | 30 KB + 409 or 440 KB, depending on where you come from (`var166 == 56`) |
| 47 the menagerie | 312 KB + 203 KB conditionally |
| 25 golf course | 273 KB + 205 KB conditionally |

- With Sam, Max, the room and the icons (room 94), room 35 exceeds the ~765 KB of feasibility §3,
  **if locking is a constraint**, as in ScummVM, which never expires a locked resource and
  meanwhile overshoots its 550 KB threshold.
- **But the game says it is playable from 500 KB of heap** (room 1, local script 5: < 500
  "Unplayable", < 1024 "Ugly"). So the original interpreter must treat locking as a
  preference. **Open question**: it can be checked with `SAMNMAX.EXE` in DOSBox with little
  memory, or from the disassembly.
- **What is really in use is much less.** The patch now separates "in use" (costume of an
  actor in the room, running script, the current room...) from "locked and not in use":

| run | room | with the locks | in use | ScummVM heap (without screens) |
|---|---|---|---|---|
| boot, the introduction | 2 (the scientist) | 445 KB | **174 KB** | 445 KB |
| boot | 3 | 226 KB | 83 KB | 282 KB |
| save 0 | 90 | 168 KB | | 177 KB |
| save 1, idle | **54** (hot tub, elder Bigfoot) | 294 KB | **206 KB** | 294 KB |
| save 2 | 49 (virtual reality) | 178 KB | | 178 KB |

  When a save is loaded the entry script does not run again: room 54 seen this way does not
  have its locks.
- **Consequence for P3: the cache treats `lock` as a preference.**
  - It keeps locked resources as long as there is room.
  - Under pressure it expires the unlocked ones first (LRU), then the locked ones not in use.
  - It never expires those in use.
  - What it has expired it reads again from the CD: 65 KB at most, ~0.2 s at 2x, 1.6 ms of
    seek on the GD.
  - The oracle runs must stay identical all the same, because the cache does not change the
    logic.
- **A big fixed item: room 94 stays in memory (64 KB)**, because it holds the inventory
  icons; room 93 is there too (cursors, 10 KB). In the port only the images that are needed
  can be kept.
- **The user's recorded play-through** (2026-11-28, ~1 h, `build/oracle/play1.out`; the report
  is `build/oracle/play1_report.txt`):
  - 177 room changes over 60 rooms, from the start to the end of the game;
  - including the heaviest scenes:
    - the fish cutscene (35, 73);
    - the golf course with the brawl and the alligators (25);
    - the Mystery Vortex (36-40);
    - Frog Rock (41);
    - all of Bumpusville, with Bruno and Trixie's escape (42-50);
    - the Bigfoot party and the hot tub (51-57);
    - the ending (86-89);
    - Wak-A-Rat (18 + room 19 as a resource);
    - the viewer (78 + the panorama of 31);
    - Highway Surfin' (68);
  - only Mount Rushmore with the dinosaurs and the bungee jump (58-62) is missing.

| measurement | maximum | where |
|---|---|---|
| **in use + dynamic** (the floor of a cache that treats locking as a preference) | **251 KB** | 68, Highway Surfin'; then 238 KB in 22 (the Tunnel of Love) |
| with the locks (the ScummVM-style floor) | 1 162 KB | 35, World of Fish |
| ScummVM heap without screens | 1 172 KB | 73, inside the fish |

  - Only 4 visits of 177 exceed 230 KB in use.
  - With ScummVM's 550 KB threshold: 1 977 loads (30.9 MB), of which 1 444 reloads
    (20.0 MB), in an hour. At 352 KB/s that is ~90 s of CD reading in all, and with
    ~765 KB of cache it will be less.
  - **Risk 1 closed**: the ~765 KB of feasibility §3 are enough with a 3× margin, provided
    the cache treats locking as a preference (above).
- The saves of that play-through (`oracle.s00`-`s14`: the user's 4 originals plus 11 new ones,
  in front of the scenes) are copied into `data/play1_saves/` (excluded from git). They are the
  starting points for the oracle: `-SaveDir data\play1_saves -LoadSlot N` (the files are already
  `oracle.sNN`).

Command for a recorded play-through (normal window; the saves made in the game end up in the
copy; **use a new `-Tag`**, because the `<Tag>_saves` folder is emptied at every launch):
```
powershell -File tools\oracle_scummvm.ps1 -Secs 7200 -Tag play1 -GameDir "<game folder>" -GameId samnmax -Extra CD -ScummVM <scummvm-snm build>\scummvm.exe -Enhancements 1 -DebugLevel 1 -Heap -Music adlib -SaveDir "<game folder>\saves"
python tools\heap_report.py build\oracle\play1.out
```

## P2, the v6 VM on the PC: where we are

- **Sam & Max runs like ScummVM for 12 minutes of the intro with the music: 440 082 trace
  lines identical** (`writeVar` included).
  - Oracle: `build/oracle/snm_ad12` (`-Music adlib -SpeechMute -ImuseRounds`,
    `enhancements=1`).
  - Our side: `scumm_pc ... 9000 --soundcard 3 --debugmode 1` (`--voicemode 2` is the
    default).
  - Shorter runs: `snm_ad6` (6 min, 195 166 lines), `snm_boot2` (no music, 2 min).
- **The oracle with round-based music** (`oracle_imuse_rounds`, `-ImuseRounds`):
  - the AdLib driver's timer, and so iMUSE's, fires from `go()`, `delta × 250 / 60` times per
    round executed, like `scumm_pc`'s `advance_audio`;
  - the audio thread's callbacks are discarded: a `thread_local` flag lets through only those
    from `go()`; without it, the audio thread slipped in while `go()` was firing, and the drift
    changed from run to run;
  - ~35 real callbacks remain before the first round, a constant and harmless offset;
  - so a script that waits for a beat (`soundKludge` 18, the triggers) runs identically.

  It is item 5 left open in FOA ("the oracle past the beats").
- **Done:**
  - **all 158 v6 opcodes**;
  - `kernelSetFunctions` and `kernelGetFunctions`: every case Sam & Max uses except 211 (the
    key state, Highway Surfin');
  - noir mode as in the original (`VAR(77)`, grey on `setPalColor`, `darkenPalette`,
    `copyPalColor`; switched off by a new palette);
  - `swapPalColors`, `copyPalColor`, `remapPaletteColor`, `nukeFlObjects`, `setBoxSet`;
  - the v6 verbs (`verbOps`, `saveRestoreVerbs`);
  - Sam & Max's iMUSE:
    - `_newSystem`;
    - Sam & Max's sysex (triggers, `maybe_jump` on the raw bytes);
    - `doCommand` 17/18 (`ImSetTrigger`, `ImClearTrigger`, `ImCheckTrigger`) and 0/1
      (beats, jump);
    - `musicVolumeReduction` (CD version);
    - the fallback to songs 81/82;
  - from before: the arrays, the v6 variables, 30 actors, v6 costumes, palettes and objects,
    the flobjects in place.
- **Where it stops:**
  - after ~15 minutes of play without input, script 39 asks for a screen pixel
    (`kernelGetFunctions` 113);
  - **that is P4**, the picture: the PC's reference screen has to be ScummVM's.
- **Still to do in P2:**
  - the runs with input (clicks from the oracle `oracle_input`) in the first playable room;
  - `curActor`, `curVerb`, `saveSound` in the saves;
  - `getDateTime` reads the PC's clock; the Jaguar gives a fixed date.
- The picture parts, skipped in the logic today, belong to P4:
  - image cursors, `grabCursor`;
  - `enqueueObject`/blast, `stampObject`;
  - `clearCharsetMask`, `getPixel`.

## H0 on hardware: Sam & Max read from our `.jcd` (2026-11-28, afternoon)

**Succeeded at the second launch (green border): everything the Jaguar read from the GameDrive's
CD is identical to the PC.** `python tools/mk_snm_jcd.py` builds `build/h0/H0_SNM.jcd`
(1.5 MB) with the knowledge base's bench (`tests/bench`: `mk_jcd.py`, `bench.inc`, `cd_lib.inc`,
`bench_lib.s`, `g_cdcnt.s`) and prints the expected values; the program is `tests/h0/h0_snm.s`.
Written to the SD card with `jaggd.py wf` (7 s), launched by the user from the menu, COM8 logged
with `jaggd.py listen` (logs in `tests/h0/`).
- Tracks: 3 = `'SNMI'`×16 + length + decrypted `SAMNMAX.000`; 4 = `'SNMD'`×16 + the first
  640 KB of decrypted `SAMNMAX.001` (rooms 1-3).
- Read and equal to the PC: the index (9080 bytes, CRC `70FB1728`, 30 ms), its 9 blocks, `LOFF`
  (the offsets of rooms 1-3), then **two direct reads without a marker**, room 3 and then room 2
  (backwards on the disc): the `ROOM` block found where the KB's rule says (512 bytes of zeros,
  then the data from the 512-byte block that contains the frame), sizes and CRCs equal.
- Timings: seek 1.5-2.7 ms, 68 KB in ~200 ms (2x, 352 KB/s). **For P3's cache: a room or a
  large costume (up to 65 KB) costs ~0.2 s; the seek does not count.**
- First launch: exception 3 (red border), my own bug: a long read at an odd address (the block
  after `RNAM`, 9 bytes long). On the 68000 the index blocks have to be read byte by byte.
- The logger loses COM8 when the GD goes back to the stub (`port lost`): normal.

## The click runs (session 3)

- **From boot, skipping the intro with ESC**: `100 key 27`, `400 key 27`, `702 key 27`;
  the office (room 7) from round ~800, the player has control from round 1545.
- Sam & Max's interface: the right button changes verb (walk, look, use, talk, pick up);
  the box at the bottom left (10,190) opens the inventory (room 94: at the top the verb icons,
  eye (62,35), hand (100,35), mouth (137,35), pick up (180,35), box (220,35), Max (260,35)); it
  is closed **by clicking the box at the top again** (neither the right button nor a click
  outside closes it).
- `build/oracle/office1.in`: walk, right (look), the television (a line at rounds 1731-1767),
  the picture frames, right, click. **Identical: 429 667 lines, 1888 screens.**
- `office2.in`: the inventory, the hand, the television, the inventory again, the mouth, Max.
  **Identical: 448 270 lines, 1813 screens, 18 cursor changes** (oracle `scummvm_cur.exe`).
- `office3.in`: three right clicks, the door, the landing (room 8) and its short scene. Screens
  and cursor (`-DebugLevel 1`, no trace): **identical, 1997 screens, 7 cursor changes.**
- **ScummVM's saves**: see the next section (the user said yes, 2026-11-28).

## ScummVM's saves in `scumm_pc` (session 3, afternoon)

```
python tools\scummvm_save.py data\play1_saves\oracle.s*        what they are (version, room, name)
python tools\scummvm_save.py dump FILE [--all]                  every field (version 124)
python tools\scummvm_save.py raw FILE OUT                       the serialiser's bytes, for scumm_pc
build\pc\scumm_pc.exe GAME N --soundcard 3 --debugmode 1 --scummvm-save OUT [--sccrc --palcrc --curcrc]
oracle: -SaveDir data\play1_saves -LoadSlot N -Rounds N -Music adlib -SpeechMute -ImuseRounds -Offscreen
```
- **The format** (version 124, `saveload.cpp`): gzip > `SCVM` > `THMB` > `INFO` > the
  serialiser. `scummvm_save.py dump` reads it to the last byte on all 12 saves of version 124
  (the 3 older ones, version 98, cannot be read).
- **`csrc/pc/svm_import.c`** (PC only): the fields into the engine; the copies ScummVM keeps
  (the inventory's `OBCD`, the flobjects' `FLOB`) found again in their rooms; the arrays in
  the heap; the box matrices (`rtMatrix` 1, 2) in `boxes.c`; iMUSE's block read by
  `imuse_saveLoad` itself (its fields now have ScummVM's widths: the block is ScummVM's,
  consumed exactly).
- **Like ScummVM's `--save-slot`**: no boot script, the load before round 0, the post-load
  script (`VAR 62`) at the first round; the saved mouse is **not** restored (with the original
  GUI, the default, it stays where `resetScumm` put it: 104,56).
- Found on the way and fixed: in v6 every save and load runs the pre- and post-scripts
  (`VAR 61`, `62`; they were missing); **our format did not save the v6 arrays** (now it does,
  version 5).
- The oracle, in a round-based run, ignores the real mouse and does not move the system cursor
  after a load (`scummvm_snm.patch`). There is now a single executable (`scummvm.exe`, with the
  `cur` line).
- **Result: all 12 saves of version 124 are identical to ScummVM**, with the music (trace with
  the `writeVar`s, screens, palette, cursor); save 3 for 300 rounds, the others for 800
  (`build/svm/run_all.ps1`, then `build/svm/cmp_all.sh`):

| save | room | trace lines | screens | palette | cursor |
|---|---|---|---|---|---|
| 3 | 12 | 68 410 | 69 | 1 | 1 |
| 4 | 17 | 88 416 | 800 | 800 | 1 |
| 5 | 22 | 169 969 | 734 | 1 | 1 |
| 6 | 27 | 70 829 | 672 | 210 | 1 |
| 7 | 35 (World of Fish) | 57 687 | 660 | 448 | 17 |
| 8 | 35 | 51 830 | 592 | 448 | 1 |
| 9 | 32 | 161 545 | 195 | 481 | 1 |
| 10 | 24 | 55 052 | 468 | 534 | 1 |
| 11 | 11 | 184 486 | 521 | 1 | 1 |
| 12 | 27 | 78 613 | 658 | 209 | 1 |
| 13 | 42 (Bumpusville) | 162 334 | 189 | 800 | 1 |
| 14 | 42 | 164 730 | 195 | 800 | 1 |

## H1a on hardware: the GPU in bank 1 while the CD reads (2026-11-28, evening)

**Succeeded, green border** (`tests/h1/h1_bank.s` + `g_bank1.s`, `python tools/mk_h1_jcd.py`,
log `tests/h1/h1a_com8_2026-11-28_run1.log`). The GPU switches to bank 1 (REGPAGE) and runs a
chain of 24 registers with an invariant, using bank 1's r0-r31; the GD's CD handler
(interrupt 1, always bank 0: r24-r30 and the stack r31) copies the data.
- **0 invariants broken in 1 023 040 iterations**, during a raw read and a 1 MB read with a
  marker; data correct (err=0), 352 KB/s, latency 4.3 ms.
- G_FLAGS at the end of the test `$01344021`: REGPAGE and INT_ENA1 still set (the handler's RTI
  writes back the flags it read, REGPAGE included).
- The handler's cost on the GPU **18.7 %**, on the 68000 −9.6 %: the same as the KB's
  measurement in bank 0.
- Mind the order: the GPU switches bank (read-modify-write of G_FLAGS) **before** the 68000
  calls `CD_init` (which does its own on the same G_FLAGS): the 68000 waits for `'BNK1'` at
  `$F03F04`.
- **Half of risk 3 closed.** The space: see H1b (the "4084 bytes of 4096" written here was
  wrong: FOA's server with `GPU_V5` takes 3232).

## H1b on hardware: the engine's GPU server in bank 1, the rooms while the CD reads (2026-11-29)

**Succeeded, green border** (`tests/h1/h1b_room.s` + `g_room.s`, `python tools/mk_h1b_jcd.py`, log
`tests/h1/h1b_com8_2026-11-29_run1.log`). Risk 3 closed.
- **`src/gpu_room.s` changed for all the games** (FOA and MI1 included):
  - it starts at `$F03020` (`.org G_RAM+$20`): `$F03000-$F0301F` stay for the vectors
    (`CD_init*` writes interrupt 1's at `$F03010`). `InitGpu` copies to `GpuServer`, `main.s`
    starts it there;
  - the prologue: bank 0's r31 = `$F04000` (the handler's stack), REGPAGE (bank 1), `'BNK1'`
    in `gr_bank`; the 68000 waits for it before `CD_init`;
  - **then the server stays parked** in a loop without flags (`load` of `gr_go`, `jump T`)
    until the 68000 writes `GpuGo` into `gr_go`. The reason, found by reading the CD BIOS:
    `CD_init*` do a read-modify-write of `G_FLAGS` from the 68000, which also writes back the
    GPU's Z/C/N flags; under the server's wait loop a stale flag can make it execute a command
    that is not there (GQ_TAIL past GQ_HEAD). `CD_read` never writes `G_FLAGS` (and resets the
    marker and the counter by itself): **a single `CD_initm` at start-up, then only reads**.
    Without a CD (the cartridges) `main.s` writes `GpuGo` right after `'BNK1'`;
  - `GpuCdHandler` = `GpuServerEnd` (long-aligned), where the handler goes (`CD_initm`: 292
    bytes), then the stack at the top. With Sam & Max: server `$F03020-$F03D04` (3300 bytes),
    handler `$F03D04-$F03E28`, stack `$F03FC0-$F04000`: **408 bytes free** (for BOMP, shadows...
    in P4).
- **On the PC** (`tools/gpu_strip_check.py`, extended: `SAMNMAX.001`, `--build BIN LST MAP` for a
  server assembled on its own; `jrisc.py` loads the code at its `org` and accepts `G_FLAGS`):
  **10 994 of 10 994 Sam & Max strips identical to ScummVM's decoders** (rooms and objects;
  BOMPs excluded); FOA 2924 of 2924 (one in 5) with the new `main.bin`. FOA's build passes
  RMAC; the C blob was not rebuilt (Docker Desktop: "mkdir /run/desktop/mnt/host/d: file
  exists", needs a restart).
- **On hardware**: rooms 84 (960 px), 91 (664, transparent codecs V and M), 18 (H strips), 31
  (1104), 73 (all transparent M), 310 KB from track 3 with `CD_initm` + `'SNMR'`:
  - read in 0.885 s (351 KB/s), checksum correct; G_FLAGS `$20394000` (REGPAGE);
  - **with the CD idle, a whole room**: 84 = 420 ms, 91 = 348, 18 = 130, 31 = 424, 73 = 207
    (half-lines 13220, 10963, 4091, 13340, 6513). Like MI1 on M0 (1008 px in 340 ms); for
    entering a room it has to be overlapped with the fade, as already written for MI1;
  - **during 960 KB from the CD (track 4, `CD_read` without a new `CD_initm`)**: 6 rooms
    decoded in 3.45 s (the 68000 filling and summing one buffer while the GPU does the other),
    **0 wrong**; the CD data **0 errors**;
  - `GPU_STALL` 0, `GQ_STOP` executed (`GPU_DONE` 1), 11 lines, 0 lost.

## H1d on hardware: Sam & Max as a CD title (2026-11-29, night)

**The build**: `build.bat "<Sam & Max folder>"` → `build/jaguarmi.jcd` (15 MB; on the SD card
as `SNM_H1D.jcd` via `jaggd.py wf`, launched from the menu). New pieces:
- `tools/snm2jag.py` (from `game2jag.py`, for `SAMNMAX.000`): `snm_cd.py` (track 3 and
  `cdtab.bin`), `cart/cart.json` with `"cd"` (no blob, no banks), `rooms_max.txt`
  (room 31, 1104 → pitch 1280 × 200 = 256 000 bytes);
- `tools/memory_map.py`, CD mode: the small regions below `$2400`, the GD's `GD_AREA`
  `$2400-$3FFF` left untouched, at `$4000` the boot image in one piece (`DCODE` 64 KB,
  `DBLOB` 288 KB, `CDTAB`), `GAME_INDEX` (index + LOFF), then the rest; `SAVE_*`, `GUI_*`,
  `EMU_LOG` at 0 bytes (the C stops with a message if they are needed: saves and windows will
  come from the cache, feasibility §3); **the `RES_HEAP` cache = what is left: 587 KB**. HAL
  cells `CD_READ_FN`, `CD_HL_ADR`, `CD_MSF`;
- `src/main.s` (`.if CD_TITLE`): `ColdBoot` copies nothing and clears only below `GD_AREA` and
  after the image; after the GPU is parked, `cd_open(GpuCdHandler)` (`src/cd.s`), then the
  cells, then `gr_go`;
- `csrc/jag/jag_main.c` (`#if CD_TITLE`): `load_image` reads the index and LOFF from the disc,
  `image_v6`, `file[1]` none; `plat_readResource` = `cdtab_find` + `cd_read` (3 attempts,
  then FATAL); `cd boot:` and `cd trace:` lines; `csrc/cd/cdtab.c` in the blob;
- `tools/cd_build.py` (from `cart_build.py`, in CD mode): boot image + data track in the KB's
  container.
- **The PC does the same**: `scumm_pc --cd` reads only the index and LOFF from the simulated
  disc at start-up, `file[1]` none (with `--scummvm-save` the data file stays in memory only for
  the import: `world_objectRoom` looks up the flobjects' rooms, then it goes). 19 of 19 runs
  identical.
- The OP's cursor is now `CUR_W` × `CUR_H` = 40 × 32 (v6's image cursors: in SnM up to 32 × 32
  or 40 × 24, `cursor.c`; our `grabbedCursor` is 1024 bytes). **To do**: 0 is transparent for
  the OP, so the black (0) of SnM's cursors disappears on screen (the CRCs do not see it: they
  are taken on the source image).
  FOA retried on hardware with the new cursor object and the CD-title code (the cartridge,
  `#if !CD_TITLE`): 60 of 60 trace checkpoints, palette 509, screens 184, cursor 337, front
  buffer 174, all equal to the PC (`tests/h1/h1d_foa_cart_2026-11-29.log`; first a power cycle
  was needed: after the CD title and two `wf` the GD had got stuck on the logo). FOA's blob:
  260 028 bytes of 262 144.
- `trace_crc.py` also counts v6's `_res->createResource(...)` lines (the Jaguar already counts
  them; without that, the first checkpoint differed).

**On hardware** (`tests/h1/h1d_com8_2026-11-29_run2.log`; the first, `run1`, stopped on a cursor
larger than 16 × 16): the "Caricamento Sonoro..." bar (the Italian "Loading sound..."), then
black, then the intro's scientist with correct graphics and text (the user).
- `cd: track 3 at 608, 653 extents; index 9080 bytes, LOFF 442`; `cd boot: 2 reads, 9 KB, 1290
  half-lines` (41 ms);
- **trace: 270 of 270 checkpoints, all 69 051 lines of the 900 rounds** (`trace_crc.py`, against
  `scumm_pc ... 900 --soundcard 0 --debugmode 1 --cd build/snm/cd --heap 587`);
- **palette 824 of 824, front buffer 535 of 535, cursor equal** (`pal_crc.py [--fb|--cur]`);
- `cd trace: 48 reads, 651 KB, 70 579 half-lines, 0 retries` (2.2 s; the PC: 48 reads);
- **system screens equal up to round 43; from 46 the PC draws the blast objects (BOMP), the
  Jaguar does not: `plat_drawBomp` is a stub** (the black until the scientist, round 126). It is
  P4's first job on hardware.
- The timed phase (400 rounds, then the menu: "back to the stub" is the expected end):
  - room 1 (the bar): 4534 hl on average against a budget of 3144 at delta 6, 54 rounds late
    out of 100: loading the sounds from the CD (the worst 9183 hl, 0.29 s);
  - entering room 3: the worst round 36 182 hl (1.15 s); room 2: 53 476 (1.7 s). More than the
    estimates (0.4-0.9 s): to be broken down (CD reads, decoding, scripts);
  - room 3 at steady state: 868 hl against 2096 (41 %); GPU busy 6-28 %; 0 lines lost by the
    OP, ISR late by 11 hl at most.

**Then BOMP on the Jaguar** (`run4`, the same evening):
- `bomp_draw` in `csrc/scumm/gfx.c`, shared by the two: the PC's renderer calls it on its front
  buffer, the Jaguar (`plat_drawBomp`) after `gq_drain` directly into `FRONTBUF` (the same
  format as ScummVM's), like `drawPixel`. 19 PC runs identical;
- the Jaguar's checks (bb, z, fb, sc) now **at the end of the round** (`gfx_round_end` after
  `scummLoop`), like the PC: the blast objects are drawn before the screen update and removed
  after it, and the front buffer in between still contained them;
- **900 rounds: trace 69 051 lines, palette 824, screens 621, front buffer 535, room buffer 113,
  z-planes 61, cursor: all equal to the PC.** The intro's animation (rounds 46-126) is there;
- **the cost**: in the intro's room 1 a round takes 25 835 hl on average (0.8 s) against a
  budget of 3144 (before, without BOMP, 4534): the 68000 waits for the GPU and decodes
  near-full-screen images on its own every round. To be moved to the GPU or the Blitter
  (P4/P6);
- FOA on hardware identical again (60 checkpoints, palette 509, screens 184, cursor 337, fb
  174, bb 5, z 3; `tests/h1/h1d_foa_cart_2026-11-29_run2.log`). **`ROM_CBLOB_SIZE` now 0x42000**
  for the cartridge (FOA was at 261 440 of 262 144); ~3.4 KB free in FOA's DRAM.
- The GD after a CD title: the next USB load fails (logo stuck or "Pipe error") until the
  Jaguar is power cycled.

**3000 rounds without input** (`JMI_TRACE=3000`, `tests/h1/h1d_com8_2026-11-29_t3000.log`, against
`scumm_pc ... 3000 ... --heap 586`): rooms 1, 3, 2, 4, 3, 2, 5, 6, 2, 77; **trace 95 751 lines,
palette 2762, screens 1450, front buffer 1355, room buffer 326, z-planes 168: all equal to the
PC**; no FATAL. `cd trace: 91 reads, 1591 KB, 166 934 half-lines (5.3 s), 0 retries`; the
cache (586 KB) expired more than 1 MB over the run (the PC: 55 expiries, 1092 KB). Without input
the cursor stays hidden (1 state): the stubs that remain are met with clicks.

**`office1` on hardware** (2026-11-30, night; `JMI_TRACE=3000 JMI_INPUT=build/oracle/office1.in`,
`tests/h1/h1d_com8_2026-11-30_office1.log`, against `scumm_pc ... --input build/oracle/office1.in`):
the start-up and 21 clicks in the office, rooms 1, 3, 2, 77, 7. **Trace 401 107 lines, palette
2457, screens 1845, cursor 12 states (the object cursors), front buffer 1787, room buffer 413,
z-planes 10: all equal to the PC**, no FATAL. `cd trace: 144 reads, 1579 KB, 0 retries`. The P4
stubs left (`plat_useIm01Cursor`, `plat_virtPixel`...) are not needed here: they have to be
sought with the runs from saves (`s07a`, `s13a`, `s10a`: World of Fish, Bumpusville, the golf),
which on the Jaguar first need the saves (the CD title's 0-byte regions).

## Later

- P3 cache on the PC: locking as a preference (above), a fixed heap of ~765 KB poisoned on
  expiry, the runs identical; P5 audio: the voices and sound effects from `MONSTER.SOU`, the
  DSP mixer, the OPL2 at half rate (`feasibility.md` §6, §10).
- H0 on hardware as soon as the drive is there:
  - the first `.jcd`, which reads the index from track 3 and sends it over COM8;
  - then a room drawn by the GPU in bank 1 while a CD read runs.
- First playable room: **the Memory Track probe and a save straight away** (decision E).

## Notes

- FOA's regression runs (`build/oracle/foa_*.out`, `foa_px.burst`) are **copied** from FOA's
  repository. `foa_regress.py --game <jag-indianajonesfoa>\cart` uses the FOA port's cartridge
  image read-only. MI1: `sweep_cmp.py`, with `MI_DIR` and `MI_ORACLE` from `local.ini`.
- ScummVM's trace for Sam & Max prints the offsets like FOA's: after the opcode byte
  (`Script 1, offset 0x9: [1] o6_pushWord()`).
- The boot script only reads `localvar0 == -1` (skips the sound preloading, `bitvar230`):
  **no room jump by parameter**, like FOA. Rooms are reached by playing or from saves.
- Sam & Max's scripts are extracted with `v6jag.py list` + the `DESCUMM` from `local.ini`
  (`descumm -6`).

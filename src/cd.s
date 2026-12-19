; SPDX-License-Identifier: MIT
; Copyright (c) 2026 Samuele Voltan.  See LICENSE.
;===========================================================================
; src/cd.s - the GameDrive's CD for the engine: the data track's extents
; (tools/cdtrack.py, csrc/cd/cdtab.h).  Game-independent.  68000, callable
; from C (m68k-elf-gcc: the arguments on the stack, d0-d1/a0-a1 scratch, the
; result in d0).  JaguarDocs metodi/gamedrive_cd.md 1.4 (the BIOS at $3000,
; measured on hardware) and tests/h1 (H1a, H1b):
;   - CD_initm ONCE (cd_open), while the GPU server is parked (src/gpu_room.s:
;     CD_init* rewrite G_FLAGS from the 68000, the GPU's flags included);
;     then CD_read alone, which sets the marker and its count itself;
;   - CD_read at the frame pos / 2352 of the data track: the drive sends 512
;     bytes of zeros, then the data from the 512-byte block holding the frame;
;     the handler skips up to 16 marker longs, then writes into the buffer
;     until its pointer passes the end (up to 31 bytes past: CD_SLACK);
;   - CD_read returns at once; CD_ptr gives the handler's pointer;
;   - no COM8 line while a read is in flight (the same SPI port): cd_read
;     returns only once the drive is idle ($F16002 bit 3), or its ceiling.
; Times: half-lines of VC (31.78 us NTSC), polled at least once a frame.
;===========================================================================

GDCD_READ       EQU     $303C
GDCD_PTR        EQU     $304E
GDCD_INITM      EQU     $3060
GDCD_VARS       EQU     $3074           ; .l: the handler's variables (+0 pointer, +4 end)
GDCD_TOC3       EQU     $2C18           ; the TOC's entry of track 3: (track) M S F
GDCD_STATUS     EQU     $F16002         ; bit 3: the drive idle
GDCD_VC         EQU     $F00006
GDCD_HLFRAME    EQU     524             ; half-lines a frame (the bench's and the engine's video)
GDCD_TMO        EQU     300             ; a read's ceiling: 5 s in video fields (65 KB take 0.19 s)
GDCD_TMO_IDLE   EQU     30              ; the drive's stop after the data: 0.5 s
GDCD_TMO_HL     EQU     524*60*5        ; the same in half-lines of VC (before the video
GDCD_TMO_IDLEHL EQU     524*60/2        ; interrupt runs: the boot's reads), whichever first
; The ceilings count IRQ_TICK (the video interrupt's fields), not VC between polls: a poll of
; GDCD_PTR that stays in the BIOS for frames counted at most one frame, so a stalled read ran
; far past 5 s (session 12: a voice piece 30 s, 0 timeouts; PLAY13 stopped for good there).

    .68000
    .even

; uint32_t cd_open(void *handler): CD_initm(a0 = the handler's place in the
; GPU's RAM); -> the data track's start, $00MMSSFF (0: no track 3).
cd_open:
    movem.l d2-d7/a2-a6, -(sp)
    movea.l 4+44(sp), a0
    jsr     GDCD_INITM
    move.l  GDCD_TOC3, d0
    and.l   #$00FFFFFF, d0
    move.l  d0, cd_track
    movem.l (sp)+, d2-d7/a2-a6
    rts

; int cd_read(uint32_t pos, uint32_t marker, void *dst, uint32_t size):
; the extent whose first marker long is at pos in the data track -> dst
; (size bytes, up to 31 more written).  -> 0, or -1: the data did not all
; come within GDCD_TMO (the read is stopped the BIOS's way: end := pointer).
; cd_hl: the half-lines it took (to the drive idle).
cd_read:
    movem.l d2-d7/a2-a6, -(sp)
    move.l  4+44(sp), d1                ; pos
    divu    #2352, d1                   ; the frame (a quotient < 65536: 154 MB)
    and.l   #$FFFF, d1
    move.l  cd_track, d0
    bsr     cd_msfadd
    movea.l 12+44(sp), a0               ; dst
    movea.l a0, a1
    adda.l  16+44(sp), a1               ; the end
    movea.l a1, a4
    move.l  8+44(sp), d1                ; the marker
    moveq   #0, d2
    jsr     GDCD_READ                   ; returns at once
    move.w  GDCD_VC, d4                 ; the clock from here (d3/d4 after the BIOS's call)
    and.w   #$7FF, d4
    moveq   #0, d3
    move.l  IRQ_TICK, d5                ; the ceilings' clock (fields)
    moveq   #0, d7                      ; the result
.cdr_poll:
    bsr     cd_tick
    movem.l d0-d7/a1-a6, -(sp)          ; (the KB's cd_lib keeps them all around it)
    jsr     GDCD_PTR                    ; -> a0
    movem.l (sp)+, d0-d7/a1-a6
    cmpa.l  a4, a0
    bhs.s   .cdr_in
    cmp.l   #GDCD_TMO_HL, d3
    bhs.s   .cdr_tmo
    move.l  IRQ_TICK, d0
    sub.l   d5, d0
    cmp.l   #GDCD_TMO, d0
    blo.s   .cdr_poll
.cdr_tmo:
    movea.l GDCD_VARS, a2               ; too long: end := pointer, the handler
    move.l  (a2), 4(a2)                 ; stops the drive at the next block
    moveq   #-1, d7
.cdr_in:
    move.l  IRQ_TICK, d6
    move.l  d3, d2
.cdr_idle:
    bsr     cd_tick
    move.w  GDCD_STATUS, d0
    btst    #3, d0
    bne.s   .cdr_done
    move.l  d3, d0
    sub.l   d2, d0
    cmp.l   #GDCD_TMO_IDLEHL, d0
    bhs.s   .cdr_done
    move.l  IRQ_TICK, d0
    sub.l   d6, d0
    cmp.l   #GDCD_TMO_IDLE, d0
    blo.s   .cdr_idle
.cdr_done:
    move.l  IRQ_TICK, d0                ; the half-lines it took: at least its fields' worth
    sub.l   d5, d0
    mulu    #GDCD_HLFRAME, d0
    cmp.l   d3, d0
    bls.s   .cdr_hl
    move.l  d0, d3
.cdr_hl:
    move.l  d3, cd_hl
    move.l  d7, d0
    movem.l (sp)+, d2-d7/a2-a6
    rts

; d3 += the half-lines since d4 (d4 := VC); d0-d1 used
cd_tick:
    move.w  GDCD_VC, d0
    and.w   #$7FF, d0
    move.w  d0, d1
    sub.w   d4, d1
    bpl.s   .cdt_fwd
    add.w   #GDCD_HLFRAME, d1
.cdt_fwd:
    ext.l   d1
    add.l   d1, d3
    move.w  d0, d4
    rts

; d0 $00MMSSFF + d1.l frames -> d0 (d1-d2 used): the KB's cd_lib msf_add
cd_msfadd:
    moveq   #0, d2
    move.b  d0, d2
    add.l   d2, d1
    move.l  d0, d2
    lsr.l   #8, d2
    and.l   #$FF, d2
    mulu    #75, d2
    add.l   d2, d1
    move.l  d0, d2
    swap    d2
    and.l   #$FF, d2
    mulu    #4500, d2
    add.l   d2, d1
    divu    #4500, d1
    moveq   #0, d0
    move.w  d1, d0
    swap    d0
    clr.w   d1
    swap    d1
    divu    #75, d1
    move.b  d1, d2
    lsl.w   #8, d2
    swap    d1
    move.b  d1, d2
    and.l   #$FFFF, d2
    or.l    d2, d0
    rts

    .long
cd_track:   dc.l    0                   ; the data track's start, $00MMSSFF
cd_hl:      dc.l    0                   ; the last cd_read's half-lines

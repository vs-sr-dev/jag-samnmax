/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * jag_main.c - the interpreter on the Jaguar's 68000: the platform half of csrc/scumm/.
 *
 * M2a, the first hardware slice: the interpreter alone, without drawing, input or sound,
 * started as the oracle starts ScummVM (boot param BOOT_PARAM, no music, debug mode 1, random
 * seed 1234), in two phases:
 *
 *   1. TRACE: TRACE_ROUNDS loop rounds as fast as the 68000 goes, the opcode trace on.  Every
 *      line goes into a running CRC32 (the line and a '\n', as zlib.crc32); every
 *      TRACE_EVERY lines COM8 gets "T <lines> <crc>", which tools/trace_crc.py compares with
 *      the same sum over ScummVM's trace.  The whole trace on COM8 would cost ~2 ms a line.
 *   2. TIME: the interpreter started again, trace off, in real time: one loop round every
 *      VAR_TIMER_NEXT video frames, as ScummVM's main loop.  Every TIME_EVERY rounds COM8
 *      gets the average and the worst round in half-lines (NTSC: 524 a field, ~31.8 us each),
 *      and the average of each section of scummLoop (PROF marks in loop.c) in tenths;
 *      TIME_REPORTS times, then back to the GameDrive's stub (back_to_stub), so that the
 *      next upload needs no power cycle.
 *
 * The game image is the cartridge (ROM_GAME, tools/mi2jag.py): image.c keeps pointers into
 * it, and the interpreter reads every resource in place.  The picture is jag_gfx.c's; this
 * file keeps the GPU's command queue both use, the log, the time and the entry points.
 */
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "jag.h"
#include "../cd/cdtab.h"
#include "../cd/soutab.h"
#include "../cd/voice.h"

#define REG_VC  0xF00006UL
#define REG_INT1 0xF000E0UL                 /* read: bits 0-4 the pending interrupts */

/* TRACE_ROUNDS: mem_map.h (tools/memory_map.py, JMI_TRACE; 900 = 90 s of the game) */
#define TRACE_EVERY  256
#define TIME_EVERY   100
/* TIME_REPORTS: mem_map.h (JMI_TIMEREP, default 4), then Reset(2): back to the stub */

/* ---- libc, the part the interpreter uses -------------------------------------------- */

/* memset and memcpy by longs where they can (a 68000 long access wants an even address; DRAM,
 * TOM's and Jerry's RAM take it), bytes at the ends: the byte loops were 1.5 % and 0.8 % of
 * the 68000 in room 4 (session 4's profile).  The longs go four to a turn. */
void *memset(void *d, int c, size_t n)
{
    uint8_t *p = d;
    if (n >= 16) {
        uint32_t v = (uint8_t)c, *l;
        size_t k;
        v |= v << 8;
        v |= v << 16;
        if ((uint32_t)p & 1) {
            *p++ = (uint8_t)c;
            n--;
        }
        l = (uint32_t *)p;
        for (k = n >> 4; k; k--) {
            l[0] = v; l[1] = v; l[2] = v; l[3] = v;
            l += 4;
        }
        for (k = (n >> 2) & 3; k; k--)
            *l++ = v;
        p = (uint8_t *)l;
        n &= 3;
    }
    while (n--)
        *p++ = (uint8_t)c;
    return d;
}

void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *p = d;
    const uint8_t *q = s;
    if (n >= 16 && !(((uint32_t)p ^ (uint32_t)q) & 1)) {
        uint32_t *l;
        const uint32_t *m;
        size_t k;
        if ((uint32_t)p & 1) {
            *p++ = *q++;
            n--;
        }
        l = (uint32_t *)p;
        m = (const uint32_t *)q;
        for (k = n >> 4; k; k--) {
            l[0] = m[0]; l[1] = m[1]; l[2] = m[2]; l[3] = m[3];
            l += 4;
            m += 4;
        }
        for (k = (n >> 2) & 3; k; k--)
            *l++ = *m++;
        p = (uint8_t *)l;
        q = (const uint8_t *)m;
        n &= 3;
    }
    while (n--)
        *p++ = *q++;
    return d;
}

void *memmove(void *d, const void *s, size_t n)
{
    uint8_t *p = d;
    const uint8_t *q = s;
    if (p <= q || p >= q + n) {
        while (n--)
            *p++ = *q++;
    } else {
        p += n;
        q += n;
        while (n--)
            *--p = *--q;
    }
    return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *p = a, *q = b;
    for (; n; n--, p++, q++)
        if (*p != *q)
            return *p < *q ? -1 : 1;
    return 0;
}

static char *put_u(char *o, char *end, unsigned long v, int base, int upper)
{
    char t[12];
    int n = 0;
    do {
        int d = (int)(v % (unsigned)base);
        t[n++] = (char)(d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10);
        v /= (unsigned)base;
    } while (v);
    while (n && o < end)
        *o++ = t[--n];
    return o;
}

/* %d %u %x %X %s %c (and l), what the trace and the halts print */
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
    char *o = buf, *end = buf + size - 1;
    if (!size)
        return 0;
    while (*fmt && o < end) {
        if (*fmt != '%') {
            *o++ = *fmt++;
            continue;
        }
        fmt++;
        if (*fmt == 'l')
            fmt++;
        switch (*fmt) {
        case 'd': {
            long v = __builtin_va_arg(ap, int);
            if (v < 0) {
                *o++ = '-';
                v = -v;
            }
            o = put_u(o, end, (unsigned long)v, 10, 0);
            break;
        }
        case 'u': o = put_u(o, end, __builtin_va_arg(ap, unsigned), 10, 0); break;
        case 'x': o = put_u(o, end, __builtin_va_arg(ap, unsigned), 16, 0); break;
        case 'X': o = put_u(o, end, __builtin_va_arg(ap, unsigned), 16, 1); break;
        case 'c': *o++ = (char)__builtin_va_arg(ap, int); break;
        case 's': {
            const char *s = __builtin_va_arg(ap, const char *);
            while (*s && o < end)
                *o++ = *s++;
            break;
        }
        default: *o++ = *fmt; break;
        }
        if (*fmt)
            fmt++;
    }
    *o = 0;
    return (int)(o - buf);
}

int snprintf(char *buf, size_t size, const char *fmt, ...)
{
    int n;
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    n = vsnprintf(buf, size, fmt, ap);
    __builtin_va_end(ap);
    return n;
}

int sprintf(char *buf, const char *fmt, ...)
{
    int n;
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    n = vsnprintf(buf, 256, fmt, ap);
    __builtin_va_end(ap);
    return n;
}

/* ---- COM8 ---------------------------------------------------------------------------- */

/* COM8, or without a GameDrive (BigPEmu) the EMU_LOG region, which tools/emu_log.py saves
 * once EMU_END says the run is over: the same lines either way. */
/* Inside a GameDrive call (gd_call, a CD read, a COM8 line) no other may begin: the music
 * interrupt's watchdog once called COM8 while the 68000 was in FWrite, and the save never
 * came back (session 11, play 6).  The watchdog asks gdBusy first. */
static volatile int gdBusy;
/* which GameDrive call (1 a COM8 line, 2 a CD extent, 3 a stream piece, 4 a gd_call) and its
 * arguments, and the main loop's phase: the watchdog's words when a call never comes back
 * (session 12, PLAY13: the main loop stopped at the fourth totem, the music on, no WATCH) */
static volatile uint32_t gdWhat, gdA, gdB, mainPhase;

static void log_line(const char *s)
{
    uint32_t fn = HW32(GD_SEND_FN);
    if (fn) {
        gdWhat = 1;
        gdBusy++;
        ((void (*)(const char *))fn)(s);
        gdBusy--;
    }
    else if (EMU_LOG_SIZE) {                 /* (a CD title has none: there is a GameDrive) */
        uint32_t n = HW32(EMU_LOG_N);
        uint8_t *p = (uint8_t *)EMU_LOG;
        while (*s && n < EMU_LOG_SIZE - 1)
            p[n++] = (uint8_t)*s++;
        if (n < EMU_LOG_SIZE)
            p[n++] = '\n';
        HW32(EMU_LOG_N) = n;
    }
}

void jag_logf(const char *fmt, ...)
{
    char buf[128];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    __builtin_va_end(ap);
    log_line(buf);
}

void plat_logf(const char *fmt, ...)            /* the engine's diagnostics (heap.c) */
{
    char buf[128];
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    __builtin_va_end(ap);
    log_line(buf);
}

/* ---- time: half-lines since boot (src/main.s TimeNow, in C) --------------------------- */

uint32_t jag_time(void)
{
    /* jag_field_hl: 525 and 625 until session 4, a half-line too many each field */
    uint32_t t0, t1, hl = jag_field_hl();
    int vc, pend;
    do {
        t0 = HW32(IRQ_TICK);
        vc = HW16(REG_VC) & 0x7FF;
        pend = HW16(REG_INT1) & 1;           /* the video interrupt, not yet acknowledged */
        t1 = HW32(IRQ_TICK);
    } while (t0 != t1);
    vc -= HW16(VI_VAL);
    if (vc < 0)
        vc += (int)hl;
    else if (pend)
        t0++;
    /* Between VC reaching VI and the ISR counting IRQ_TICK the phase has restarted but the
     * tick has not: there the interrupt is still pending, and that tick is counted here.
     * (No state: the music interrupt calls this too, session 3 of FOA; the "last time" kept
     * before, shared by the two, once gave a round of -201 half-lines.) */
    /* t0 x hl with two 16 x 16 multiplies (mulu.w): gcc's 32-bit one is a libgcc call, and
     * every mark of the profiles and every music frame asks the time */
    return ((uint32_t)(uint16_t)(t0 >> 16) * (uint16_t)hl << 16) +
           (uint32_t)(uint16_t)t0 * (uint16_t)hl + (uint32_t)vc;
}

/* ---- the trace's running CRC32 (zlib's) ----------------------------------------------- */

static uint32_t crcTable[256];
static uint32_t traceCrc, traceLines;

static void crc_init(void)
{
    uint32_t c, n, k;
    for (n = 0; n < 256; n++) {
        c = n;
        for (k = 0; k < 8; k++)
            c = (c & 1) ? 0xEDB88320UL ^ (c >> 1) : c >> 1;
        crcTable[n] = c;
    }
}

uint32_t jag_crc_more(uint32_t c, const uint8_t *p, uint32_t n)
{
    while (n--)
        c = crcTable[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c;
}

uint32_t jag_crc(const uint8_t *p, uint32_t n)
{
    return ~jag_crc_more(0xFFFFFFFFUL, p, n);
}

static void crc_add(const char *s)
{
    uint32_t c = ~traceCrc;
    while (*s)
        c = crcTable[(c ^ (uint8_t)*s++) & 0xFF] ^ (c >> 8);
    c = crcTable[(c ^ '\n') & 0xFF] ^ (c >> 8);
    traceCrc = ~c;
}

/* ---- the platform hooks -------------------------------------------------------------- */

void plat_trace(const char *line)
{
    crc_add(line);
    traceLines++;
    if (traceLines <= 4)                     /* the format, by eye */
        jag_logf("L %s", line);
    if (traceLines % TRACE_EVERY == 0)
        jag_logf("T %u %x", (unsigned)traceLines, (unsigned)traceCrc);
}

/* scummLoop's sections (PROF in loop.c): time from mark n to the next mark goes to n */
#define PROF_N 18
static uint32_t profSum[PROF_N], profAt;
static int profLast = -1;

void plat_prof(int section)
{
    uint32_t t = jag_time();
    if (profLast >= 0)
        profSum[profLast] += t - profAt;
    profAt = t;
    profLast = section == 11 ? -1 : section;
}

static void prof_report(uint32_t n)
{
    char buf[128], *o;
    int i, half;
    for (half = 0; half < 2; half++) {          /* two lines: COM8 lines stay short */
        o = buf;
        o += snprintf(o, sizeof(buf), "prof%d x0.1hl:", half);
        for (i = half * 11; i < PROF_N && i < half * 11 + 11; i++) {
            o += snprintf(o, (size_t)(buf + sizeof(buf) - o), " %u",
                          (unsigned)(profSum[i] * 10 / n));
            profSum[i] = 0;
        }
        log_line(buf);
    }
}

/* The GD BIOS's Reset(2): the Jaguar goes back to the GameDrive's debug stub (the RetroHQ
 * logo), from which the next USB reboot and upload always go through.  A ROM that stays in
 * its own loop leaves the GameDrive deaf to them until a power cycle (JaguarDocs
 * metodi/gamedrive_usb.md 3.3 and 6.10).  No BIOS: park. */
static void gpu_stop(void);

/* ---- the sampling profiler (PC_PROF: src/main.s IrqHandler, tools/pcprof.py) ---- */
static void pp_start(void)
{
#if PC_PROF
    HW32(PP_ON) = 0;
    memset((void *)PP_BINS, 0, PP_BINS_SIZE);
    HW32(PP_OUT) = 0;
    HW32(PP_ON) = 1;
#endif
}

#if PC_PROF && PP_ENTRY
/* JMI_PPENTRY: a room entry begins; the samples count until the round's end (the main loop
 * clears PP_ON before each round).  The trace phase's go when the time phase starts. */
void plat_sceneStart(int room)
{
    HW32(PP_ON) = !PP_ROOM || room == PP_ROOM;   /* JMI_PPROOM: that room's entry only */
}
#endif

/* the time phase's samples to COM8: "pp LO SPAN OUT", then "pp OFFSET COUNT" per bucket hit */
static void pp_dump(void)
{
#if PC_PROF
    const volatile uint16_t *b = (const volatile uint16_t *)PP_BINS;
    uint32_t i, n = PP_SPAN / 16, total = 0;
    HW32(PP_ON) = 0;
    for (i = 0; i < n; i++)
        total += b[i];
    jag_logf("pp %x %x %u %u %u", (unsigned)PP_LO, (unsigned)PP_SPAN, (unsigned)HW32(PP_OUT),
             (unsigned)total, (unsigned)PC_PROF);
    for (i = 0; i < n; i++)
        if (b[i])
            jag_logf("pp %x %u", (unsigned)(i * 16), (unsigned)b[i]);
    jag_logf("pp end");
#endif
}

/* PLAY: the watchdog (session 6, the main loop stopped at the kiss in room 97 while the music
 * went on).  The music interrupt (c_audio) calls it every field: no round begun for 10 s, the
 * PC samples start again from zero; at 14 s they go to COM8 (pp_dump, tools/pcprof.py) with
 * the script the interpreter was in; again every 20 s after.  The main loop writes watchTick
 * as each round begins. */
#if PLAY
volatile uint32_t watchTick;
static uint32_t inRound;             /* (defined with pad_input below) */
static uint32_t watchMark;
void jag_watch(void)
{
    uint32_t idle;
    int s;
    if (!watchTick)
        return;
    idle = HW32(IRQ_TICK) - watchTick;
    if (gdBusy) {                        /* never into a GameDrive call (gdBusy) ... */
        static uint32_t gdWarned;
        if (idle >= 1800 && gdWarned != watchTick) {   /* ... unless it has not come back
                                                          * for 30 s: nothing left to lose */
            gdWarned = watchTick;
            jag_logf("WATCH: in a GameDrive call for %u fields: what %u, %x %x; phase %u, "
                     "round %u, room %d, script slot %d", (unsigned)idle, (unsigned)gdWhat,
                     (unsigned)gdA, (unsigned)gdB, (unsigned)mainPhase, (unsigned)inRound,
                     (int)g.currentRoom, (int)g.currentScript);
        }
        return;
    }
    if (idle < 600) {
        watchMark = 0;
        return;
    }
    s = g.currentScript;
    if (!watchMark) {
        watchMark = HW32(IRQ_TICK) + 240;
        pp_start();
        jag_logf("WATCH: no round for %u fields (round %u, room %d, script slot %d = %d, offs %x, "
                 "op %x, AD_LOCK %u, phase %u)", (unsigned)idle, (unsigned)inRound,
                 (int)g.currentRoom, s, s < NUM_SCRIPT_SLOT ? (int)g.slot[s].number : -1,
                 (unsigned)(g.scriptPointer - g.scriptOrgPointer), (unsigned)g.opcode,
                 (unsigned)HW32(AD_LOCK), (unsigned)mainPhase);
    } else if ((int32_t)(HW32(IRQ_TICK) - watchMark) >= 0) {
        watchMark = HW32(IRQ_TICK) + 1200;
        jag_logf("WATCH: still none, %u fields (script slot %d = %d, offs %x, op %x)",
                 (unsigned)idle, s, s < NUM_SCRIPT_SLOT ? (int)g.slot[s].number : -1,
                 (unsigned)(g.scriptPointer - g.scriptOrgPointer), (unsigned)g.opcode);
        pp_dump();
        pp_start();
    }
}
#endif

static void back_to_stub(void)
{
    uint32_t base = HW32(GD_BIOS);
#if PC_PROF
    /* the PIT off before the stub: PIT0 = 0 stops it, INT1 without its enable, its latch
     * cleared (JaguarDocs T-PIT-01, T-PIT-04) */
    __asm__ volatile("move.w #0x2700,%sr");
    HW16(0xF00050UL) = 0;
    HW16(0xF000E0UL) = 0x0001 | 0x0800;
    HW16(0xF000E2UL) = 0;
#endif
    gpu_stop();
    HW32(EMU_END) = EMU_END_MAGIC;
    if (base)
        __asm__ volatile("move.w #0x2700,%%sr\n\t"
                         "move.w #2,%%d0\n\t"
                         "movea.l %0,%%a6\n\t"
                         "jsr 96(%%a6)"
                         : : "a"(base) : "d0", "d1", "a0", "a1", "a6", "memory", "cc");
    for (;;)
        ;
}

/* the cache (heap.c, res.c).  FOA's cartridge has it off (g.resCache 0): the image is always
 * there.  A disc's game reads here (cd.c, H1); a freed block waits for the GPU, which may
 * still be reading it from the queue (a strip, a cel). */
static GameImage img;                       /* (below: the image the boot describes) */
static int voicesOn;                         /* the disc has the voices (voices_init) */

#if CD_TITLE
/* The CD title: every block from the data track, by the extent table the boot image carries
 * (CDTAB, tools/cdtrack.py), through src/cd.s cd_read (the boot puts its address in
 * CD_READ_FN after cd_open).  A read that times out is tried again; then the game stops. */
typedef int (*CdReadFn)(uint32_t pos, uint32_t marker, void *dst, uint32_t size);
static uint32_t cdReads, cdBytes, cdHl, cdRetries;

static void cd_get(const CdExtent *e, uint8_t *dst, uint32_t size)
{
    const CdReadFn rd = (CdReadFn)HW32(CD_READ_FN);
    int k;
    for (k = 0; k < 3; k++) {
        int r;
        gdWhat = 2;
        gdA = (uint32_t)e->index;
        gdB = size;
        gdBusy++;
        r = rd(e->pos, (uint32_t)(CD_MARKER_BASE + (uint32_t)e->index), dst, size);
        gdBusy--;
        cdHl += *(volatile uint32_t *)HW32(CD_HL_ADR);
        if (r == 0) {
            cdReads++;
            cdBytes += size;
            return;
        }
        cdRetries++;
        jag_logf("cd: extent %d (file %d, %x, %u bytes) try %d timed out (%u hl)", e->index,
                 e->file, (unsigned)e->offs, (unsigned)size, k + 1,
                 (unsigned)*(volatile uint32_t *)HW32(CD_HL_ADR));
    }
    jag_logf("cd: extent %d (file %d, %x, %u bytes) not read", e->index, e->file,
             (unsigned)e->offs, (unsigned)e->size);
    plat_error("cd: a read timed out three times");
}

uint32_t plat_resourceSize(int file, uint32_t offs)
{
    CdExtent e;
    return cdtab_find(file, offs, &e) ? e.size : 0;
}

void plat_readResource(uint8_t *dst, int file, uint32_t offs, uint32_t size)
{
    CdExtent e;
    if (!cdtab_find(file, offs, &e) || size > e.size)
        plat_error("cd: a block the extent table does not have");
    cd_get(&e, dst, size);
}

static void cd_report(const char *when)
{
    uint32_t vr, vu, vm;
    jag_logf("cd %s: %u reads, %u KB, %u half-lines, %u retries", when, (unsigned)cdReads,
             (unsigned)(cdBytes >> 10), (unsigned)cdHl, (unsigned)cdRetries);
    voice_stats(&vr, &vu, &vm);
    if (voicesOn)
        jag_logf("voice %s: %u pieces read, %u underruns, %u voices not on this disc", when,
                 (unsigned)vr, (unsigned)vu, (unsigned)vm);
}

/* The voice (Sam & Max, session 10): csrc/cd/voice.c streams it from the disc's VREG pieces
 * into VOI_RING, the DSP plays it (src/dsp_audio.s prof_out); the entries' lengths from
 * soutab.bin.  Both after the extent table (tools/snm_cd.py JMI_VOICES); without them, no
 * voice and text only, as before. */
static void voices_init(void)
{
    uint32_t tl, vl;
    const uint8_t *tail = cdtab_tail(&tl);
    vl = voice_init(tail, tl);
    voicesOn = vl && soutab_init(tail + vl, tl - vl) == 0;
    jag_logf("voices: %s (%u bytes after the extent table)", voicesOn ? "on" : "none",
             (unsigned)tl);
}

static const uint32_t voiCell[] = { VCELL_WR, VCELL_END, VCELL_START, VCELL_SEQ, VCELL_VOL,
                                    VCELL_RD, VCELL_SEEN, VCELL_BASE };

uint32_t plat_voiGet(int ch, int cell)
{
    volatile uint32_t *p = (volatile uint32_t *)(VOI_CELLS + 32UL * (uint32_t)ch + voiCell[cell]);
    uint32_t a = *p, b = *p;
    while (a != b) {                            /* the DSP's long, read in two halves */
        a = b;
        b = *p;
    }
    return a;
}

void plat_voiSet(int ch, int cell, uint32_t v)
{
    volatile uint16_t *p = (volatile uint16_t *)(VOI_CELLS + 32UL * (uint32_t)ch + voiCell[cell]);
    p[1] = (uint16_t)v;                         /* the low half first: a VOI_WR that grows */
    p[0] = (uint16_t)(v >> 16);                 /* is never seen above its value */
}

/* channel 2's ring: a block of the cache (scratch 2) while it plays, its address in the cell
 * BASE (plat_sfxStart; freed by sfx2_service) */
uint8_t *plat_voiRing(int ch)
{
    if (ch == SFX2_CH)
        return heap_address(RT_SCRATCH, 2);
    return (uint8_t *)(VOI_RING + (uint32_t)ch * VOI_STRIDE);
}
uint32_t plat_voiRingSize(void) { return VOI_BYTES; }

int plat_streamRead(uint32_t pos, uint32_t marker, void *dst, uint32_t size)
{
    const CdReadFn rd = (CdReadFn)HW32(CD_READ_FN);
    int k;
    for (k = 0; k < 3; k++) {
        int r;
        gdWhat = 3;
        gdA = pos;
        gdB = (uint32_t)dst;
        gdBusy++;
        r = rd(pos, marker, dst, size);
        gdBusy--;
        cdHl += *(volatile uint32_t *)HW32(CD_HL_ADR);
        if (r == 0) {
            cdReads++;
            cdBytes += size;
            return 0;
        }
        cdRetries++;
        jag_logf("cd: stream %x (marker %x, %u bytes) try %d timed out (%u hl)", (unsigned)pos,
                 (unsigned)marker, (unsigned)size, k + 1,
                 (unsigned)*(volatile uint32_t *)HW32(CD_HL_ADR));
    }
    return -1;
}

/* A round over 2 s (session 11: rounds of 11-14 s in the user's play, no log line saying why):
 * what the disc did in it */
#define SLOW_ROUND_HL (2UL * 60 * 524)
static uint32_t slowReads, slowHl, slowRetries;
static void slowMark(void)
{
    slowReads = cdReads;
    slowHl = cdHl;
    slowRetries = cdRetries;
}

static void slowReport(uint32_t round, uint32_t hl)
{
    uint32_t vr, vu, vm;
    voice_stats(&vr, &vu, &vm);
    jag_logf("slow round %u: %u hl, room %d; cd %u reads, %u hl, %u retries (voice pieces %u)",
             (unsigned)round, (unsigned)hl, (int)g.currentRoom, (unsigned)(cdReads - slowReads),
             (unsigned)(cdHl - slowHl), (unsigned)(cdRetries - slowRetries), (unsigned)vr);
#if PC_PROF
    pp_dump();                               /* with JMI_PPENTRY: the room entries since the */
    pp_start();                              /* last slow round, this one most of them */
#endif
}

void plat_voiWait(void)
{
    const uint16_t t = HW16(0xF00006UL) & 0x7FF;
    while (((HW16(0xF00006UL) - t) & 0x7FF) < 16)  /* 16 half-lines, ~0.5 ms */
        ;
}

int plat_souEntry(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies)
{
    return voicesOn ? soutab_entry(vctl, num, sync, lenJiffies) : 0;
}
int  plat_readSou(uint32_t offset, uint8_t *dst, int n) { (void)offset; (void)dst; (void)n; return 0; }
void plat_talkStart(uint32_t vctl)
{
    SouEntry e;
    if (voicesOn && soutab_find(vctl, &e))
        voice_start(VOICE_CH, e.pos, soutab_samples(e.n));
}
void plat_talkStop(void)
{
    if (voicesOn)
        voice_stop(VOICE_CH);
}
/* MONSTER.SOU's effects: ScummVM's channel 0 (VAR_V6_SOUNDMODE, ~600 of the scripts' sounds) on
 * the DSP's channel 1, the others (4 places: Conroy's song at Bumpusville's menagerie, which
 * the shocks on channel 0 must not stop) on its channel 2; a new one stops the one playing on
 * its channel, as ScummVM's stopID(777777 + channel).  Finished: no effect playing on either
 * (ScummVM's isSfxFinished: no SFX-type channel active), what the logic asks (sound.c:
 * _digiSndMode's SFX bit, which no script sees). */
void plat_sfxStart(uint32_t vctl, int channel)
{
    SouEntry e;
    int ch = SFX_CH;
    if (!voicesOn || !soutab_find(vctl, &e))
        return;
    if (channel) {                           /* its ring from the cache: none, the old way */
        uint8_t *r = heap_address(RT_SCRATCH, 2);
        if (!r)
            r = heap_scratchTry(2, VOI_STRIDE);
        if (r) {
            voice_stop(SFX2_CH);
            plat_voiSet(SFX2_CH, VC_BASE, (uint32_t)r);
            ch = SFX2_CH;
        }
    }
    voice_start(ch, e.pos, soutab_samples(e.n));
}

/* once a round: channel 2's ring back to the cache when its sound has ended (or stopped by
 * a load, which may also have reset the cache under it) */
static void sfx2_service(void)
{
    if (!heap_address(RT_SCRATCH, 2)) {
        if (voice_active(SFX2_CH))
            voice_stop(SFX2_CH);
    } else if (!voice_active(SFX2_CH)) {
        heap_scratchFreeAt(2);
    }
}
int plat_sfxFinished(void)
{
    return voicesOn ? !voice_active(SFX_CH) && !voice_active(SFX2_CH) : 1;
}
#else
uint32_t plat_resourceSize(int file, uint32_t offs)
{
    return img.file[file] ? res_blockSize(img.file[file] + offs) : 0;
}

void plat_readResource(uint8_t *dst, int file, uint32_t offs, uint32_t size)
{
    memcpy(dst, img.file[file] + offs, size);
}
#endif

void plat_heapFreed(const uint8_t *p, uint32_t size)
{
    (void)p;
    (void)size;
    gq_drain();
}

void plat_error(const char *msg)
{
    jag_logf("FATAL: %s", msg);
    back_to_stub();
}


/* ---- waiting: the 68000 waits only when it must (the queue full, a colour table to rewrite,
 * a hand-over not taken yet), off the bus, with a ceiling.  The time it waits is counted for
 * the time phase's report. ---- */

static uint32_t gpuWait;                    /* half-lines waited since the last report */

/* A pause that stays off the bus: the 68000 polling DRAM in a tight loop slows the GPU's DRAM
 * loads ~3x (JaguarDocs hw/01 s.6.1).  JagSkyroads, JagGOT. */
static inline void bus_pause(void)
{
    uint32_t a = 0, b = 0xFFFFu;
    __asm__ volatile("mulu.w %1,%0\n\tmulu.w %1,%0\n\tmulu.w %1,%0" : "+d"(a) : "d"(b));
}

void jag_wait_until(int (*done)(void), const char *what)
{
    uint32_t t0, guard = 0;
    if (done())
        return;
    t0 = jag_time();
    while (!done()) {
        bus_pause();
        if (++guard > 150000UL) {           /* ~3 s */
            /* where the GPU is (G_PC, read while it runs), the queue, the command it is on
             * (session 5: PLAY stopped in the logo's zoom, "hand-over: never taken") */
            const uint32_t tail = HW32(GQ_TAIL) & 0xFFFFu;
            const volatile uint32_t *c = (const volatile uint32_t *)
                (GQ_RING + (tail & (GQ_N - 1)) * GQ_CMD);
            jag_logf("gpu: pc %x (twice %x), tail %u head %u, command %u: %x %x %x %x",
                     (unsigned)HW32(0xF02110UL), (unsigned)HW32(0xF02110UL), (unsigned)tail,
                     (unsigned)(HW32(GQ_HEAD) & 0xFFFFu), (unsigned)c[0], (unsigned)c[1], (unsigned)c[2],
                     (unsigned)c[3], (unsigned)c[4]);
            HW32(GPU_FAIL) = HW32(GPU_FAIL) + 1;
            plat_error(what);
        }
    }
    gpuWait += jag_time() - t0;
}

/* ---- the GPU's command queue (src/gpu_room.s): GQ_N commands of 8 longs in GQ_RING.  The
 * 68000 writes a command, then GQ_HEAD + 1; the GPU does it, then GQ_TAIL + 1.  Both count
 * modulo 65536 in the low word of their cell (the high word stays 0: no torn reads). ---- */

#define G_CTRL_R  0xF02114UL

static uint32_t gqHead;                     /* GQ_HEAD's value: only this file writes it */

uint32_t gq_head(void)
{
    return gqHead;
}

static uint32_t gq_tail(void)
{
    return HW32(GQ_TAIL) & 0xFFFFu;
}

/* whether the GPU has done every command up to the count mark (a gq_head() value) */
/* The counts are 16 bits: a mark not looked at for 32 768 commands seems ahead of the GPU
 * again (session 5: a shadow table's copy, s5b stopped); with the queue empty every mark is
 * passed, so a wait on an old mark ends once the GPU is done (the waiter adds nothing). */
int gq_passed(uint32_t mark)
{
    const uint32_t tail = gq_tail();
    return tail == gqHead || ((tail - mark) & 0xFFFFu) < 0x8000u;
}

static int gq_has_room(void)
{
    return ((gqHead - gq_tail()) & 0xFFFFu) < GQ_N;
}

static int gq_empty(void)
{
    return gq_tail() == gqHead;
}

/* the next free command, waiting for one if the ring is full */
volatile uint32_t *gq_slot(void)
{
    jag_wait_until(gq_has_room, "GPU queue: the GPU does not move (full)");
    return (volatile uint32_t *)(GQ_RING + (gqHead & (GQ_N - 1)) * GQ_CMD);
}

void gq_commit(void)
{
    gqHead = (gqHead + 1) & 0xFFFFu;
    HW32(GQ_HEAD) = gqHead;
}

void gq_drain(void)
{
    jag_wait_until(gq_empty, "GPU queue: the GPU does not move (drain)");
}

/* Before the GameDrive's Reset(2): the GPU stops itself (GQ_STOP), or is stopped. */
static void gpu_stop(void)
{
    static int stopping;
    uint32_t i;
    if (stopping)
        return;
    stopping = 1;
    if (gq_has_room()) {
        volatile uint32_t *c = (volatile uint32_t *)(GQ_RING + (gqHead & (GQ_N - 1)) * GQ_CMD);
        c[0] = GQ_STOP;
        gq_commit();
        for (i = 0; i < 100000UL && !HW32(GPU_DONE); i++)
            bus_pause();
    }
    HW32(G_CTRL_R) = 0;
    (void)HW32(G_CTRL_R);
}

/* ---- the game image, from the cartridge ----------------------------------------------- */

static GameImage img;

#if !CD_TITLE
static const uint8_t *game_file(int i, uint32_t *size)
{
    const uint8_t *g0 = (const uint8_t *)ROM_GAME;
    const uint8_t *e = g0 + 8 + 8 * i;
    uint32_t ofs = ((uint32_t)e[0] << 24) | ((uint32_t)e[1] << 16) | ((uint32_t)e[2] << 8) | e[3];
    uint32_t n = ((uint32_t)e[4] << 24) | ((uint32_t)e[5] << 16) | ((uint32_t)e[6] << 8) | e[7];
    *size = n;
    return n ? g0 + ofs : 0;
}
#endif

/* ---- the banked cartridge (tools/v5jag.py): the rooms' pictures in banks BANK_FIRST.., one
 * shown at a time in page BANK_FIRST (BANK_WINDOW) by GD BIOS 5 ROMSetPage (d0 = page << 16 |
 * bank; JaguarDocs T-GD-08).  Only the GPU and the 68000's room code read the window; the GPU
 * gets its pointers from the queue, so the queue is drained first: nothing still queued reads
 * the bank shown before. ---- */
enum { GD_ROMSETPAGE = 5, GD_ROMSETPAGES = 6 };
static long gd_call(long fn, long d0, long d1, void *a0);
static int bankShown = -1;                 /* unknown at boot: the first call always maps */

const uint8_t *plat_imageBank(int bank)
{
    if (!BANK_COUNT || bank < (int)BANK_FIRST || bank >= (int)(BANK_FIRST + BANK_COUNT))
        plat_error("plat_imageBank: a bank the cartridge does not have");
    if (bank != bankShown) {
        if (!HW32(GD_CALL_FN))
            plat_error("plat_imageBank: the banks need a GameDrive");
        gq_drain();
        gd_call(GD_ROMSETPAGE, (long)((BANK_FIRST << 16) | (uint32_t)bank), 0, 0);
        bankShown = bank;
    }
    return (const uint8_t *)BANK_WINDOW;
}

#if CD_TITLE
/* The CD title (tools/snm2jag.py): the extent table from the boot image; the index (extent
 * (0, 0)) and LECF + LOFF (extent (1, 0)) read from the disc into GAME_INDEX, where they stay
 * (image.c keeps pointers into the index).  The data file is never in memory: file[1] none,
 * every block through the cache (scumm_pc --cd boots alike). */
static int load_image(void)
{
    uint8_t *idx = (uint8_t *)GAME_INDEX;
    uint8_t *loff = idx + ((CD_INDEX_SIZE + CD_SLACK + 7) & ~7UL);
    CdExtent e;
    if (cdtab_init((const uint8_t *)CDTAB, CDTAB_LEN))
        plat_error("cd: no extent table at CDTAB");
    if (!HW32(CD_MSF))
        plat_error("cd: no data track in the TOC");
    if (!cdtab_find(0, 0, &e) || e.size != CD_INDEX_SIZE)
        plat_error("cd: the index's extent");
    cd_get(&e, idx, e.size);
    if (!cdtab_find(1, 0, &e) || e.size != CD_LOFF_SIZE)
        plat_error("cd: the LOFF's extent");
    cd_get(&e, loff, e.size);
    image_v6(&img, idx, CD_INDEX_SIZE, loff, CD_LOFF_SIZE);
    img.file[1] = 0;
    img.file_size[1] = 0;
    jag_logf("cd: track 3 at %x, %d extents; index %u bytes, LOFF %u", (unsigned)HW32(CD_MSF),
             cdtab_count(), (unsigned)CD_INDEX_SIZE, (unsigned)CD_LOFF_SIZE);
    cd_report("boot");
    voices_init();
    return 1;
}
#else
/* v5 ('V5GM', tools/v5jag.py): the index and the data rewritten; the charsets copied into
 * DRAM as v4's (each CHAR block whole: image_v5 points 29 bytes into it) */
static int load_image_v5(void)
{
    uint32_t isize, dsize, size;
    const uint8_t *idx = game_file(0, &isize), *data = game_file(1, &dsize);
    uint8_t *to = (uint8_t *)CHARSETS;
    int i;
    image_v5(&img, idx, isize, data, dsize);
    img.file[IMG_WINDOW] = (const uint8_t *)BANK_WINDOW;
    img.file_size[IMG_WINDOW] = 0x100000UL;
    for (i = 0; i < NUM_CHARSETS; i++) {
        const uint8_t *block = img.charsetFont[i] ? img.charsetFont[i] - 29 : 0;
        if (!block)
            continue;
        size = rd32be(block + 4);
        if (to + size > (uint8_t *)CHARSETS + CHARSETS_SIZE)
            plat_error("the charsets do not fit CHARSETS");
        memcpy(to, block, size);
        img.charsetFont[i] = to + 29;
        to += (size + 3) & ~3UL;
    }
    return 1;
}

static int load_image(void)
{
    const uint8_t *g0 = (const uint8_t *)ROM_GAME;
    uint32_t size;
    const uint8_t *p;
    int d;
    if (g0[0] == 'V' && g0[1] == '5' && g0[2] == 'G' && g0[3] == 'M')
        return load_image_v5();
    if (g0[0] != 'M' || g0[1] != 'I' || g0[2] != 'G' || g0[3] != 'M')
        return 0;
    p = game_file(0, &size);
    image_index(&img, p, size);
    for (d = 1; d <= 4; d++) {
        p = game_file(d, &size);
        image_disk(&img, d, p, size);
    }
    {   /* the charsets into DRAM: the GPU reads the glyphs a byte at a time (GQ_CHAR) */
        uint8_t *to = (uint8_t *)CHARSETS;
        for (d = 1; d <= 4; d++) {
            p = game_file(4 + d, &size);
            image_charset_v4(&img, d, 0);
            if (!p)
                continue;
            if (to + size > (uint8_t *)CHARSETS + CHARSETS_SIZE)
                plat_error("the charsets do not fit CHARSETS");
            memcpy(to, p, size);
            image_charset_v4(&img, d, to);   /* the font: the DRAM copy's header skipped */
            to += (size + 3) & ~3UL;
        }
    }
    return 1;
}
#endif

static void mouse_cells(void);
#if PLAY
static uint32_t padA, padB, padC, padO;     /* the presses counted when last looked at */
static uint32_t keyqTail;                    /* the keypad presses taken (KEYQ_HEAD: the ISR's) */
static int padADown, padBDown, padX = -1, padY = -1;
#endif

static void start(int trace)
{
    g.trace = trace;
    g.soundcard = (int)SOUNDCARD;            /* 0: the oracle's music_driver=null */
    g.voiceMode = voicesOn ? 1 : 2;          /* voice + text when the disc has the voices */
    g.debugMode = (int)DEBUG_MODE;           /* 1: as ScummVM with a debug level */
    g.copyProtection = (int)COPY_PROT;       /* 1: the Dial-A-Pirate wheel */
    g.bootParam = (int)BOOT_PARAM;
    g.randSeed = 1234;                       /* --random-seed=1234 */
    gfx_start(trace);
    audio_start(trace ? 1 : 2);              /* before scumm_init: its sound_init writes */
    scumm_init(&img);
    audio_go();
#if PLAY
    {   /* the pad starts where the game puts the mouse */
        int x, y;
        scumm_mousePos(&x, &y);
        padX = x;
        padY = y;
        HW32(MOUSE_X) = (uint32_t)x;          /* before the interrupt moves it: no race, */
        HW32(MOUSE_Y) = (uint32_t)y;          /* MovePad only adds to it */
        padA = HW32(PAD_ADOWN);
        padB = HW32(PAD_BDOWN);
        padC = HW32(PAD_CDOWN);
        padO = HW32(PAD_ODOWN);
        keyqTail = HW32(KEYQ_HEAD);
    }
#else
    mouse_cells();
#endif
}

/* ---- the input the ROM replays (tools/input_table.py, JMI_INPUT): the events of the wait
 * before round n, applied before it, as scumm_pc --input does (pc_main.c apply_events) ---- */
#include "input_table.h"
static unsigned inputNext;

/* the mouse where the cursor is drawn (MOUSE_X/Y): the main loop's cells unless PLAY */
static void mouse_cells(void)
{
#if !PLAY
    int x, y;
    scumm_mousePos(&x, &y);
    HW32(MOUSE_X) = (uint32_t)x;
    HW32(MOUSE_Y) = (uint32_t)y;
#endif
}

static void apply_events(uint32_t round)
{
    while (inputEvents[inputNext].round <= round) {     /* the last entry's round: 0xFFFF */
        if (inputEvents[inputNext].round == round) {
            switch (inputEvents[inputNext].kind) {
            case 0:
                scumm_mouseMove(inputEvents[inputNext].a, inputEvents[inputNext].b);
                mouse_cells();
                break;
            case 1: scumm_mouseDown(inputEvents[inputNext].a); break;
            case 2: scumm_mouseUp(inputEvents[inputNext].a); break;
            case 3: scumm_keyPress(inputEvents[inputNext].a); break;
            case 4: {
                const int ascii = scumm_keypadKey(inputEvents[inputNext].a);
                if (ascii)
                    scumm_keyPress(ascii);
                break;
            }
            }
        }
        inputNext++;
    }
}

/* PLAY: the pad, before each round, as ScummVM's parseEvents before it: the mouse where the
 * video interrupt has moved it (MovePad), A the left button, B the right one (presses counted
 * by the interrupt: a short one is not lost; released when the button is up), C the '.' key
 * (the line being said ends), OPTION the ESC key (the cutscene's override); the keypad the
 * verbs (keypad.c), its 0 a game's shortcut (Indy4 'i', the IQ points); '#' held with the
 * D-pad up or down the inventory's arrows; '*' kept for the original's save menu (to come);
 * '*' and '#' together: back to the GameDrive's stub (the instruments are on the keypad). */
#if PLAY
static void back_to_stub(void);

/* Every input given to the game, on COM8 as "I " + a line of scumm_pc --input (the round it
 * is applied before; a banner's at the round after its own, as plat_waitBannerInput takes
 * it): a play-through that stops can be replayed on the PC (grep "^ *[0-9.]* I " LOG). */
static uint32_t inRound;
static uint32_t pauseDownAt;                /* IRQ_TICK when PAUSE went down (| 1), 0: up */
static const char keypadChar[12] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '#' };
static unsigned arrowPrev;                  /* PAD_STATE the round before ('#' + up / down) */

static void pad_input(void)
{
    const uint32_t a = HW32(PAD_ADOWN), b = HW32(PAD_BDOWN);
    const unsigned st = HW16(PAD_STATE), keys = HW16(PAD_KEYS);
    const int x = (int)HW32(MOUSE_X), y = (int)HW32(MOUSE_Y);
    if ((keys & (1u << KEY_B_STAR)) && (keys & (1u << KEY_B_HASH))) {
        jag_logf("PLAY: '*' + '#', back to the GameDrive's stub");
        back_to_stub();
    }
    if (x != padX || y != padY) {
        scumm_mouseMove(x, y);
        jag_logf("I %u move %d %d", (unsigned)inRound, x, y);
    }
    padX = x;
    padY = y;
    if (a != padA) {
        scumm_mouseDown(0);
        jag_logf("I %u down L", (unsigned)inRound);
        padADown = 1;
    } else if (padADown && !(st & (1u << PAD_B_A))) {
        scumm_mouseUp(0);
        jag_logf("I %u up L", (unsigned)inRound);
        padADown = 0;
    }
    if (b != padB) {
        scumm_mouseDown(1);
        jag_logf("I %u down R", (unsigned)inRound);
        padBDown = 1;
    } else if (padBDown && !(st & (1u << PAD_B_B))) {
        scumm_mouseUp(1);
        jag_logf("I %u up R", (unsigned)inRound);
        padBDown = 0;
    }
    padA = a;
    padB = b;
    /* the keys: C is '.', OPTION is ESC (one key a round, as ScummVM's _keyPressed); '#' held,
     * the D-pad's up or down (as it goes down) is the inventory arrow's own key (keypad.c
     * scumm_keypadArrow; MovePad keeps the cursor still meanwhile) */
    if ((keys & (1u << KEY_B_HASH)) &&
        (st & ~arrowPrev & ((1u << PAD_B_UP) | (1u << PAD_B_DOWN)))) {
        const int k = scumm_keypadArrow((st & ~arrowPrev & (1u << PAD_B_DOWN)) != 0);
        if (k) {
            scumm_keyPress(k);
            jag_logf("I %u key %d", (unsigned)inRound, k);
        }
    } else if (HW32(PAD_CDOWN) != padC) {
        scumm_keyPress('.');
        jag_logf("I %u key 46", (unsigned)inRound);
    } else if (HW32(PAD_ODOWN) != padO) {
        scumm_keyPress(27);
        jag_logf("I %u key 27", (unsigned)inRound);
    } else if (HW32(KEYQ_HEAD) != keyqTail) {
        /* the keypad: the key of the verb at the key's place (keypad.c), as the game's own
         * keyboard shortcut; the presses wait in the queue, one a round */
        const int k = HW8(KEYQ + (keyqTail & 15));
        const int ascii = scumm_keypadKey(k);
        if ((st & (1u << PAD_B_PAUSE)) && (k == 1 || k == 2)) {
            /* the save's shortcut until the original's menu: PAUSE held + 1 saves to slot 0,
             * + 2 loads it (at this round's handleSaveLoad); the key is not the game's, and
             * PAUSE's release is no pause */
            keyqTail++;
            g.saveLoadFlag = k;
            pauseDownAt = (HW32(IRQ_TICK) - 1000) | 1;
            jag_logf("PLAY: %s slot 0 (round %u)", k == 1 ? "save to" : "load from",
                     (unsigned)inRound);
            return;
        }
        if ((st & (1u << PAD_B_PAUSE)) && k == 3) {
            /* PAUSE held + 3: the scripts' state to COM8 (session 11: a play stuck in the
             * logic, the rounds going on, nothing to say what waited) */
            int i;
            keyqTail++;
            pauseDownAt = (HW32(IRQ_TICK) - 1000) | 1;
            jag_logf("PLAY: scripts (round %u, room %d, cutscene %d, userput %d, cursor %d, "
                     "talk %d, digi %d, msg %d, talkDelay %d)", (unsigned)inRound,
                     (int)g.currentRoom, (int)g.cutSceneStackPointer,
                     (int)g.userPut, (int)g.cursor.state, (int)VAR(VAR_TALK_ACTOR),
                     sound_talkieOn(), (int)g.haveMsg, (int)g.talkDelay);
            for (i = 0; i < NUM_SCRIPT_SLOT; i++) {
                const ScriptSlot *sl = &g.slot[i];
                if (sl->status == SS_DEAD)
                    continue;
                jag_logf("  slot %d: script %u, status %d, where %d, offs %x, delay %d, "
                         "frames %u, freeze %d, cutOverride %d", i, (unsigned)sl->number,
                         (int)sl->status, (int)sl->where, (unsigned)sl->offs, (int)sl->delay,
                         (unsigned)sl->delayFrameCount, (int)sl->freezeCount,
                         (int)sl->cutsceneOverride);
            }
            return;
        }
        jag_logf("I %u keypad %c", (unsigned)inRound, keypadChar[k < 12 ? k : 0]);
        keyqTail++;
        if (ascii)
            scumm_keyPress(ascii);
    }
    padC = HW32(PAD_CDOWN);
    padO = HW32(PAD_ODOWN);
    arrowPrev = st;
    /* PAUSE: let go within a second, the game's pause key (VAR_PAUSE_KEY: ' ' in MI1, the
     * "Game Paused" banner); held longer, the menu (to come) */
    if (st & (1u << PAD_B_PAUSE)) {
        if (!pauseDownAt)
            pauseDownAt = HW32(IRQ_TICK) | 1;
    } else if (pauseDownAt) {
        if (HW32(IRQ_TICK) - pauseDownAt < 60 && VAR(VAR_PAUSE_KEY)) {
            scumm_keyPress(VAR(VAR_PAUSE_KEY));
            jag_logf("I %u key %d", (unsigned)inRound, (int)VAR(VAR_PAUSE_KEY));
        }
        pauseDownAt = 0;
    }
}
#endif

/* waitForBannerInput(-1) (input.cpp): the banner shown, then the first key or click.  The
 * replayed input (not PLAY): the events after the round's own, as scumm_pc's
 * plat_waitBannerInput.  PLAY: the pad, frame by frame; the cursor animates as ScummVM's
 * banner loop does it (every 17 of its 4 ms waits: every 4 frames here) and follows the
 * D-pad; A or B is a click (0), C '.', OPTION ESC, a keypad key its ASCII (keypad.c). */
int plat_waitBannerInput(void)
{
    gfx_present();
#if PLAY
    {
        uint32_t tick = HW32(IRQ_TICK), frames = 0;
        for (;;) {
            const unsigned keys = HW16(PAD_KEYS);
            int x, y;
            while (HW32(IRQ_TICK) == tick)
                ;
            tick = HW32(IRQ_TICK);
            if ((keys & (1u << KEY_B_STAR)) && (keys & (1u << KEY_B_HASH))) {
                jag_logf("PLAY: '*' + '#', back to the GameDrive's stub");
                back_to_stub();
            }
            x = (int)HW32(MOUSE_X);
            y = (int)HW32(MOUSE_Y);
            if (x != padX || y != padY) {
                scumm_mouseMove(x, y);
                jag_logf("I %u move %d %d", (unsigned)inRound + 1, x, y);
            }
            padX = x;
            padY = y;
            if (HW32(PAD_ADOWN) != padA || HW32(PAD_BDOWN) != padB) {
                jag_logf("I %u down %c", (unsigned)inRound + 1, HW32(PAD_ADOWN) != padA ? 'L' : 'R');
                padADown |= HW32(PAD_ADOWN) != padA;      /* released later, as any click */
                padBDown |= HW32(PAD_BDOWN) != padB;
                padA = HW32(PAD_ADOWN);
                padB = HW32(PAD_BDOWN);
                return 0;
            }
            if (HW32(PAD_CDOWN) != padC) {
                padC = HW32(PAD_CDOWN);
                jag_logf("I %u key 46", (unsigned)inRound + 1);
                return '.';
            }
            if (HW32(PAD_ODOWN) != padO) {
                padO = HW32(PAD_ODOWN);
                jag_logf("I %u key 27", (unsigned)inRound + 1);
                return 27;
            }
            if (HW16(PAD_STATE) & (1u << PAD_B_PAUSE)) {   /* a key too: the banner goes */
                if (!pauseDownAt) {
                    pauseDownAt = (HW32(IRQ_TICK) - 1000) | 1;   /* used: its release no key */
                    jag_logf("I %u key 32", (unsigned)inRound + 1);
                    return 32;
                }
            } else {
                pauseDownAt = 0;
            }
            if (HW32(KEYQ_HEAD) != keyqTail) {
                const int k = HW8(KEYQ + (keyqTail & 15));
                const int ascii = scumm_keypadKey(k);
                jag_logf("I %u keypad %c", (unsigned)inRound + 1, keypadChar[k < 12 ? k : 0]);
                keyqTail++;
                return ascii;
            }
            if (++frames == 4) {
                frames = 0;
                animateCursor();
                gfx_present();
            }
        }
    }
#else
    for (;; inputNext++) {
        if (inputEvents[inputNext].round == 0xFFFF)
            return 0;                        /* none left: as a click */
        switch (inputEvents[inputNext].kind) {
        case 0:
            scumm_mouseMove(inputEvents[inputNext].a, inputEvents[inputNext].b);
            mouse_cells();
            continue;
        case 1:
            inputNext++;
            return 0;
        case 3:
            return inputEvents[inputNext++].a;
        case 4: {
            const int ascii = scumm_keypadKey(inputEvents[inputNext].a);
            if (!ascii)
                continue;
            inputNext++;
            return ascii;
        }
        default:
            continue;
        }
    }
#endif
}

/* _system->warpMouse (a load): the cursor where the game's mouse is */
void plat_warpMouse(int x, int y)
{
    HW32(MOUSE_X) = (uint32_t)x;
    HW32(MOUSE_Y) = (uint32_t)y;
#if PLAY
    padX = x;
    padY = y;
#endif
}

static long gd_call(long fn, long d0, long d1, void *a0);
enum { GD_FOPEN = 10, GD_FCLOSE = 11, GD_FSEEK = 12, GD_FREAD = 13, GD_FWRITE = 14,
       GD_FSIZE = 16 };

/* scummLoop_handleSaveLoad: the save as a file on the GameDrive's SD card (GD BIOS FOpen
 * $0A = write | create always, FWrite, FClose; FOpen $01, FSize, FRead), raw for now.  After
 * an FRead the GameDrive refuses the next USB upload until a power cycle (gamedrive_usb.md
 * 3.5): a development matter, not a player's. */
#define SAVE_NAME "/JMISAVE0.SAV"
static int saveLoadFile(int flag);

/* the music held while the 68000 talks to the SD card (as a banner holds it) */
/* the game's small file (Indy4's IQ points): in DRAM for now; the SD card later, as the saves */
static uint8_t iqBuf[256];
static int iqLen = -1;

int plat_stringFile(int write, uint8_t *buf, int len)
{
    if (write) {
        if (len > (int)sizeof(iqBuf))
            len = (int)sizeof(iqBuf);
        memcpy(iqBuf, buf, (size_t)len);
        iqLen = len;
        return len;
    }
    if (iqLen < 0)
        return -1;
    if (len > iqLen)
        len = iqLen;
    memcpy(buf, iqBuf, (size_t)len);
    return len;
}

/* the temporary state (SO_ROOM_SAVEGAME): packed in SAVE_TMP, no SD card.  On the CD title
 * (no SAVE_TMP) a block of the cache from the save to the load (heap_scratchAt 1: pinned,
 * spared by the load): Snuckey's minigames keep the game there while they run (session 10:
 * the second play-through stopped at the first of them) */
#define TEMP_STATE_MAX (80UL * 1024)
void plat_tempStateBuffers(uint8_t **packed, uint32_t *packedMax, uint32_t need)
{
    if (SAVE_TMP_SIZE) {
        *packed = (uint8_t *)SAVE_TMP;
        *packedMax = SAVE_TMP_SIZE;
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
    if (!SAVE_TMP_SIZE)
        heap_scratchFreeAt(1);
}

int plat_saveLoad(int flag)
{
    int ok;
    plat_pauseEngine(1);
    ok = saveLoadFile(flag);
    plat_pauseEngine(0);
    return ok;
}

/* the save's packed bytes (the state itself is packed and unpacked as it is serialized):
 * SAVE_BUF on a cartridge; on the CD title a block of the cache for the call (heap_scratch,
 * feasibility 3; RES_SLACK more: the GameDrive writes past a read's end) */
static uint8_t *save_buf(uint32_t n)
{
    if (SAVE_BUF_SIZE)
        return n <= SAVE_BUF_SIZE ? (uint8_t *)SAVE_BUF : 0;
    return heap_scratchTry(0, n + RES_SLACK);   /* 0: no hole for it (session 12: PLAY12 hung on
                                                 * the 80 KB first try, a fatal out-of-memory) */
}

static void save_buf_free(void)
{
    if (!SAVE_BUF_SIZE)
        heap_scratchFree();
}

#if CD_TITLE
/* JMI_LOADSAVE: a save on the disc (tools/snm_cd.py: file 2, slot N at N * 256 KB), so that the
 * oracle's runs from the user's saves run on the hardware too */
static int load_disc(void)
{
    const uint32_t t = jag_time();
    CdExtent e;
    uint8_t *buf;
    uint32_t tRead;
    int ok;
    if (!cdtab_find(2, (uint32_t)LOAD_SAVE << 18, &e)) {
        jag_logf("load: no save %d on the disc", (int)LOAD_SAVE);
        return 0;
    }
    pp_start();                              /* JMI_PCPROF: the load's own samples */
    buf = save_buf(e.size);
    if (!buf)
        plat_error("load: no room in the cache for the save");
    cd_get(&e, buf, e.size);
    tRead = jag_time() - t;
    ok = scumm_load(buf, e.size);
    jag_logf("load: save %d from the disc, %u bytes, %u half-lines (%u the read)%s",
             (int)LOAD_SAVE, (unsigned)e.size, (unsigned)(jag_time() - t), (unsigned)tRead,
             ok ? "" : ": not a save of this game");
    pp_dump();
    pp_start();
    save_buf_free();
    return ok;
}
#endif

static int saveLoadFile(int flag)
{
    const uint32_t t = jag_time();
    uint8_t *buf;
    uint32_t n;
    long h, r;
    if (flag == 1) {
        uint32_t tSize, tPack;
        /* a buffer of the temporary state's size first (a save of Sam & Max packs to 40-60 KB):
         * no pass to measure it (~4 s on the 68000); the measured size only when it fails */
        n = SAVE_BUF_SIZE ? SAVE_BUF_SIZE : TEMP_STATE_MAX;
        tSize = jag_time();
        buf = save_buf(n);
        n = buf ? scumm_save(buf, n) : 0;
        if (!n && !SAVE_BUF_SIZE) {
            if (buf)
                save_buf_free();
            n = scumm_saveSize();
            tSize = jag_time();
            buf = n ? save_buf(n) : 0;
            n = buf ? scumm_save(buf, n) : 0;
        }
        tPack = jag_time();
        if (!n) {
            jag_logf("save: does not fit");
            if (buf)
                save_buf_free();
            return 0;
        }
        h = gd_call(GD_FOPEN, 0x0A, 0, (void *)SAVE_NAME);
        if ((int16_t)h < 0) {
            jag_logf("save: FOpen %d", (int)(int16_t)h);
            save_buf_free();
            return 0;
        }
        r = gd_call(GD_FWRITE, h & 0xFFFF, (long)n, buf);
        gd_call(GD_FCLOSE, h & 0xFFFF, 0, 0);
        jag_logf("save: %u bytes, FWrite %d, %u half-lines (size %u, pack %u, SD %u)",
                 (unsigned)n, (int)r, (unsigned)(jag_time() - t), (unsigned)(tSize - t),
                 (unsigned)(tPack - tSize), (unsigned)(jag_time() - tPack));
        save_buf_free();
        if (r != 0)
            return 0;
    } else {
        int ok;
#if CD_TITLE
        if (LOAD_SAVE != 65535) {
            if (!load_disc())
                return 0;
            jag_logf("SAVELOAD");
            return 1;
        }
#endif
        h = gd_call(GD_FOPEN, 0x01, 0, (void *)SAVE_NAME);
        if ((int16_t)h < 0) {
            jag_logf("load: no save (FOpen %d)", (int)(int16_t)h);
            return 0;
        }
        n = (uint32_t)gd_call(GD_FSIZE, h & 0xFFFF, 0, 0);
        buf = n ? save_buf(n) : 0;
        if (!buf) {
            gd_call(GD_FCLOSE, h & 0xFFFF, 0, 0);
            jag_logf("load: size %u", (unsigned)n);
            return 0;
        }
        r = gd_call(GD_FREAD, h & 0xFFFF, (long)n, buf);
        gd_call(GD_FCLOSE, h & 0xFFFF, 0, 0);
        ok = r == 0 && scumm_load(buf, n);
        if (ok)
            jag_logf("load: %u bytes, %u half-lines", (unsigned)n, (unsigned)(jag_time() - t));
        else
            jag_logf("load: FRead %d, or not a save of this game", (int)r);
        save_buf_free();
        if (!ok)
            return 0;
    }
    jag_logf("SAVELOAD");                    /* scumm_pc's trace marker; not in the CRC */
    return 1;
}

static int round_delta(void)
{
    int delta = VAR(VAR_TIMER_NEXT);
    return delta < 1 ? 1 : delta;
}

/* ---- the entry points ---------------------------------------------------------------- */

long c_init(void)
{
    crc_init();
    return (long)C_MAGIC;
}

/* ---- the GameDrive's SD card (GD BIOS functions 10-16, JaguarDocs metodi/gamedrive_usb.md
 * 3.3), through src/gd.s GdCallC ---- */
static long gd_call(long fn, long d0, long d1, void *a0)
{
    const uint32_t f = HW32(GD_CALL_FN);
    long r;
    if (!f)
        return -1;
    gdWhat = 4;
    gdA = (uint32_t)fn;
    gdB = (uint32_t)d0;
    gdBusy++;
    r = ((long (*)(long, long, long, void *))f)(fn, d0, d1, a0);
    gdBusy--;
    return r;
}

#if SD_TEST
/* FWrite never tried before (T-GD-09): a file of 64 KB known written, its size read back;
 * with SD_TEST 2 its bytes too (FRead).  Every step logged with its time. */
static void sd_test(void)
{
    static const char name[] = "/JMITEST.BIN";
    static const uint16_t modes[3] = { 0x0A, 0x12, 0x02 };   /* FatFs: WRITE | CREATE_ALWAYS,
                                                               WRITE | OPEN_ALWAYS, WRITE */
    uint8_t *buf = (uint8_t *)SAVE_BUF;
    const uint32_t n = 65536;
    uint32_t i, crc, t;
    long h = -1, r;
    int m;
    for (i = 0; i < n; i++)
        buf[i] = (uint8_t)((i * 7) ^ (i >> 8));
    crc = jag_crc(buf, n);
    jag_logf("SD: GD BIOS %x, call %x; the file %s, %u bytes, crc %x",
             (unsigned)HW32(GD_BIOS), (unsigned)HW32(GD_CALL_FN), name, (unsigned)n, (unsigned)crc);
    for (m = 0; m < 3; m++) {
        t = jag_time();
        h = gd_call(GD_FOPEN, modes[m], 0, (void *)name);
        jag_logf("SD: FOpen mode %x -> %d (%u hl)", (unsigned)modes[m], (int)(int16_t)h,
                 (unsigned)(jag_time() - t));
        if ((int16_t)h >= 0)
            break;
    }
    if ((int16_t)h < 0) {
        jag_logf("SD: no mode opened the file for writing");
        return;
    }
    t = jag_time();
    r = gd_call(GD_FWRITE, h & 0xFFFF, (long)n, buf);
    jag_logf("SD: FWrite %u bytes -> %d (%u hl)", (unsigned)n, (int)r, (unsigned)(jag_time() - t));
    t = jag_time();
    r = gd_call(GD_FCLOSE, h & 0xFFFF, 0, 0);
    jag_logf("SD: FClose -> %d (%u hl)", (int)r, (unsigned)(jag_time() - t));
    h = gd_call(GD_FOPEN, 0x01, 0, (void *)name);
    jag_logf("SD: FOpen read -> %d", (int)(int16_t)h);
    if ((int16_t)h < 0)
        return;
    r = gd_call(GD_FSIZE, h & 0xFFFF, 0, 0);
    jag_logf("SD: FSize -> %u (%s)", (unsigned)r, (uint32_t)r == n ? "as written" : "NOT as written");
    if (SD_TEST >= 2) {
        memset(buf, 0, n);
        t = jag_time();
        r = gd_call(GD_FREAD, h & 0xFFFF, (long)n, buf);
        jag_logf("SD: FRead -> %d (%u hl), crc %x (%s)", (int)r, (unsigned)(jag_time() - t),
                 (unsigned)jag_crc(buf, n), jag_crc(buf, n) == crc ? "as written" : "NOT as written");
    }
    gd_call(GD_FCLOSE, h & 0xFFFF, 0, 0);
    jag_logf("SD: done%s", SD_TEST >= 2 ? " (FRead used: power cycle before the next upload)" : "");
}
#endif

#if BANK_TEST
/* The GameDrive's banks (JaguarDocs T-GD-08, never tried): its 16 MB of SDRAM in 1 MB banks,
 * shown in the six 1 MB pages $800000-$DFFFFF; GD BIOS function 5 ROMSetPage (d0 = page << 16
 * | bank), function 6 ROMSetPages (a nibble a page, page 0 lowest).  tools/bank_rom.py makes
 * the ROM 9 MB and puts a marker in the last 16 bytes of each MB of the file ("BANKPROBE",
 * the MB's number, then $A5 x 6): the default pages, then page 5 set to every bank, say where
 * the USB upload put the bytes past 6 MB.  Page 0 (the code) is never moved. */
static void bank_marker_at(char *out, uint32_t page, uint32_t ofs)
{
    const uint8_t *m = (const uint8_t *)(0x800000UL + page * 0x100000UL + ofs);
    static const char tag[] = "BANKPROBE";
    int i, ok = 1;
    for (i = 0; i < 9; i++)
        if (m[i] != (uint8_t)tag[i])
            ok = 0;
    for (i = 10; i < 16; i++)
        if (m[i] != 0xA5)
            ok = 0;
    if (ok) {
        out[0] = 'M'; out[1] = 'B';
        out[2] = (char)('0' + m[9] / 10); out[3] = (char)('0' + m[9] % 10); out[4] = 0;
    } else {
        static const char hex[] = "0123456789abcdef";
        for (i = 0; i < 16; i++) {
            out[2 * i] = hex[m[i] >> 4];
            out[2 * i + 1] = hex[m[i] & 15];
        }
        out[32] = 0;
    }
}

/* the marker in the middle of the page (tools/bank_rom.py: + $80000) */
static void bank_marker(char *out, uint32_t page)
{
    bank_marker_at(out, page, 0x80000UL);
}

static void bank_test(void)
{
    char s[40], e[40];
    uint32_t p, b;
    long r;
    jag_logf("BANK: GD BIOS %x, call %x", (unsigned)HW32(GD_BIOS), (unsigned)HW32(GD_CALL_FN));
    for (p = 0; p < 6; p++) {
        bank_marker(s, p);
        bank_marker_at(e, p, 0xFFFF0UL);
        jag_logf("BANK: page %u ($%x) shows %s; at its end %s", (unsigned)p,
                 (unsigned)(0x800000UL + p * 0x100000UL), s, e);
    }
    for (p = 5; p >= 4; p--) {
        for (b = 0; b < 16; b++) {
            r = gd_call(GD_ROMSETPAGE, (long)((p << 16) | b), 0, 0);
            bank_marker(s, p);
            jag_logf("BANK: ROMSetPage(%u, %u) -> %x: page %u shows %s", (unsigned)p, (unsigned)b,
                     (unsigned)r, (unsigned)p, s);
        }
        r = gd_call(GD_ROMSETPAGE, (long)((p << 16) | p), 0, 0);   /* back to the identity */
    }
    r = gd_call(GD_ROMSETPAGES, 0x843210L, 0, 0);
    bank_marker(s, 5);
    jag_logf("BANK: ROMSetPages($843210) -> %d: page 5 shows %s", (int)r, s);
    r = gd_call(GD_ROMSETPAGES, 0x543210L, 0, 0);
    bank_marker(s, 5);
    jag_logf("BANK: ROMSetPages($543210) -> %d: page 5 shows %s; done", (int)r, s);
}
#endif

/* The GPU counts its looks at an empty queue (GPU_IDLE, src/gpu_room.s gq_poll): their rate
 * with nothing queued, per 1000 half-lines, is the time phase's measure of how busy it was. */
static uint32_t gpuIdleRate;

static void gpu_idle_rate(void)
{
    uint32_t t0, t1, i0, i1, k = HW32(IRQ_TICK);
    while (HW32(IRQ_TICK) == k)
        ;
    t0 = jag_time();
    i0 = HW32(GPU_IDLE);
    k = HW32(IRQ_TICK);
    while (HW32(IRQ_TICK) - k < 10)
        ;
    t1 = jag_time();
    i1 = HW32(GPU_IDLE);
    gpuIdleRate = (uint32_t)((uint64_t)(i1 - i0) * 1000 / (t1 - t0));
    jag_logf("gpu: %u idle looks in %u half-lines with nothing queued (%u per 1000)",
             (unsigned)(i1 - i0), (unsigned)(t1 - t0), (unsigned)gpuIdleRate);
}

void c_main(void)
{
    uint32_t t0, t1, i;
#if SD_TEST
    sd_test();
    back_to_stub();
#endif
#if BANK_TEST
    bank_test();
    back_to_stub();
#endif
    if (!load_image())
        plat_error("no game image");
    jag_logf("M2a: interpreter on the 68000, boot param %d", (int)BOOT_PARAM);
    gpu_idle_rate();

    /* 1. the trace, flat out (not when PLAY: the game played) */
    if (PLAY)
        goto play;
    start(1);
    t0 = jag_time();
    inputNext = 0;
    for (i = 0; i < TRACE_ROUNDS && !g.halted && !g.quit; i++) {
        const int delta = round_delta();
        sound_speechTick(delta);             /* the voice's timer, before the music's */
        audio_trace_round(delta);            /* the driver's ticks of the wait, as scumm_pc */
        apply_events(i);
        if ((int)i == (int)SAVE_AT)           /* scumm_pc --save-at / --load-at */
            g.saveLoadFlag = 1;
        if ((int)i == (int)LOAD_AT)
            g.saveLoadFlag = 2;
        if (CHECK_FROM && (int)i == (int)CHECK_FROM)
            gfx_checks_on();                 /* tools/pal_crc.py --from CHECK_FROM */
        scummLoop(delta);
        gfx_round_end();
    }
    t1 = jag_time();
    audio_trace_end();
    jag_logf("T %u %x end", (unsigned)traceLines, (unsigned)traceCrc);
    jag_logf("trace: %u rounds in %u half-lines%s%s%s", (unsigned)i, (unsigned)(t1 - t0),
         g.halted ? ", HALT: " : "", g.halted ? g.haltMsg : "", g.quit ? ", QUIT" : "");
#if CD_TITLE
    cd_report("trace");
#endif

    /* 2. real time, trace off */
play:
    start(0);
    pp_start();
    inputNext = 0;
    memset(profSum, 0, sizeof(profSum));
    gpuWait = 0;
    gfx_stats_reset();
    {
        uint32_t next = HW32(IRQ_TICK), sum = 0, worst = 0, late = 0, n = 0, rounds = 0;
        uint32_t tRep = jag_time(), idleRep = HW32(GPU_IDLE);
        /* by the round's delta (1..8, more as 8): rounds, those that ran past their frames,
         * their time; the budget is delta fields (jag_field_hl) */
        uint32_t dN[9], dLate[9], dSum[9];
        int prevD = 0;
        memset(dN, 0, sizeof(dN));
        memset(dLate, 0, sizeof(dLate));
        memset(dSum, 0, sizeof(dSum));
        for (;;) {
            uint32_t a, b, d;
            int delta = round_delta();
            const int di = delta > 8 ? 8 : delta;
            sound_speechTick(delta);         /* the voice's timer (P5: before the music's) */
            /* ScummVM's waitForTimer: wait until the round's due time; the next one is due
             * delta frames after this one's due time (a small lag is made up: an even pace),
             * unless the round before ran more than 50 ms past it (a room entered): then from
             * now, not made up (the rounds after it would run back to back: the animations
             * of a new room raced, seen by the user) */
            const uint32_t lagMax = HW16(VID_NTSC) ? 3 : 2;      /* 50 ms in frames */
            uint32_t now;
#if CD_TITLE
            {
                const uint32_t v0 = jag_time();
                slowMark();
                mainPhase = 4;
                voice_service();             /* the voice's next piece, in the round's slack */
                mainPhase = 5;
                sfx2_service();
                mainPhase = 6;
                if ((int32_t)(jag_time() - v0) > (int32_t)(SLOW_ROUND_HL / 2)) {   /* outside the round's time: */
                    jag_logf("slow voice service before round %u:", (unsigned)rounds);
                    slowReport(rounds, jag_time() - v0);     /* a freeze no round shows */
                }
            }
#endif
            while ((int32_t)(HW32(IRQ_TICK) - next) < 0)
                ;
            now = HW32(IRQ_TICK);
            if ((int32_t)(now - next) > 0) {
                late++;                      /* the round before ran past its frames */
                dLate[prevD]++;
            }
            if ((int32_t)(now - next) > (int32_t)lagMax)
                next = now;
            next += (uint32_t)delta;
#if PLAY
            inRound = rounds;
            watchTick = HW32(IRQ_TICK);
            if (LOAD_AT != 65535 && (int)rounds == (int)LOAD_AT) {
                g.saveLoadFlag = 2;          /* JMI_LOADAT in PLAY: the SD's slot 0, then JMI_INPUT */
                jag_logf("PLAY: load from slot 0 (round %u, JMI_LOADAT)", (unsigned)rounds);
            }
            mainPhase = 1;
            pad_input();
            /* a PLAY build with JMI_INPUT: those events first (a recorded game replayed up to
             * a point, then the pad; the shown cursor is MovePad's until the D-pad moves it) */
            apply_events(rounds);
#else
            if (LOAD_AT != 65535 && (int)rounds == (int)LOAD_AT)
                g.saveLoadFlag = 2;          /* the trace phase's load again (JMI_LOADSAVE) */
            apply_events(rounds);            /* the same input again, in real time */
#endif
#if PC_PROF && PP_ENTRY
            HW32(PP_ON) = 0;                 /* on from startScene (plat_sceneStart) */
#elif PC_PROF && (PP_ROOM || PP_DELTA)
            /* one room's rounds only, or one delta's */
            HW32(PP_ON) = (!PP_ROOM || g.currentRoom == PP_ROOM) &&
                          (!PP_DELTA || delta == PP_DELTA);
#endif
#if CD_TITLE
            slowMark();
#endif
            a = jag_time();
            mainPhase = 2;
            scummLoop(delta);
            mainPhase = 3;
            b = jag_time();
            d = b - a;
            if ((int32_t)d < 0)              /* a few half-lines back (jag_time): a short round */
                d = 0;
#if CD_TITLE
            if ((int32_t)d > (int32_t)SLOW_ROUND_HL)   /* (jag_time can step a few back) */
                slowReport(rounds, d);
#endif
            sum += d;
            if (d > worst)
                worst = d;
            dN[di]++;
            dSum[di] += d;
            prevD = di;
            n++;
            rounds++;
            if (g.halted) {
                jag_logf("HALT: %s (round %u)", g.haltMsg, (unsigned)rounds);
                back_to_stub();
            }
            if (g.quit) {                    /* the game quit (o5_systemOps): as DOS's prompt */
                jag_logf("QUIT (round %u)", (unsigned)rounds);
                back_to_stub();
            }
            if (n == TIME_EVERY) {
                jag_logf("time: rounds %u avg %u worst %u half-lines, late %u, room %d, "
                     "gpu-wait %u, gpu fail %u stall %u",
                     (unsigned)rounds, (unsigned)(sum / n), (unsigned)worst, (unsigned)late,
                     (int)g.currentRoom, (unsigned)(gpuWait / n), (unsigned)HW32(GPU_FAIL),
                     (unsigned)HW32(GPU_STALL));
                jag_logf("spies: op-miss rows %u (most in a frame %u), isr late at most %u hl, "
                         "list armed at most %u hl after VI",
                         (unsigned)HW32(OP_MISS), (unsigned)HW16(OP_MISSMAX),
                         (unsigned)HW16(ISR_LATE), (unsigned)HW16(ISR_END));
                {
                    char buf[160], *o = buf;
                    int k;
                    o += snprintf(o, sizeof(buf), "deltas (rounds, late, avg hl / budget):");
                    for (k = 1; k <= 8; k++)
                        if (dN[k]) {
                            o += snprintf(o, (size_t)(buf + sizeof(buf) - o), " %d: %u %u %u/%u;",
                                          k, (unsigned)dN[k], (unsigned)dLate[k],
                                          (unsigned)(dSum[k] / dN[k]),
                                          (unsigned)(k * jag_field_hl()));
                            dN[k] = dLate[k] = dSum[k] = 0;
                        }
                    log_line(buf);
                }
                {
                    /* the GPU's idle looks against the rate of an idle GPU (gpu_idle_rate):
                     * how busy it was over these rounds */
                    const uint32_t t = jag_time(), idle = HW32(GPU_IDLE) - idleRep;
                    const uint32_t expect = (uint32_t)((uint64_t)gpuIdleRate * (t - tRep) / 1000);
                    const uint32_t free = expect ? (uint32_t)((uint64_t)idle * 100 / expect) : 0;
                    jag_logf("gpu: busy ~%u %% (%u idle looks in %u half-lines)",
                             (unsigned)(free > 100 ? 0 : 100 - free), (unsigned)idle,
                             (unsigned)(t - tRep));
                }
                gpuWait = 0;
                audio_report();
                if (LOOP_PROF)
                    prof_report(n);
                gfx_report(n);
                sum = worst = n = 0;
                tRep = jag_time();               /* after the report's own lines */
                idleRep = HW32(GPU_IDLE);
                if (!PLAY && rounds >= TIME_EVERY * TIME_REPORTS) {
                    pp_dump();
#if CD_TITLE
                    cd_report("time");        /* and the voice's pieces (cd_report) */
#endif
                    jag_logf("M2a: done, back to the GameDrive's stub");
                    back_to_stub();
                }
            }
        }
    }
}

/* o6_getDateTime: the Jaguar has no clock (a fixed date, the CD's: 5 January 1995) */
#if !CD_TITLE
/* MONSTER.SOU: none on a cartridge, so no voice or effect starts (as ScummVM without the
 * file); g.voiceMode 2.  (The CD title's: voices_init above.) */
int  plat_souEntry(uint32_t vctl, int num, uint16_t *sync, uint32_t *lenJiffies)
{
    (void)vctl; (void)num; (void)sync; (void)lenJiffies;
    return 0;
}
int  plat_readSou(uint32_t offset, uint8_t *dst, int n) { (void)offset; (void)dst; (void)n; return 0; }
void plat_talkStart(uint32_t vocOffset) { (void)vocOffset; }
void plat_talkStop(void) {}
void plat_sfxStart(uint32_t vocOffset, int channel) { (void)vocOffset; (void)channel; }
int  plat_sfxFinished(void) { return 1; }
/* csrc/cd/voice.c is linked but never called on a cartridge */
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
#endif

void plat_timeDate(int *t)
{
    t[0] = 95;
    t[1] = 0;
    t[2] = 5;
    t[3] = 12;
    t[4] = 0;
}


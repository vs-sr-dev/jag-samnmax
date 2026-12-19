/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * heap.c - the resource heap: ScummVM's ResourceManager (createResource, nukeResource,
 * getResourceAddress, lock, expireResources) over one fixed arena, as the Jaguar's 2 MB will
 * have it (docs/feasibility.md section 3: ~765 KB).
 *
 * Two kinds of resources (ScummVM's kDynamicResTypeMode and the rest):
 *   - dynamic, the engine's own, never expired and kept in a save: the v6 arrays (rtString),
 *     the inventory's OBCD copies (rtInventory), the flobjects' code and picture (rtFlObject),
 *     the verbs' pictures (rtVerb);
 *   - cached, copies of the game's blocks (rtRoom, rtScript, rtCostume, rtSound, rtCharset):
 *     when the arena has no room for a new block, the least recently used of them goes and
 *     comes back from the disc when asked for again (res.c).  ScummVM's resource counters
 *     (aged at each room change and every 256 rounds) are too coarse for a full arena: with
 *     them every resource ties at 1 and the cache threw out what it needed the next round
 *     (1 500 loads in 800 rounds); a use stamp per resource is the plain LRU.
 *
 * The cache never expires (P3, docs/todo.md "Le misure del working set"):
 *   - a resource in use (scumm_resInUse: the room in play, a running script, an actor's
 *     costume in the room, a sound playing or queued, the current charset);
 *   - a pinned one (heap_pin: held across a load, as ScummVM locks a room while copying a
 *     flobject out of it; or for good: the charsets).
 * A locked one (heap_lock, the scripts' lockCostume and friends) is only a preference: it goes
 * after every unlocked one.  ScummVM never expires a locked resource and exceeds its 550 KB
 * threshold instead (World of Fish locks 1.16 MB); the Jaguar cannot.
 *
 * The arena is a chain of blocks, each with a header: the big copies placed from the bottom, the
 * small and the dynamic ones from the top (fromTop), a freed block merged with its free
 * neighbours.  Blocks never move: a pointer to a resource lives as long as the resource.
 * Whatever may load (res_get, heap_create) may expire: a pointer to a resource neither in use
 * nor pinned must be asked for again after it.  On the PC a freed block is filled with $A5
 * (HEAP_POISON), so that a pointer kept too long reads garbage and the oracle runs differ.
 */
#include <string.h>
#include "scumm.h"

#ifdef __m68k__
/* The Jaguar: the arena is a DRAM region of tools/memory_map.py (RES_HEAP), not .bss.  The
 * cartridges' (FOA, MI1: no cache, only the copies: inventory, flobjects, verbs, names; FOA's
 * oracle runs peak at 11 KB) is 64 KB; a CD title's is its cache. */
#include "mem_map.h"
#define HEAP_SIZE RES_HEAP_SIZE
#endif
#ifndef HEAP_SIZE
#ifdef __m68k__
#define HEAP_SIZE (256 * 1024)
#else
#define HEAP_SIZE (2048 * 1024)     /* the PC: the arena's capacity, heap_setSize uses a part */
#endif
#endif

typedef struct {
    uint32_t size;                  /* the whole block, header included, a multiple of 4 */
    uint8_t  type;                  /* RT_*; 0: free */
    uint8_t  pad;
    uint16_t idx;
} HeapBlock;

/* the resource table, one run of entries per type */
static const uint16_t typeCount[RT_COUNT] = {
    0, NUM_ARRAYS, NUM_INVENTORY, NUM_FLOBJECTS, NUM_VERBS, NUM_NEW_NAMES,
    NUM_ROOMS, NUM_GLOBAL_SCRIPTS, NUM_COSTUMES, NUM_SOUNDS, NUM_CHARSETS, NUM_FLOBSRC, 3
};
#define NUM_ENTRIES (NUM_ARRAYS + NUM_INVENTORY + NUM_FLOBJECTS + NUM_VERBS + NUM_NEW_NAMES + \
                     NUM_ROOMS + NUM_GLOBAL_SCRIPTS + NUM_COSTUMES + NUM_SOUNDS + NUM_CHARSETS + \
                     NUM_FLOBSRC + 3)
static uint16_t typeBase[RT_COUNT];
static uint8_t *addr[NUM_ENTRIES];
static uint32_t stamp[NUM_ENTRIES];         /* the use clock when last asked for */
static uint32_t useClock;
static uint8_t flags[NUM_ENTRIES];
#define F_LOCKED 1                          /* the scripts' lock: a preference */
#define F_PINNED 0xFE                       /* the pin count (in steps of 2) */

#ifdef __m68k__
#define arena ((uint32_t *)RES_HEAP)
#else
static uint32_t arena[HEAP_SIZE / 4];
#endif
static uint32_t heapSize = HEAP_SIZE < 765 * 1024 ? HEAP_SIZE : 765 * 1024;
static uint32_t used, peak;
static uint32_t nLoads, nExpired, bytesExpired;
static int quietFail;                       /* heap_scratchTry: no hole is not an error */
#ifndef __m68k__
uint32_t heapProf[4];                       /* the PC's: expires, entries looked at, in-use asks, chain steps */
#define HPROF(i, n) (heapProf[i] += (n))
#else
#define HPROF(i, n) ((void)0)
#endif

#define HDR ((uint32_t)sizeof(HeapBlock))
#define BLK(off) ((HeapBlock *)((uint8_t *)arena + (off)))

static int entry(int type, int idx)
{
    if (type <= 0 || type >= RT_COUNT || idx < 0 || idx >= typeCount[type])
        return -1;
    return typeBase[type] + idx;
}

static int isDynamic(int type)
{
    return type < RT_FIRST_CACHED;
}

void heap_setSize(uint32_t bytes)
{
    if (bytes > HEAP_SIZE)
        bytes = HEAP_SIZE;
    heapSize = bytes & ~3u;
}

uint32_t heap_size(void)
{
    return heapSize;
}

static void freeBlock(int e)
{
    uint32_t off, prev = 0xFFFFFFFFu;
    HeapBlock *b = (HeapBlock *)(addr[e] - HDR);
    plat_heapFreed(addr[e], b->size - HDR);      /* the GPU may still read it (the fence) */
#ifdef HEAP_POISON
    memset(addr[e], 0xA5, b->size - HDR);
#endif
    addr[e] = 0;
    used -= b->size - HDR;
    b->type = 0;
    /* merge every run of free blocks (the chain is walked from the start) */
    for (off = 0; off < heapSize; off += BLK(off)->size) {
        HPROF(3, 1);
        if (BLK(off)->type == 0 && prev != 0xFFFFFFFFu && BLK(prev)->type == 0) {
            BLK(prev)->size += BLK(off)->size;
            off = prev;
        }
        prev = off;
    }
}

/* the dynamic resources go; with 'all' the cached ones too (a fresh start) */
static void reset(int all)
{
    int t, i;
    if (all) {
        memset(addr, 0, sizeof(addr));
        memset(flags, 0, sizeof(flags));
        BLK(0)->size = heapSize;
        BLK(0)->type = 0;
        used = 0;
        return;
    }
    for (t = 1; t < RT_FIRST_CACHED; t++)
        for (i = 0; i < typeCount[t]; i++)
            heap_nuke(t, i);
}

void heap_reset(void)
{
    int t, n = 0;
    for (t = 1; t < RT_COUNT; t++) {
        typeBase[t] = (uint16_t)n;
        n += typeCount[t];
    }
    reset(1);
}

/* a load: the dynamic resources come from the save; the cache stays as it is */
void heap_resetDynamic(void)
{
    reset(0);
}

/* the dynamic resources in a save (our format, version 5 on): per resource its type, index,
 * size, bytes; type 0 ends.  A load replaces them all (ScummVM's loadResource). */
void heap_saveLoad(Ser *s)
{
    uint8_t type;
    uint16_t idx;
    uint32_t size;
    if (!s->loading) {
        uint32_t off = 0;
        while (off < heapSize) {
            HeapBlock *b = BLK(off);
            if (b->type && isDynamic(b->type)) {
                type = b->type;
                idx = b->idx;
                size = b->size - HDR;
                SER(s, type);
                SER(s, idx);
                SER(s, size);
                ser_bytes(s, (uint8_t *)b + HDR, size);
            }
            off += b->size;
        }
        type = 0;
        SER(s, type);
        return;
    }
    heap_resetDynamic();
    for (;;) {
        uint8_t *p;
        SER(s, type);
        if (s->err || !type)
            return;
        SER(s, idx);
        SER(s, size);
        p = heap_create(type, idx, size);
        if (!p) {
            s->err = 1;
            return;
        }
        ser_bytes(s, p, size);
    }
}

uint32_t heap_blockSize(const uint8_t *p)
{
    return ((const HeapBlock *)(p - HDR))->size - HDR;
}

uint8_t *heap_address(int type, int idx)
{
    int e = entry(type, idx);
    return e < 0 ? 0 : addr[e];
}

void heap_touch(int type, int idx)
{
    int e = entry(type, idx);
    if (e >= 0 && addr[e])
        stamp[e] = ++useClock;
}

uint32_t heap_used(void)
{
    return used;
}

void heap_stats(uint32_t *u, uint32_t *pk, uint32_t *loads, uint32_t *expired, uint32_t *expBytes)
{
    *u = used;
    *pk = peak;
    *loads = nLoads;
    *expired = nExpired;
    *expBytes = bytesExpired;
}

void heap_countLoad(void)
{
    nLoads++;
}

void heap_nuke(int type, int idx)
{
    int e = entry(type, idx);
    if (e < 0 || !addr[e])
        return;
    freeBlock(e);
    flags[e] &= F_PINNED;                        /* nukeResource drops the lock; a pin stays */
}

/* ResourceManager::lock / unlock / isLocked */
void heap_lock(int type, int idx)
{
    int e = entry(type, idx);
    if (e >= 0)
        flags[e] |= F_LOCKED;
}

void heap_unlock(int type, int idx)
{
    int e = entry(type, idx);
    if (e >= 0)
        flags[e] &= (uint8_t)~F_LOCKED;
}

int heap_isLocked(int type, int idx)
{
    int e = entry(type, idx);
    return e >= 0 && (flags[e] & F_LOCKED);
}

/* the port's: not expired while pinned (a count, for nested pins) */
void heap_pin(int type, int idx)
{
    int e = entry(type, idx);
    if (e >= 0 && (flags[e] & F_PINNED) != F_PINNED)
        flags[e] = (uint8_t)(flags[e] + 2);
}

void heap_unpin(int type, int idx)
{
    int e = entry(type, idx);
    if (e >= 0 && (flags[e] & F_PINNED))
        flags[e] = (uint8_t)(flags[e] - 2);
}

/* setResourceCounter(type, idx, RF_USAGE_MAX): the scripts' nuke, the first to go */
void heap_markOld(int type, int idx)
{
    int e = entry(type, idx);
    if (e >= 0 && addr[e])
        stamp[e] = 0;
}

/* the port's renumbering of a dynamic resource (the inventory moving down a slot) */
void heap_rename(int type, int from, int to)
{
    int a = entry(type, from), b = entry(type, to);
    if (a < 0 || b < 0 || a == b || !addr[a])
        return;
    heap_nuke(type, to);
    addr[b] = addr[a];
    stamp[b] = stamp[a];
    ((HeapBlock *)(addr[b] - HDR))->idx = (uint16_t)to;
    addr[a] = 0;
}

/* expireResources, once: the least recently used cached resource neither in use nor pinned
 * goes, an unlocked one before any locked one.  0 when nothing can go. */
static int expireOne(void)
{
    int t, i, pass, best = -1;
    for (pass = 0; pass < 2 && best < 0; pass++) {
        uint32_t oldest = 0xFFFFFFFFu;
        for (t = RT_FIRST_CACHED; t < RT_COUNT; t++)
            for (i = 0; i < typeCount[t]; i++) {
                int e = typeBase[t] + i;
                HPROF(1, 1);
                if (!addr[e] || (flags[e] & F_PINNED) || ((flags[e] & F_LOCKED) && !pass))
                    continue;
                if (stamp[e] < oldest)
                    HPROF(2, 1);
                if (stamp[e] >= oldest || scumm_resInUse(t, i))
                    continue;
                oldest = stamp[e];
                best = e;
            }
    }
    if (best < 0)
        return 0;
    HPROF(0, 1);
    nExpired++;
    bytesExpired += ((HeapBlock *)(addr[best] - HDR))->size - HDR;
    freeBlock(best);                         /* its lock stays: it comes back locked */
    return 1;
}

/* Where a block goes (session 11).  First fit from the bottom for every block left the cache
 * fragmented: at the user's out-of-memory on the hardware (play-through 4, 498 KB) and in the
 * PC's replays at smaller sizes, the arena was only ~60-70 % full, with the long-lived small
 * blocks (the arrays, flobjects, running global scripts: never expired, always in use)
 * scattered through it and no hole for a 50-65 KB room or costume.  Now the small ones, the
 * dynamic ones and the scratch blocks fill the arena from the top (the top of the highest hole
 * that fits), the big copies of the disc from the bottom (first fit).  The regression runs and
 * the user's four play-throughs: no out-of-memory down to 300 KB (first fit: 400). */
#define SMALL_BLOCK 8192

static int fromTop(int type, uint32_t need)
{
    return isDynamic(type) || type == RT_SCRATCH || need < SMALL_BLOCK;
}

/* a free block of need bytes: the lowest hole's bottom, or with 'top' the highest hole's top */
static uint8_t *place(uint32_t need, int top)
{
    uint32_t off, last = 0xFFFFFFFFu;
    for (off = 0; off < heapSize; off += BLK(off)->size) {
        HeapBlock *b = BLK(off);
        HPROF(3, 1);
        if (b->type || b->size < need)
            continue;
        if (top) {
            last = off;
            continue;
        }
        if (b->size - need >= HDR + 4) {     /* split: the rest stays free */
            BLK(off + need)->size = b->size - need;
            BLK(off + need)->type = 0;
            b->size = need;
        }
        return (uint8_t *)b;
    }
    if (last != 0xFFFFFFFFu) {               /* the top of the last free block that fits */
        HeapBlock *b = BLK(last);
        if (b->size - need >= HDR + 4) {
            uint32_t rest = b->size - need;
            b->size = rest;                  /* the bottom stays free */
            last += rest;
            BLK(last)->size = need;
        }
        BLK(last)->type = 0;
        return (uint8_t *)BLK(last);
    }
    return 0;
}

uint8_t *heap_create(int type, int idx, uint32_t size)
{
    return heap_createFill(type, idx, size, 0);
}

/* heap_create zeroing only from byte zeroFrom on: the bytes before it are about to be
 * written (a block read from the disc, res_get).  Session 7: zeroing every block the disc then
 * filled was 0.76 s of the golf's entry (~12 clk a byte on the 68000). */
uint8_t *heap_createFill(int type, int idx, uint32_t size, uint32_t zeroFrom)
{
    uint32_t need = (size + HDR + 3) & ~3u;
    int e = entry(type, idx);
    HeapBlock *b;
    if (e < 0) {
        plat_error("heap_create: bad resource");
        return 0;
    }
    heap_nuke(type, idx);                    /* createResource: nukeResource first */
    while ((b = (HeapBlock *)place(need, fromTop(type, need))) == 0)
        if (!expireOne()) {
            if (quietFail)
                return 0;
            {                                    /* what fills the arena (COM8 on the Jaguar) */
                uint32_t off;
                static const char *const nm[RT_COUNT] = { "-", "array", "inv", "flob", "verb",
                    "name", "ROOM", "SCRIPT", "COSTUME", "SOUND", "CHARSET", "FLOBSRC", "scratch" };
                plat_logf("heap: out of memory for %s %d (%u bytes); the arena (%u KB, %u used):",
                          nm[type], idx, (unsigned)size, (unsigned)(heapSize >> 10), (unsigned)used);
                for (off = 0; off < heapSize; off += BLK(off)->size) {
                    HeapBlock *h = BLK(off);
                    int e2 = h->type ? entry(h->type, h->idx) : -1;
                    plat_logf("  %6u %7u %-7s %3d%s%s%s", (unsigned)off, (unsigned)h->size,
                              nm[h->type], h->type ? h->idx : 0,
                              e2 >= 0 && h->type >= RT_FIRST_CACHED && h->type != RT_SCRATCH &&
                              scumm_resInUse(h->type, h->idx) ? " in-use" : "",
                              e2 >= 0 && (flags[e2] & F_LOCKED) ? " locked" : "",
                              e2 >= 0 && (flags[e2] & F_PINNED) ? " pinned" : "");
                }
            }
            plat_error("heap_create: out of memory");
            return 0;
        }
    b->type = (uint8_t)type;
    b->idx = (uint16_t)idx;
    used += b->size - HDR;
    if (used > peak)
        peak = used;
    addr[e] = (uint8_t *)b + HDR;
    stamp[e] = ++useClock;
    if (zeroFrom < b->size - HDR)              /* new byte[size + SAFETY_AREA]() */
        memset(addr[e] + zeroFrom, 0, b->size - HDR - zeroFrom);
    return addr[e];
}

/* The port's: a save's packed bytes on the CD title (no DRAM of their own: feasibility 3), a
 * block of the arena while the save is read or written, pinned, then freed.  Neither dynamic
 * nor a copy of the game's: never in a save, never expired, gone at a reset. */
uint8_t *heap_scratch(uint32_t size)
{
    return heap_scratchAt(0, size);
}

void heap_scratchFree(void)
{
    heap_scratchFreeAt(0);
}

/* Scratch block idx: 0 a save's bytes (above), 1 the temporary state (SO_ROOM_SAVEGAME: the
 * minigames of Snuckey's keep the game there while they run; session 10) */
/* heap_scratchAt that may fail: 0 when no hole is left after expiring what may go */
uint8_t *heap_scratchTry(int idx, uint32_t size)
{
    uint8_t *p;
    quietFail = 1;
    p = heap_scratchAt(idx, size);
    quietFail = 0;
    return p;
}

uint8_t *heap_scratchAt(int idx, uint32_t size)
{
    uint8_t *p = heap_createFill(RT_SCRATCH, idx, size, size);   /* written before it is read */
    if (p)
        heap_pin(RT_SCRATCH, idx);
    return p;
}

/* The temporary state packed into its 80 KB, the block cut to its size (~40-56 KB): the rest
 * free again while it waits for the load, through Sam & Max's map (session 12: PLAY10 ran out
 * of memory there, the pinned 80 KB splitting the arena).  The tail joins a free neighbour. */
void heap_scratchShrink(int idx, uint32_t size)
{
    const int e = entry(RT_SCRATCH, idx);
    HeapBlock *b;
    uint32_t need, off, prev = 0xFFFFFFFFu;
    if (e < 0 || !addr[e])
        return;
    b = (HeapBlock *)(addr[e] - HDR);
    need = (size + HDR + 3) & ~3u;
    if (b->size < need + HDR + 4)
        return;
    used -= b->size - need;
    BLK((uint32_t)((uint8_t *)b - (uint8_t *)arena) + need)->size = b->size - need;
    BLK((uint32_t)((uint8_t *)b - (uint8_t *)arena) + need)->type = 0;
    b->size = need;
    for (off = 0; off < heapSize; off += BLK(off)->size) {   /* merge, as freeBlock */
        if (BLK(off)->type == 0 && prev != 0xFFFFFFFFu && BLK(prev)->type == 0) {
            BLK(prev)->size += BLK(off)->size;
            off = prev;
        }
        prev = off;
    }
}

void heap_scratchFreeAt(int idx)
{
    if (!heap_address(RT_SCRATCH, idx))
        return;
    heap_unpin(RT_SCRATCH, idx);
    heap_nuke(RT_SCRATCH, idx);
}

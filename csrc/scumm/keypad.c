/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Samuele Voltan.  See LICENSE. */
/*
 * keypad.c - the Jaguar keypad as the game's own verb keys (the port's, not ScummVM's).
 *
 * The keypad is three columns of four (1 2 3 / 4 5 6 / 7 8 9 / * 0 #).  A key press becomes
 * the key the game itself gave a verb (verbOps SO_VERB_KEY, matched by checkExecVerbs), so the
 * press runs the original keyboard shortcut and nothing else.  Which verb a key means comes
 * from the verbs the game has up, not from a table:
 *  - the grid: the active verbs whose key is a letter, the three leftmost columns of their
 *    left edges and, among the verbs in those columns, the four topmost rows of their tops
 *    (MI1 DOS: Open Close Push Pull / Walk to Pick up Talk to Give / Use Look at Turn on Turn
 *    off, three columns of four, the keypad's own shape; a v5 nine-verb panel takes the top
 *    three rows).  What lies right of the panel stays out of it: MI1's inventory arrows
 *    ('q' 'a', x 149) and its items, whose keys are digits ('1'..'6', script 22).  The letters
 *    differ per language (Italian is not 'o' 'c' ...), the positions do not;
 *  - digits: no letter-keyed verb up, but one whose key is a digit (MI1's dialogue choices
 *    '1', '2', ...: the twelve verbs are saved then): the keypad sends its own character,
 *    '*' and '#' nothing;
 *  - no active verb with a key at all (the Dial-A-Pirate wheel, before any verb exists: its
 *    input script 155 reads the digits '0'..'9' and Backspace; "Press ENTER" before it takes
 *    any input): the keypad is a keyboard's digits, '*' Backspace (8), '#' Return (13).
 * "Active" is what checkExecVerbs accepts: verbid, curmode 1, saveid 0.
 * With the grid up, a key it leaves free may send a game's shortcut (GameDesc.keypadZero: the
 * 0 is Indy4's 'i', the IQ points).
 * PLAY (csrc/jag/jag_main.c), not here: '#' held turns the D-pad's up and down into the
 * inventory arrows' own keys (Indy4's verbs 111 and 112: '>' 62 and '<' 60), the cursor still.
 * (Session 10: with the digit rule first, the first item picked up turned the keypad into the
 * inventory's digits, seen by the user in the first play-through.)
 */
#include "scumm.h"

#define GRID_COLS 3
#define GRID_ROWS 4

static int active_key(const VerbSlot *vs)
{
    return vs->verbid && vs->curmode == 1 && vs->saveid == 0 && vs->key;
}

/* insert v into the sorted set s[0..*n), at most max entries; 0 if it does not fit */
static int add_sorted(int16_t *s, int *n, int max, int16_t v)
{
    int i, j;
    for (i = 0; i < *n && s[i] < v; i++)
        ;
    if (i < *n && s[i] == v)
        return 1;
    if (*n == max)
        return 0;
    for (j = *n; j > i; j--)
        s[j] = s[j - 1];
    s[i] = v;
    (*n)++;
    return 1;
}

static int is_digit(int key)
{
    return key >= '0' && key <= '9';
}

/* FOA's verbs are centred text: one column's left edges differ by a few pixels (Give 15, Open
 * 14, Close 12; rows 14 apart).  Left edges no more than COL_GAP from the one before are one
 * column, tops no more than ROW_GAP one row (session 4: FOA's keypad picked the verbs at
 * random); a verb whose top is below the screen (FOA's hidden "Walk to", y 210) is not on the
 * panel. */
#define COL_GAP 16                           /* left edges: centred text */
#define ROW_GAP 4                            /* tops: one row shares its y */

static int on_panel(const VerbSlot *vs)
{
    return active_key(vs) && !is_digit(vs->key) && vs->y < 200;
}

/* the cluster of v in the sorted set s[0..n): the count of gaps wider than gap before
 * it; -1 if v is not in s */
static int cluster_of(const int16_t *s, int n, int16_t v, int gap)
{
    int i, c = 0;
    for (i = 0; i < n; i++) {
        if (i && s[i] - s[i - 1] > gap)
            c++;
        if (s[i] == v)
            return c;
    }
    return -1;
}

/* key: 0-9, 10 '*', 11 '#' (KEY_B_* on the Jaguar).  Returns the ASCII to press, 0 = none. */
int scumm_keypadKey(int key)
{
    static const uint8_t col_of[12] = { 1, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 2 };
    static const uint8_t row_of[12] = { 3, 0, 0, 0, 1, 1, 1, 2, 2, 2, 3, 3 };
    int16_t xs[NUM_VERBS], ys[NUM_VERBS];
    int nx = 0, ny = 0, i, digits = 0;
    if (key < 0 || key > 11)
        return 0;
    if (key == 1 && g.game->keypadOne)           /* a game's fixed key (Sam & Max 'q') */
        return g.game->keypadOne;
    for (i = 1; i < NUM_VERBS; i++) {
        const VerbSlot *vs = &g.verbs[i];
        if (!active_key(vs))
            continue;
        if (is_digit(vs->key))
            digits = 1;
        else if (on_panel(vs))
            add_sorted(xs, &nx, NUM_VERBS, vs->x);
    }
    /* the leftmost three columns (clusters of left edges), then the topmost four rows of the
     * verbs in them */
    for (i = 1; i < NUM_VERBS; i++) {
        const VerbSlot *vs = &g.verbs[i];
        if (on_panel(vs)) {
            const int c = cluster_of(xs, nx, vs->x, COL_GAP);
            if (c >= 0 && c < GRID_COLS)
                add_sorted(ys, &ny, NUM_VERBS, vs->y);
        }
    }
    if (nx > 0) {
        for (i = 1; i < NUM_VERBS; i++) {
            const VerbSlot *vs = &g.verbs[i];
            if (on_panel(vs) && cluster_of(xs, nx, vs->x, COL_GAP) == col_of[key] &&
                cluster_of(ys, ny, vs->y, ROW_GAP) == row_of[key] && row_of[key] < GRID_ROWS)
                return vs->key;
        }
        /* a key left over by the grid: the game's own shortcut for the keypad's 0, if any
         * (Indy4: 'i', the IQ points; session 5, the user's choice) */
        if (key == 0 && g.game->keypadZero)
            return g.game->keypadZero;
        return 0;
    }
    if (digits)
        return key <= 9 ? '0' + key : 0;
    return key <= 9 ? '0' + key : key == 10 ? 8 : 13;      /* no keyed verb: a keyboard */
}

/* The inventory's arrows (PLAY: '#' held with the D-pad up or down): the letter-keyed verbs
 * right of the grid's three columns, shown or dimmed (Indy4's 111 '>' and 112 '<' at x 147,
 * MI1's 'q' and 'a' at x 149): the topmost is up, the lowest down, so a dimmed one is never
 * taken for the other.  Its key if it is active, 0 otherwise (none, or dimmed: the end of the
 * list, as a click on it would do nothing). */
int scumm_keypadArrow(int down)
{
    int16_t xs[NUM_VERBS];
    int nx = 0, i, gridRight = -1, best = 0;
    for (i = 1; i < NUM_VERBS; i++)
        if (on_panel(&g.verbs[i]))
            add_sorted(xs, &nx, NUM_VERBS, g.verbs[i].x);
    for (i = 0; i < nx; i++)                     /* the right edge of the three columns */
        if (cluster_of(xs, nx, xs[i], COL_GAP) < GRID_COLS)
            gridRight = xs[i];
    if (gridRight < 0)
        return 0;
    for (i = 1; i < NUM_VERBS; i++) {
        const VerbSlot *vs = &g.verbs[i];
        if (!vs->verbid || !vs->curmode || vs->saveid || !vs->key || is_digit(vs->key) ||
            vs->y >= 200 || vs->x <= gridRight + COL_GAP)
            continue;
        if (!best || (down ? vs->y > g.verbs[best].y : vs->y < g.verbs[best].y))
            best = i;
    }
    return best && g.verbs[best].curmode == 1 ? g.verbs[best].key : 0;
}

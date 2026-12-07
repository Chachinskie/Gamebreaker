/*
 * What the game counts in steps, at step rates above 60 (GB_GAME_HZ).
 *
 * The game advances one step per drawn frame and turns most of its times into
 * steps with the rate it is told (sub_00164710 in recomp_manual.c). Some of
 * its code leaves them in steps of a sixtieth of a second instead, so at 120
 * those parts ran twice as fast: the parts of the players' moves that the
 * animation scripts give a length (shots, steals, tricks, dunks), the blends
 * between two moves, the crowd, the nets, the score text, the pulses of the
 * score display and the menus, the ball's trail and the camera shake.
 *
 * Every function changed here is reached through a function pointer, so the
 * changes are made where recomp_lookup_manual() resolves one; no lifted code
 * is different and nothing has to be lifted again. Three ways:
 *
 *   scaled   the length is turned into steps of the present rate, so the
 *            motion has a pose for every step (moves, blends, shake).
 *   held     the function runs, or the counter counts, only on the steps that
 *            complete a sixtieth of a second, and what it does there is what
 *            it does at 60.
 *   undone   on the other steps a function that also draws runs as always and
 *            what it changed is put back.
 *
 * At 60 and below nothing here acts: gb_rate_lookup() returns NULL.
 *
 * Addresses are for the pinned executable.
 *
 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>

#include <xbox/xboxrecomp.h>   /* RECOMP_TLS */
#include "gb_log.h"
#include "gb_rate.h"

recomp_func_t recomp_lookup(uint32_t xbox_va);  /* lifted code's dispatch table */
int gb_game_hz(void);                           /* recomp_manual.c */
extern RECOMP_TLS uint32_t g_esp;
extern RECOMP_TLS uint32_t g_eax, g_ecx, g_edx;
extern ptrdiff_t g_xbox_mem_offset;

#define MEM32(va) (*(volatile uint32_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define MEM16(va) (*(volatile uint16_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define MEM8(va)  (*(volatile uint8_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define MEMP(va)  ((void *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

#define RATE_INT   0x002DDC78u      /* the display record's rate: integer, */
#define RATE_FLOAT 0x002DDC7Cu      /* and float */
#define GAME       0x002C40E4u      /* the match object's pointer */

/* What is on. All of it, except in a working build's comparison runs. */
#define FIX_MOVES  1u
#define FIX_HUD    2u
#define FIX_CROWD  4u
#define FIX_NET    8u
#define FIX_SHAKE  16u
#define FIX_TRAIL  32u
#define FIX_MENUS  64u

static struct {
    int hz, acc;
    int tick;                       /* this step completes a sixtieth of a second */
    unsigned fix;
} s_rate = { 0, 0, 1, 0xFFFFFFFFu };


static float memf(uint32_t va)
{
    uint32_t b = MEM32(va);
    float f;
    memcpy(&f, &b, 4);
    return f;
}

static void put_memf(uint32_t va, float f)
{
    uint32_t b;
    memcpy(&b, &f, 4);
    MEM32(va) = b;
}

static int fix_on(unsigned bit)
{
    return s_rate.hz > 60 && (s_rate.fix & bit);
}

/* Not this step: the function's return, for one with no stack arguments. */
static void not_this_step(void)
{
    g_esp += 4;
}

/* The function as it is at 60: the rate it asks for reads 60 meanwhile. */
static void call_at_60(uint32_t va)
{
    uint32_t i = MEM32(RATE_INT), f = MEM32(RATE_FLOAT);
    MEM32(RATE_INT) = 60;
    MEM32(RATE_FLOAT) = 0x42700000u;
    recomp_lookup(va)();
    MEM32(RATE_INT) = i;
    MEM32(RATE_FLOAT) = f;
}

/* ── The players' moves ────────────────────────────────────────
 *
 * A player's animation is run by small scripts of one-byte operations; the
 * interpreter (guest 0x00078BE0, once a step for each channel) calls each
 * operation's handler through the table at 0x0027A070, cdecl: the owner at
 * [esp + 4], the channel at [esp + 8], the script's next byte at channel
 * +0x20. Time enters only here, as the steps the operation is given.
 *
 *   0D  play to a frame in N steps. N from the script is scaled by the game's
 *       own conversion, which runs only when the integer rate is exactly 50
 *       (0x00079B45), so that is what it reads for the one call; the factor
 *       comes from the float rate beside it. N from a flight time is already
 *       in steps of the rate.
 *   0E, 12, 28  blends: the length is an operand byte.
 *   0C  the rest of a clip, when the code that set it up gave its length.
 *   2B  a loop at a ratio given in the script.
 *   26  a player's timer for an interaction, in script steps. */

static int8_t scaled(int8_t v)
{
    int n = (int)v * s_rate.hz / 60;
    if (v == 0)
        return 0;
    return (int8_t)(n > 127 ? 127 : n < -127 ? -127 : n == 0 ? (v > 0 ? 1 : -1) : n);
}

static void op_with_byte(uint32_t handler, uint32_t at)
{
    uint8_t was = MEM8(at);
    if ((int8_t)was > 0)
        MEM8(at) = (uint8_t)scaled((int8_t)was);
    recomp_lookup(handler)();
    MEM8(at) = was;
}

static void op_0d(void)
{
    uint32_t ch = MEM32(g_esp + 8), pc = MEM32(ch + 0x20), at = pc + 1, rate, ball;
    uint8_t was;

    if ((int8_t)MEM8(pc) == -18)                    /* a frame number follows: N is one further */
        at++;
    was = MEM8(at);
    if ((int8_t)was == -17) {                       /* a reach, which is scaled, plus a number of steps */
        at++;
        was = MEM8(at);
        MEM8(at) = (uint8_t)scaled((int8_t)was);
    } else if ((int8_t)was == -3 && at == pc + 1 && (int8_t)MEM8(pc) > 1) {
        ball = MEM32(MEM32(GAME) + 0x114);          /* the ball not in flight: half the frames */
        if (MEM32(ball + 0x170) != 4)
            MEM8(at) = (uint8_t)(MEM8(pc) >> 1);
    }
    rate = MEM32(RATE_INT);
    MEM32(RATE_INT) = 50;
    recomp_lookup(0x000799A0u)();
    MEM32(RATE_INT) = rate;
    MEM8(at) = was;
}

static void op_0e(void)
{
    static const int8_t prefix[6] = { -14, -8, -20, -11, -12, -13 };
    uint32_t at = MEM32(MEM32(g_esp + 8) + 0x20);
    int k;
    for (k = 0; k < 6; k++)                         /* the length follows the prefixes, in this order */
        if ((int8_t)MEM8(at) == prefix[k])
            at++;
    op_with_byte(0x00079C50u, at);
}

static void op_12(void) { op_with_byte(0x0007A6C0u, MEM32(MEM32(g_esp + 8) + 0x20) + 1); }
static void op_28(void) { op_with_byte(0x000789E0u, MEM32(MEM32(g_esp + 8) + 0x20)); }

/* 0C plays the rest of a clip at a ratio. Its ratio -1 takes a length in steps
 * and the frames a step from the code that set the move up (channel +0x30 and
 * +0x4C). Everywhere else that code gives both for the rate; the two
 * operations of the walks into place and the poses before tip-off (script
 * 0x0030667C and 0x003066AD) get the frames a step for the rate and the length
 * for 60, so at 120 those clips stopped halfway and jumped to their last pose,
 * and the players walked on twice as fast. The length is scaled for the call. */
static void op_0c(void)
{
    uint32_t ch = MEM32(g_esp + 8), at = MEM32(ch + 0x20), n = MEM32(ch + 0x30);
    if ((at == 0x0030667Du || at == 0x003066AEu) && MEM32(at) == MEM32(0x0022C0B0u)
        && (int32_t)n > 0 && n < 0x01000000u) {
        MEM32(ch + 0x30) = n * (uint32_t)s_rate.hz / 60u;
        recomp_lookup(0x00079770u)();
        MEM32(ch + 0x30) = n;
        return;
    }
    recomp_lookup(0x00079770u)();
}

/* 2B loops a clip at a ratio of steps a frame, a float in the script. Unlike
 * 0C beside it, the handler does not multiply the ratio by the rate (only the
 * ratio -1, "the speed set by code", is already in steps of the rate). The
 * standing and waiting loops use it, so they swayed twice as fast. */
static void op_2b(void)
{
    uint32_t at = MEM32(MEM32(g_esp + 8) + 0x20), was = MEM32(at), keep = MEM32(0x0022C0B0u);
    float r = memf(at) * (float)s_rate.hz / 60.0f;
    if (was != keep && r == r) {                    /* not -1, not a NaN */
        put_memf(at, r);
        if (MEM32(at) == keep)                      /* never turn a ratio into -1 */
            MEM32(at) = was;
    }
    recomp_lookup(0x000798D0u)();
    MEM32(at) = was;
}

static void op_26(void)                             /* up to 97 steps: more than a byte holds when scaled */
{
    uint32_t owner = MEM32(g_esp + 4), n = MEM8(MEM32(MEM32(g_esp + 8) + 0x20) + 2);
    recomp_lookup(0x000757D0u)();
    if (n - 1u < 127u && MEM32(owner + 0x1A4) == n)
        MEM32(owner + 0x1A4) = n * (uint32_t)s_rate.hz / 60u;
}

/* ── The score display ─────────────────────────────────────────
 *
 * Its parts are kept objects: their size, transparency and scale are set by
 * the step and drawn later. The children are a list of pointers at +0x3C to
 * +0x40, each with its number at +0x34. */

static uint32_t hud_child(uint32_t hud, unsigned id)
{
    uint32_t p = MEM32(hud + 0x3C), end = MEM32(hud + 0x40);
    for (; p != end && end - p < 0x4000u; p += 4) {
        uint32_t c = MEM32(p);
        if (c && MEM16(c + 0x34) == id)
            return c;
    }
    return 0;
}

/* The scale of the points shown beside the score: from 0.35 up for 50 steps,
 * then down until two seconds are over. The length reads the rate, the two
 * amounts do not. The scale the step will leave is worked out from the time
 * and what the step will add is taken off before it. */
static uint32_t hud_points_before(uint32_t hud, unsigned id, uint32_t counter, uint32_t *was)
{
    uint32_t k = MEM32(hud + counter), el = hud_child(hud, id);
    float n, up = memf(0x00249188u), down = memf(0x0022F378u);

    if (!el || k == 0 || k >= 2u * (uint32_t)s_rate.hz)
        return 0;
    n = (float)k * 60.0f / (float)s_rate.hz;
    *was = MEM32(el + 0xA8);
    put_memf(el + 0xA8, 0.35f + up * (n < 50.0f ? n : 50.0f) - down * (n > 50.0f ? n - 50.0f : 0.0f)
                        - (k <= 50u ? up : -down));
    return el;
}

/* A bar's width goes towards its value by a fixed amount a step: put back. */
typedef struct { uint32_t el, size[2], uv[8]; } hud_bar_t;

static void hud_bar_before(uint32_t hud, unsigned id, hud_bar_t *b)
{
    b->el = hud_child(hud, id);
    if (!b->el)
        return;
    memcpy(b->size, MEMP(b->el + 0x48), sizeof b->size);
    memcpy(b->uv, MEMP(b->el + 0xBC), sizeof b->uv);
}

static void hud_bar_after(hud_bar_t *b)
{
    uint32_t eax = g_eax, ecx = g_ecx, edx = g_edx;
    float was, d;

    if (!b->el)
        return;
    memcpy(&was, &b->size[0], 4);
    d = memf(b->el + 0x48) - was;
    if (d == 0.0f || d > 0.25f || d < -1.0f)        /* only that: a bar that was set keeps what it got */
        return;
    memcpy(MEMP(b->el + 0x48), b->size, sizeof b->size);
    memcpy(MEMP(b->el + 0xBC), b->uv, sizeof b->uv);
    g_ecx = b->el;                                  /* the object's "my size changed" */
    g_esp -= 4;
    MEM32(g_esp) = 0x000EB1D4u;
    recomp_lookup(MEM32(MEM32(b->el) + 0x54))();
    g_eax = eax;
    g_ecx = ecx;
    g_edx = edx;
}

/* The match's score display, one step (thiscall, no arguments). */
static void hud_step(void)
{
    /* Transparency goes down by this much a step, from its own last value. */
    static const struct { uint8_t id, by; } pulse[] = {
        { 0x3C, 3 }, { 0x3D, 3 }, { 0x3E, 3 }, { 0x0D, 3 }, { 0x0C, 3 }, { 0x3A, 3 }, { 0x3B, 3 },
        { 0x20, 4 }, { 0x21, 4 }, { 0x25, 4 }, { 0x24, 4 },
    };
    enum { PULSES = sizeof pulse / sizeof pulse[0] };
    uint32_t hud = g_ecx, el[PULSES], was[PULSES] = { 0 }, grow[2] = { 0, 0 }, call = 0;
    uint32_t pts[2], pts_was[2] = { 0, 0 }, pts_k[2] = { 0, 0 }, k;
    hud_bar_t bar[2];
    int off = fix_on(FIX_HUD) && !s_rate.tick;
    unsigned i;

    pts[0] = pts[1] = 0;
    if (fix_on(FIX_HUD)) {
        pts_k[0] = MEM32(hud + 0x154);
        pts_k[1] = MEM32(hud + 0x150);
        pts[0] = hud_points_before(hud, 0, 0x154, &pts_was[0]);
        pts[1] = hud_points_before(hud, 1, 0x150, &pts_was[1]);
    }
    if (off) {
        for (i = 0; i < PULSES; i++) {
            el[i] = hud_child(hud, pulse[i].id);
            if (el[i]) {
                was[i] = MEM8(el[i] + 0x51);
                MEM8(el[i] + 0x51) = (uint8_t)(was[i] + pulse[i].by);
            }
        }
        for (i = 0; i < 2; i++) {                   /* a score's grow and shrink, counted from 70 */
            grow[i] = MEM32(hud + 0x178 + 4 * i);
            MEM32(hud + 0x178 + 4 * i) = 0xFFFFFFFFu;
            hud_bar_before(hud, 0x34 + i, &bar[i]);
        }
        call = MEM32(hud + 0x21C);                  /* a bar emptying, and which */
        MEM32(hud + 0x21C) = 0xFFFFFFFFu;
    }

    recomp_lookup(0x001316B0u)();

    if (off) {
        for (i = 0; i < PULSES; i++)
            if (el[i] && MEM8(el[i] + 0x51) == (uint8_t)(was[i] + pulse[i].by))
                MEM8(el[i] + 0x51) = (uint8_t)was[i];
        for (i = 0; i < 2; i++) {
            if (MEM32(hud + 0x178 + 4 * i) == 0xFFFFFFFFu)
                MEM32(hud + 0x178 + 4 * i) = grow[i];
            hud_bar_after(&bar[i]);
        }
        if (MEM32(hud + 0x21C) == 0xFFFFFFFFu)
            MEM32(hud + 0x21C) = call;
    }
    for (i = 0; i < 2; i++) {
        k = MEM32(hud + (i ? 0x150 : 0x154));
        if (pts[i] && k == pts_k[i])                /* not shown this step */
            MEM32(pts[i] + 0xA8) = pts_was[i];
    }
}

/* ── Held to sixty a second, the rate reading 60 inside ────────
 *
 * Whole update functions (thiscall, no arguments) that only move their own
 * object: the pulse of a menu's highlight, a menu arrow's flash. */

static void held(unsigned fix, uint32_t va)
{
    if (!fix_on(fix))
        recomp_lookup(va)();
    else if (s_rate.tick)
        call_at_60(va);
    else
        not_this_step();
}

static void menu_arrow(void)
{
    held(FIX_MENUS, 0x000C6460u);
}

static void menu_pulse(void)
{
    held(FIX_MENUS, 0x000CEFF0u);
}

/* The ball's trails take a sample a step and keep a fixed number of them. The
 * effect's own count (+0x60) goes down every step as it did. */
static void trail(uint32_t va)
{
    uint32_t self = g_ecx;
    if (fix_on(FIX_TRAIL) && !s_rate.tick) {
        if ((int32_t)MEM32(self + 0x60) > 0)
            MEM32(self + 0x60)--;
        not_this_step();
    } else if (fix_on(FIX_TRAIL)) {
        call_at_60(va);
    } else {
        recomp_lookup(va)();
    }
}

static void trail_a(void) { trail(0x000B9840u); }
static void trail_b(void) { trail(0x000B4D30u); }

/* ── The crowd and the nets ────────────────────────────────────
 *
 * Both are moved by the function that draws them. The crowd has a flag of the
 * game's own that draws it without moving it. A net is put back as it was:
 * its points, velocities and contacts are in the object. */

static void crowd(void)
{
    uint8_t was = MEM8(0x002DDFD0u);
    int off = fix_on(FIX_CROWD) && !s_rate.tick;
    if (off)
        MEM8(0x002DDFD0u) = 1;
    recomp_lookup(0x001683B0u)();
    if (off)
        MEM8(0x002DDFD0u) = was;
}

#define NET_FROM 0xA8u
#define NET_SIZE (0x1440u - NET_FROM)

static void net(void)
{
    static uint8_t keep[NET_SIZE];
    uint32_t self = g_ecx, obj = MEM32(self + 0x50);
    int off = fix_on(FIX_NET) && !s_rate.tick && obj;
    if (off)
        memcpy(keep, MEMP(obj + NET_FROM), NET_SIZE);
    recomp_lookup(0x0016AFD0u)();
    if (off)
        memcpy(MEMP(obj + NET_FROM), keep, NET_SIZE);
}


/* ── ───────────────────────────────────────────────────────── */

static void rate_init(void)
{
    s_rate.hz = gb_game_hz();
    /* The camera shake's length, in steps: the one figure all its starts use. */
    if (fix_on(FIX_SHAKE) && MEM32(0x002A9BACu) == 40u)
        MEM32(0x002A9BACu) = 40u * (uint32_t)s_rate.hz / 60u;
}

void gb_rate_step(void)
{
    if (!s_rate.hz)
        rate_init();
    if (s_rate.hz > 60) {
        s_rate.acc += 60;
        s_rate.tick = s_rate.acc >= s_rate.hz;
        if (s_rate.tick)
            s_rate.acc -= s_rate.hz;
    }
}

recomp_func_t gb_rate_lookup(uint32_t va)
{
    int on = s_rate.hz > 60;
    if (!on || va < 0x00075000u || va >= 0x0016B000u)
        return (recomp_func_t)0;
    switch (va) {
    case 0x000799A0u: return fix_on(FIX_MOVES) ? op_0d : (recomp_func_t)0;
    case 0x00079C50u: return fix_on(FIX_MOVES) ? op_0e : (recomp_func_t)0;
    case 0x0007A6C0u: return fix_on(FIX_MOVES) ? op_12 : (recomp_func_t)0;
    case 0x000789E0u: return fix_on(FIX_MOVES) ? op_28 : (recomp_func_t)0;
    case 0x000757D0u: return fix_on(FIX_MOVES) ? op_26 : (recomp_func_t)0;
    case 0x000798D0u: return fix_on(FIX_MOVES) ? op_2b : (recomp_func_t)0;
    case 0x00079770u: return fix_on(FIX_MOVES) ? op_0c : (recomp_func_t)0;
    case 0x001316B0u: return hud_step;
    case 0x000B9840u: return trail_a;
    case 0x000B4D30u: return trail_b;
    case 0x000CEFF0u: return menu_pulse;
    case 0x000C6460u: return menu_arrow;
    case 0x001683B0u: return crowd;
    case 0x0016AFD0u: return net;
    }
    return (recomp_func_t)0;
}

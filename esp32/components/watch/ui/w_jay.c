/* SPDX-License-Identifier: Apache-2.0 */
#include "w_jay.h"

#include <math.h>
#include <string.h>

#include "w_raster.h"
#include "w_theme.h"
#include "w_ui.h"

/* Poses are in "units": his body is about 250 wide, the origin is his chest, x
 * to the right, y down. His shapes (w_jay_art.h) are in the finer units of
 * the drawing and are turned into these by from_art(). */
#define U_BODY 125.0f
#define U_FEET 147.0f     /* y of the ground */
#define BOX_W 500.0f      /* the object's box in units */
#define BOX_H 525.0f
#define ORG_X 235.0f      /* the origin inside the box */
#define ORG_Y 315.0f
#define FRAME_MS 33
#define PI_F 3.14159265f

#define ART 0.4065f       /* units per unit of the drawing */
#define ART_X 500.0f      /* where the origin is in the drawing */
#define ART_GROUND 972.0f

enum {
    K_HI, K_MASK, K_WING, K_DARK, K_PALE, /* his feathers, from PAL */
    K_CREAM, K_EYE, K_BEAK, K_LEG, K_MOUTH, K_TONGUE, K_GLINT,
    K_PINK, K_WHITE, K_AMBER, K_CORAL, K_BLUE, K_HAT, K_BRIM, K_GOLD, K_RED,
    K_SKY, K_NUT, K_NUTDOT, K_COUNT
};
#define FEATHERS 5

typedef struct {
    const int16_t *xy;
    uint8_t n, colour, width; /* width 0: filled */
} part_t;
#include "w_jay_art.h"
#define ART_MAX 128       /* points in a part */

static const uint32_t PAL[W_JAY_COLOURS][FEATHERS] = {
    {0x2A8BFC, 0x0F4FBF, 0x1F62DA, 0x1546A6, 0xA9C6EA}, /* blue */
    {0xF576B4, 0xB83279, 0xDB4F98, 0x9E2866, 0xF3BFDA}, /* pink */
    {0x9B72FA, 0x5A32BE, 0x7A4FDE, 0x4B299F, 0xD0C0F5}, /* purple */
    {0x45C888, 0x157A4B, 0x27A066, 0x10633C, 0xB4E6CC}, /* green */
    {0xFB6A55, 0xB02A1D, 0xD9432F, 0x8F2117, 0xF5C0B6}, /* red */
};
static const uint32_t COL[K_COUNT] = {
    [K_CREAM] = 0xE6D3B8, [K_EYE] = 0x04205C,   [K_BEAK] = 0xF2AE0A,  [K_LEG] = 0xD98A0A,  [K_MOUTH] = 0x7F2A01,
    [K_TONGUE] = 0xD9592C, [K_GLINT] = 0xF4EEE8, [K_PINK] = W_PINK,    [K_WHITE] = W_WHITE, [K_AMBER] = W_AMBER,
    [K_CORAL] = W_CORAL,   [K_BLUE] = W_BLUE,    [K_HAT] = 0x5B3A9E,   [K_BRIM] = 0x3A2268, [K_GOLD] = 0xFFC83D,
    [K_RED] = 0xC8202F,    [K_SKY] = 0x6FD3F5,   [K_NUT] = 0xE5A24A,   [K_NUTDOT] = 0xB87524,
};
static int s_pal;

typedef struct {
    float dx, dy;         /* whole bird, units */
    float rot;            /* whole bird about the body centre, radians */
    float sx, sy;         /* squash and stretch about the ground */
    float tilt;           /* head about the neck */
    float crest;          /* crest length, 1 at rest */
    float eye;            /* 1 open, 0 shut */
    uint8_t eye_mode;     /* 0 round, 1 happy arc, 2 asleep */
    float gx, gy;         /* where the eye looks, units */
    float beak;           /* 0 shut, 1 wide */
    float wing;           /* both wings out: 0 at his sides, -0.9 spread, on to -1.6 high */
    uint8_t wave;         /* only one wing goes up */
    uint8_t cheer;        /* three strokes beside his head */
    float drop;           /* head sunk, units */
    float leg_l, leg_r;   /* feet lifted, units */
    float nut_y;          /* the falling peanut; < -900 hidden */
    uint8_t zzz;
} pose_t;

typedef struct {
    lv_obj_t *obj;
    float s;               /* pixels per unit */
    int mode, hat, level;
    int trick;
    uint32_t t0;           /* tick the trick started */
    lv_timer_t *frame;     /* runs only during a burst */
    lv_timer_t *quirk;     /* one shot: the next idle quirk */
    pose_t pose;
    w_raster_t pic;
    bool stale, eyes_stale; /* pic is to be drawn again, all of it or the eyes */
    w_jay_cb_t cb;
    bool touch, caught, napping;
    uint8_t giggles;
    uint32_t giggle_t0;
    uint32_t seed;
} jay_t;

static uint32_t s_frames, s_pixels;

static const uint16_t TRICK_MS[W_JAY_TRICKS] = {
    [W_JAY_BOING] = 1300, [W_JAY_GIGGLE] = 1100, [W_JAY_LAUGH] = 2800, [W_JAY_TWIRL] = 1300,
    [W_JAY_DANCE] = 2800, [W_JAY_FEED] = 3000,   [W_JAY_HAPPY] = 1000, [W_JAY_FLIP] = 1200,
    [W_JAY_SPIN] = 1400,  [W_JAY_WAVE] = 1600,   [W_JAY_BLINK] = 170,  [W_JAY_TILT] = 1500,
    [W_JAY_CREST] = 600,  [W_JAY_YAWN] = 1300,
};
#define FEED_FALL_MS 550 /* the peanut's fall, as on the round watch */

int w_jay_trick_ms(int trick)
{
    return trick > 0 && trick < W_JAY_TRICKS ? TRICK_MS[trick] : 0;
}

void w_jay_stats(uint32_t *frames, uint32_t *pixels)
{
    if (frames)
        *frames = s_frames;
    if (pixels)
        *pixels = s_pixels;
}

static jay_t *jay_of(lv_obj_t *o)
{
    return (jay_t *)lv_obj_get_user_data(o);
}

static uint32_t rnd(jay_t *j)
{
    j->seed ^= j->seed << 13;
    j->seed ^= j->seed >> 17;
    j->seed ^= j->seed << 5;
    return j->seed;
}

/* ---- poses --------------------------------------------------------------- */

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}
static float ease(float v) /* smooth in and out */
{
    v = clamp01(v);
    return v * v * (3 - 2 * v);
}
/* 0 → 1 → 0 across [a, b]. */
static float bump(float t, float a, float b)
{
    if (t <= a || t >= b)
        return 0;
    return sinf(PI_F * (t - a) / (b - a));
}
/* A spring settling to 0: 1 at t = 0. */
static float spring(float t, float hz, float damp)
{
    if (t < 0)
        return 0;
    return expf(-damp * t) * cosf(2 * PI_F * hz * t);
}

#define REST_TILT -0.157f /* his head is a little to one side */

static void pose_rest(const jay_t *j, pose_t *p)
{
    memset(p, 0, sizeof(*p));
    p->sx = p->sy = 1;
    p->crest = 1;
    p->eye = 1;
    p->nut_y = -1000;
    p->tilt = REST_TILT;
    switch (j->mode) {
    case W_JAY_LISTEN:
        p->tilt += 0.24f;
        p->gx = -3;
        p->gy = -2;
        break;
    case W_JAY_THINK:
        p->tilt += -0.10f;
        p->gx = 2;
        p->gy = -5;
        break;
    case W_JAY_SPEAK:
        p->beak = 0.15f + 0.85f * (float)j->level / 100.0f;
        break;
    case W_JAY_SLEEP:
        p->eye_mode = 2;
        p->tilt = 0.07f;
        p->drop = 10;
        p->sy = 0.97f;
        p->sx = 1.02f;
        p->zzz = 3;
        break;
    case W_JAY_GLAD:
        p->tilt = 0;
        p->eye_mode = 1;
        p->beak = 1;
        p->wing = -0.9f;
        p->cheer = 1;
        break;
    default:
        break;
    }
}

/* A hop: crouch, jump to `height`, land with a squash. t and len in seconds. */
static void hop(pose_t *p, float t, float start, float air, float height)
{
    float pre = 0.14f;
    if (t < start) {
        float k = bump(t, start - pre, start + pre) * 0.5f + (t > start - pre ? ease((t - (start - pre)) / pre) * 0.5f : 0);
        p->sy *= 1 - 0.14f * clamp01(k);
        p->sx *= 1 + 0.10f * clamp01(k);
    } else if (t < start + air) {
        float k = (t - start) / air;
        p->dy -= height * 4 * k * (1 - k);
        float stretch = 0.10f * (1 - 2 * fabsf(k - 0.5f));
        p->sy *= 1 + stretch;
        p->sx *= 1 - stretch * 0.6f;
    } else {
        float k = spring(t - (start + air), 3.2f, 7.0f);
        p->sy *= 1 - 0.13f * k;
        p->sx *= 1 + 0.09f * k;
    }
}

static void pose_trick(const jay_t *j, float t, pose_t *p)
{
    pose_rest(j, p);
    if (j->mode == W_JAY_GLAD && j->trick != W_JAY_BLINK) {
        p->eye_mode = p->cheer = 0;
        p->beak = p->wing = 0;
        p->tilt = REST_TILT;
    }
    if (j->mode == W_JAY_SLEEP && j->trick != W_JAY_BLINK) {
        /* waking for a trick: open eyes */
        p->eye_mode = 0;
        p->tilt = REST_TILT;
        p->drop = 0;
        p->sy = p->sx = 1;
        p->zzz = 0;
    }
    switch (j->trick) {
    case W_JAY_BOING:
        hop(p, t, 0.16f, 0.46f, 78);
        p->crest = 1 + 0.55f * spring(t - 0.16f, 3.0f, 3.2f) * (t > 0.16f) - 0.25f * bump(t, 0, 0.16f);
        p->eye = t > 0.16f && t < 0.62f ? 1.15f : 1;
        break;
    case W_JAY_GIGGLE: {
        float env = 1 - ease((t - 0.6f) / 0.5f);
        p->dy -= 12 * env * fabsf(sinf(2 * PI_F * 4.5f * t));
        p->tilt += 0.09f * env * sinf(2 * PI_F * 5.0f * t);
        p->eye_mode = t < 0.95f ? 1 : 0;
        p->beak = 0.35f * env;
        break;
    }
    case W_JAY_LAUGH: {
        float env = 1 - ease((t - 2.2f) / 0.6f);
        p->dy -= 20 * env * fabsf(sinf(2 * PI_F * 4.0f * t));
        p->rot = 0.13f * env * sinf(2 * PI_F * 2.0f * t);
        p->tilt += 0.10f * env * sinf(2 * PI_F * 4.0f * t);
        p->wing = -0.55f * env * (0.5f + 0.5f * sinf(2 * PI_F * 6.0f * t));
        p->eye_mode = t < 2.6f ? 1 : 0;
        p->beak = 0.7f * env;
        break;
    }
    case W_JAY_TWIRL: {
        hop(p, t, 0.16f, 0.80f, 54);
        float k = ease((t - 0.16f) / 0.80f);
        p->rot = 2 * PI_F * k;
        p->wing = -0.9f * bump(t, 0.16f, 0.96f);
        break;
    }
    case W_JAY_DANCE: {
        float env = ease(t / 0.2f) * (1 - ease((t - 2.5f) / 0.3f));
        float ph = 2 * PI_F * 2.0f * t;
        p->dx = 20 * env * sinf(ph);
        p->rot = 0.11f * env * sinf(ph);
        p->tilt += -0.12f * env * sinf(ph);
        p->dy -= 9 * env * fabsf(cosf(ph));
        p->leg_l = 16 * env * clamp01(sinf(ph));
        p->leg_r = 16 * env * clamp01(-sinf(ph));
        p->wing = -0.35f * env * fabsf(sinf(ph));
        p->eye_mode = (t > 0.8f && t < 2.3f) ? 1 : 0;
        break;
    }
    case W_JAY_FEED: {
        float fall = (float)FEED_FALL_MS / 1000.0f;
        if (t < fall) { /* he watches the peanut come down */
            float k = t / fall;
            p->nut_y = -330 + (330 - 95) * k * k;
            p->tilt += -0.16f * ease(k * 2);
            p->gy = -5;
            p->gx = -3;
            p->beak = ease((k - 0.45f) * 3);
        } else if (t < 1.55f) { /* chomp, chomp, chomp */
            float k = t - fall;
            p->beak = 0.55f * fabsf(sinf(2 * PI_F * 3.0f * k)) * (1 - k);
            p->dy -= 5 * fabsf(sinf(2 * PI_F * 3.0f * k));
            p->eye = 0.75f;
        } else { /* happy */
            hop(p, t - 1.55f, 0.14f, 0.42f, 48);
            p->eye_mode = t < 2.75f ? 1 : 0;
            p->crest = 1 + 0.3f * spring(t - 1.7f, 3.0f, 3.5f) * (t > 1.7f);
            p->wing = -0.5f * bump(t, 1.69f, 2.11f);
        }
        break;
    }
    case W_JAY_HAPPY: {
        float env = bump(t, 0, 1.0f);
        p->eye_mode = t < 0.85f ? 1 : 0;
        p->tilt += 0.13f * env;
        p->sy = 1 - 0.04f * env;
        p->sx = 1 + 0.03f * env;
        break;
    }
    case W_JAY_FLIP: {
        hop(p, t, 0.18f, 0.72f, 120);
        p->rot = -2 * PI_F * ease((t - 0.2f) / 0.66f);
        p->wing = -0.7f * bump(t, 0.18f, 0.9f);
        break;
    }
    case W_JAY_SPIN: {
        float k = ease(t / 1.15f);
        p->rot = 4 * PI_F * k;
        float sq = bump(t, 0, 1.15f);
        p->sy = 1 - 0.06f * sq;
        p->sx = 1 + 0.05f * sq;
        p->dy -= 16 * sq;
        p->wing = -0.8f * sq;
        if (t > 1.15f) { /* dizzy wobble */
            p->rot = 0.10f * spring(t - 1.15f, 4.0f, 9.0f);
            p->eye = 0.8f;
        }
        break;
    }
    case W_JAY_WAVE: {
        float env = ease(t / 0.2f) * (1 - ease((t - 1.3f) / 0.3f));
        p->wave = 1;
        p->wing = -(1.25f + 0.35f * sinf(2 * PI_F * 3.0f * t)) * env;
        p->tilt += 0.12f * env;
        p->eye_mode = (t > 0.3f && t < 1.3f) ? 1 : 0;
        break;
    }
    case W_JAY_BLINK:
        p->eye = 1 - bump(t, 0, 0.17f);
        break;
    case W_JAY_TILT: /* move, hold still, move back */
        p->tilt += 0.16f * (ease(t / 0.2f) - ease((t - 1.3f) / 0.2f));
        break;
    case W_JAY_CREST:
        p->crest = 1 + 0.4f * spring(t, 3.5f, 5.0f) * bump(t, -0.2f, 0.62f);
        break;
    case W_JAY_YAWN: {
        float k = bump(t, 0, 1.3f);
        p->beak = k;
        p->eye = 1 - clamp01(k * 1.6f);
        p->tilt += -0.12f * k;
        p->sy = 1 + 0.03f * k;
        break;
    }
    default:
        break;
    }
}

/* ---- geometry ------------------------------------------------------------ */

typedef struct {
    const jay_t *j;
    const pose_t *p;
    float cs, sn;       /* whole-bird rotation */
    float hcs, hsn;     /* head tilt */
    float yc;           /* rotation centre y after the squash */
} xf_t;

#define NECK_X 8.0f
#define NECK_Y -20.0f

static void xf_init(xf_t *x, const jay_t *j, const pose_t *p)
{
    x->j = j;
    x->p = p;
    x->cs = cosf(p->rot);
    x->sn = sinf(p->rot);
    x->hcs = cosf(p->tilt);
    x->hsn = sinf(p->tilt);
    x->yc = U_FEET - U_FEET * p->sy;
}

/* A point in units to pixels on the object. */
static void xf_pt(const xf_t *x, float ux, float uy, bool head, float *px, float *py)
{
    const pose_t *p = x->p;
    if (head) {
        float hx = ux - NECK_X, hy = uy - NECK_Y;
        ux = NECK_X + hx * x->hcs - hy * x->hsn;
        uy = NECK_Y + hx * x->hsn + hy * x->hcs + p->drop;
    }
    ux *= p->sx;
    uy = U_FEET + (uy - U_FEET) * p->sy;
    float rx = ux, ry = uy - x->yc;
    ux = rx * x->cs - ry * x->sn;
    uy = x->yc + rx * x->sn + ry * x->cs;
    *px = (ORG_X + ux + p->dx) * x->j->s;
    *py = (ORG_Y + uy + p->dy) * x->j->s;
}

/* ---- drawing -------------------------------------------------------------- */

typedef struct {
    jay_t *j;
    xf_t x, flat;         /* flat: planted on the ground, not squashed with the body */
    bool night;           /* asleep: his colours at 70% */
} dc_t;

static uint32_t tone(const dc_t *c, int k)
{
    uint32_t v = k < FEATHERS ? PAL[s_pal][k] : COL[k];
    return c->night ? w_tint(v, 70) : v;
}

enum { P_BODY, P_HEAD, P_FLAT };

typedef struct {
    int on;
    float turn, cx, cy;   /* first turned about this point of the drawing */
    float dy;             /* then moved down, units */
    float crest;          /* the crest's length */
    float open;           /* the lower beak's reach */
} how_t;

static void d_parts(const dc_t *c, const part_t *part, int count, const how_t *h)
{
    float cs = cosf(h->turn), sn = sinf(h->turn);
    float xy[2 * ART_MAX];
    for (int i = 0; i < count; i++) {
        const part_t *q = &part[i];
        for (int k = 0; k < q->n; k++) {
            float ax = q->xy[2 * k], ay = q->xy[2 * k + 1];
            if (h->crest > 0 && ay < 205)
                ay = 205 + (ay - 205) * h->crest;
            if (h->open > 0 && ay > 385)
                ay = 385 + (ay - 385) * h->open;
            if (h->turn != 0) {
                float dx = ax - h->cx, dy = ay - h->cy;
                ax = h->cx + dx * cs - dy * sn;
                ay = h->cy + dx * sn + dy * cs;
            }
            xf_pt(h->on == P_FLAT ? &c->flat : &c->x, (ax - ART_X) * ART, U_FEET + (ay - ART_GROUND) * ART + h->dy,
                  h->on == P_HEAD, &xy[2 * k], &xy[2 * k + 1]);
        }
        if (q->width)
            w_raster_stroke(&c->j->pic, xy, q->n, (float)q->width * ART * c->j->s, tone(c, q->colour));
        else
            w_raster_fill(&c->j->pic, xy, q->n, tone(c, q->colour));
    }
}
#define PARTS(c, name, ...) d_parts(c, name, (int)(sizeof(name) / sizeof((name)[0])), &(const how_t){__VA_ARGS__})

/* Where the drawing's point lands, in pixels. */
static void at_art(const dc_t *c, float ax, float ay, float *px, float *py)
{
    xf_pt(&c->x, (ax - ART_X) * ART, U_FEET + (ay - ART_GROUND) * ART, true, px, py);
}

static const float EYE[2][2] = {{402, 312}, {672, 372}};

static void d_eyes(const dc_t *c)
{
    const pose_t *p = c->x.p;
    if (p->eye_mode == 1) {
        PARTS(c, EYES_GLAD, .on = P_HEAD);
        return;
    }
    if (p->eye_mode == 2) {
        PARTS(c, EYES_SHUT, .on = P_HEAD);
        return;
    }
    float s = ART * c->j->s, turn = p->rot + p->tilt;
    for (int i = 0; i < 2; i++) {
        float ax = EYE[i][0] + p->gx * 3, ay = EYE[i][1] + p->gy * 3, xy[4];
        if (p->eye < 0.18f) {
            at_art(c, ax - 34, ay, &xy[0], &xy[1]);
            at_art(c, ax + 34, ay, &xy[2], &xy[3]);
            w_raster_stroke(&c->j->pic, xy, 2, 18 * s, tone(c, K_EYE));
            continue;
        }
        float wide = p->eye > 1 ? p->eye : 1;
        at_art(c, ax, ay, &xy[0], &xy[1]);
        w_raster_ellipse(&c->j->pic, xy[0], xy[1], 38 * wide * s, 46 * p->eye * s, turn, tone(c, K_EYE));
        if (p->eye > 0.6f && 13 * s > 0.8f) {
            at_art(c, ax - 14, ay - 18, &xy[0], &xy[1]);
            w_raster_ellipse(&c->j->pic, xy[0], xy[1], 13 * s, 13 * s, 0, tone(c, K_GLINT));
        }
    }
}

/* A wing on each side. Up to half way they swing out from his sides; beyond,
 * they are spread. */
static void d_wings(const dc_t *c, bool behind)
{
    float up = -c->x.p->wing;
    for (int side = 0; side < 2; side++) {
        float u = c->x.p->wave && side == 1 ? 0 : up;
        bool spread = u >= 0.45f;
        if (spread != behind)
            continue;
        float turn = spread ? (u - 0.9f) * 0.6f : u;
        if (side == 0) {
            if (spread)
                PARTS(c, OPEN_L, .turn = turn, .cx = 340, .cy = 590);
            else
                PARTS(c, FOLD_L, .turn = turn, .cx = 370, .cy = 560);
        } else {
            if (spread)
                PARTS(c, OPEN_R, .turn = -turn, .cx = 670, .cy = 600);
            else
                PARTS(c, FOLD_R, .turn = -turn, .cx = 632, .cy = 570);
        }
    }
}

static void paint(jay_t *j)
{
    const pose_t *p = &j->pose;
    dc_t c = {.j = j, .night = j->mode == W_JAY_SLEEP && p->zzz};
    xf_init(&c.x, j, p);
    pose_t flat = *p;
    flat.sx = flat.sy = 1;
    xf_init(&c.flat, j, &flat);
    PARTS(&c, TAIL, .on = P_BODY);
    PARTS(&c, FOOT_L, .on = P_FLAT, .dy = -p->leg_l);
    PARTS(&c, FOOT_R, .on = P_FLAT, .dy = -p->leg_r);
    d_wings(&c, true);
    PARTS(&c, BODY, .on = P_BODY);
    d_wings(&c, false);
    if (j->hat == 4)
        PARTS(&c, SCARF, .on = P_BODY);
    if (j->hat == 3 || j->hat == 4)
        PARTS(&c, BARE, .on = P_HEAD);
    else
        PARTS(&c, CREST, .on = P_HEAD, .crest = p->crest);
    PARTS(&c, FACE, .on = P_HEAD);
    d_eyes(&c);
    if (p->beak > 0.12f)
        PARTS(&c, WIDE, .on = P_HEAD, .open = 0.45f + 0.55f * p->beak);
    else
        PARTS(&c, BEAK, .on = P_HEAD);
    switch (j->hat) {
    case 1:
        PARTS(&c, HAT_PARTY, .on = P_HEAD);
        break;
    case 2:
        PARTS(&c, HAT_CROWN, .on = P_HEAD);
        break;
    case 3:
        PARTS(&c, HAT_BEANIE, .on = P_HEAD);
        break;
    case 4:
        PARTS(&c, GLASSES, .on = P_HEAD);
        PARTS(&c, HAT_WIZARD, .on = P_HEAD);
        break;
    default:
        break;
    }
    if (p->cheer)
        PARTS(&c, CHEER, .on = P_BODY);
    /* the peanut on its way down */
    if (p->nut_y > -900) {
        float x = (ORG_X + 4) * j->s, y = (ORG_Y + p->nut_y) * j->s;
        w_raster_ellipse(&j->pic, x - 7 * j->s, y - 8 * j->s, 13 * j->s, 13 * j->s, 0, COL[K_NUT]);
        w_raster_ellipse(&j->pic, x + 7 * j->s, y + 8 * j->s, 13 * j->s, 13 * j->s, 0, COL[K_NUT]);
    }
}

/* The part of his box the eyes are in, in pixels. */
static void eye_box(const jay_t *j, const pose_t *p, lv_area_t *a)
{
    xf_t x;
    xf_init(&x, j, p);
    dc_t c = {.j = NULL, .x = x};
    float l[2], r[2];
    at_art(&c, EYE[0][0], EYE[0][1], &l[0], &l[1]);
    at_art(&c, EYE[1][0], EYE[1][1], &r[0], &r[1]);
    float m = 26 * j->s + 2;
    a->x1 = (int)(LV_MIN(l[0], r[0]) - m);
    a->y1 = (int)(LV_MIN(l[1], r[1]) - m);
    a->x2 = (int)(LV_MAX(l[0], r[0]) + m);
    a->y2 = (int)(LV_MAX(l[1], r[1]) + m);
}

static void jay_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    jay_t *j = jay_of(o);
    if (j->stale) {
        w_raster_begin(&j->pic, 0, 0, j->pic.w, j->pic.h);
        paint(j);
    } else if (j->eyes_stale) {
        lv_area_t a;
        eye_box(j, &j->pose, &a);
        w_raster_begin(&j->pic, a.x1, a.y1, a.x2 + 1, a.y2 + 1);
        paint(j);
    }
    j->stale = j->eyes_stale = false;
    lv_area_t oa;
    lv_obj_get_coords(o, &oa);
    lv_layer_t *layer = lv_event_get_layer(e);
    w_raster_draw(layer, &j->pic, oa.x1, oa.y1);
    if (j->pose.zzz) {
        lv_draw_label_dsc_t l;
        lv_draw_label_dsc_init(&l);
        l.color = lv_color_hex(0x7C93B2);
        l.text = "z";
        static const struct { float x, y; const lv_font_t *f; } Z[2] = {{-172, -170, &w_font_28}, {-204, -210, &w_font_22}};
        for (int i = 0; i < 2; i++) {
            l.font = j->s < 0.3f ? &w_font_15 : Z[i].f;
            int px = oa.x1 + (int)((ORG_X + Z[i].x) * j->s), py = oa.y1 + (int)((ORG_Y + Z[i].y) * j->s);
            lv_area_t a = {px, py, px + 30, py + 34};
            lv_draw_label(layer, &l, &a);
        }
    }
}

/* ---- animation ------------------------------------------------------------ */

static void schedule_quirk(jay_t *j);

/* The Jays that exist (the clock's, a screen's, a card's), so that all of
 * them can be told the screen went dark. */
#define LIVE_MAX 4
static jay_t *s_live[LIVE_MAX];
static bool s_dark;

static bool pose_differs_only_in_eye(const pose_t *a, const pose_t *b)
{
    pose_t x = *a, y = *b;
    x.eye = y.eye = 0;
    return memcmp(&x, &y, sizeof(x)) == 0;
}

static void repaint(jay_t *j)
{
    j->stale = true;
    lv_obj_invalidate(j->obj);
}

static void apply_pose(jay_t *j, const pose_t *next)
{
    bool eye_only = pose_differs_only_in_eye(&j->pose, next) && next->eye_mode == 0;
    bool had_z = j->pose.zzz != 0;
    j->pose = *next;
    s_frames++;
    if (eye_only) { /* a blink redraws the eyes and nothing else */
        lv_area_t a, oa;
        eye_box(j, next, &a);
        lv_obj_get_coords(j->obj, &oa);
        s_pixels += (uint32_t)(lv_area_get_width(&a) * lv_area_get_height(&a));
        lv_area_move(&a, oa.x1, oa.y1);
        j->eyes_stale = true;
        lv_obj_invalidate_area(j->obj, &a);
        return;
    }
    if (j->stale || j->pose.zzz || had_z) {
        repaint(j);
        s_pixels += (uint32_t)(lv_obj_get_width(j->obj) * lv_obj_get_height(j->obj));
        return;
    }
    /* Only where he was and where he is now goes to the panel. */
    lv_area_t was = j->pic.used, oa;
    w_raster_begin(&j->pic, 0, 0, j->pic.w, j->pic.h);
    paint(j);
    j->eyes_stale = false;
    was.x1 = LV_MIN(was.x1, j->pic.used.x1);
    was.y1 = LV_MIN(was.y1, j->pic.used.y1);
    was.x2 = LV_MAX(was.x2, j->pic.used.x2);
    was.y2 = LV_MAX(was.y2, j->pic.used.y2);
    s_pixels += (uint32_t)(lv_area_get_width(&was) * lv_area_get_height(&was));
    lv_obj_get_coords(j->obj, &oa);
    lv_area_move(&was, oa.x1, oa.y1);
    lv_obj_invalidate_area(j->obj, &was);
}

static void stop_frames(jay_t *j)
{
    if (j->frame) {
        lv_timer_delete(j->frame);
        j->frame = NULL;
    }
}

static void finish_trick(jay_t *j)
{
    int was = j->trick;
    j->trick = W_JAY_NONE;
    pose_t p;
    pose_rest(j, &p);
    apply_pose(j, &p);
    if (j->mode != W_JAY_SPEAK)
        stop_frames(j);
    if (was && was < W_JAY_BLINK && j->cb)
        j->cb(W_JAY_EV_END, was);
    schedule_quirk(j);
}

static void frame_cb(lv_timer_t *t)
{
    jay_t *j = (jay_t *)lv_timer_get_user_data(t);
    if (j->trick == W_JAY_NONE) {
        if (j->mode == W_JAY_SPEAK) { /* the beak follows the voice */
            pose_t p;
            pose_rest(j, &p);
            if (memcmp(&p, &j->pose, sizeof(p)) != 0)
                apply_pose(j, &p);
            return;
        }
        stop_frames(j);
        return;
    }
    uint32_t ms = lv_tick_elaps(j->t0);
    if (ms >= TRICK_MS[j->trick]) {
        finish_trick(j);
        return;
    }
    if (j->trick == W_JAY_FEED && !j->caught && ms >= FEED_FALL_MS) {
        j->caught = true;
        if (j->cb)
            j->cb(W_JAY_EV_CATCH, W_JAY_FEED);
    }
    pose_t p;
    pose_trick(j, (float)ms / 1000.0f, &p);
    apply_pose(j, &p);
}

static void start_frames(jay_t *j)
{
    if (!j->frame)
        j->frame = lv_timer_create(frame_cb, FRAME_MS, j);
}

static void quirk_cb(lv_timer_t *t)
{
    jay_t *j = (jay_t *)lv_timer_get_user_data(t);
    j->quirk = NULL; /* one shot: LVGL deletes it */
    if (j->trick != W_JAY_NONE || j->mode == W_JAY_STILL || j->mode == W_JAY_SLEEP || j->mode == W_JAY_GLAD)
        return;
    uint32_t r = rnd(j) % 10;
    int q = W_JAY_BLINK;
    if (j->mode == W_JAY_IDLE) { /* W_JAY_CALM only blinks */
        if (r == 0)
            q = W_JAY_YAWN;
        else if (r <= 2)
            q = W_JAY_TILT;
        else if (r == 3)
            q = W_JAY_CREST;
    }
    w_jay_trick(j->obj, q);
}

/* The next quirk comes 3 to 7 seconds after the last movement. Until then no
 * timer runs. */
static void schedule_quirk(jay_t *j)
{
    if (j->quirk) {
        lv_timer_delete(j->quirk);
        j->quirk = NULL;
    }
    if (s_dark || j->mode == W_JAY_STILL || j->mode == W_JAY_SLEEP || j->mode == W_JAY_GLAD)
        return;
    j->quirk = lv_timer_create(quirk_cb, 3000 + rnd(j) % 4000, j);
    lv_timer_set_repeat_count(j->quirk, 1);
}

void w_jay_trick(lv_obj_t *jay, int trick)
{
    jay_t *j = jay_of(jay);
    if (trick <= W_JAY_NONE || trick >= W_JAY_TRICKS)
        return;
    if (j->napping && trick < W_JAY_BLINK) {
        j->napping = false;
        j->mode = W_JAY_IDLE;
        if (j->cb)
            j->cb(W_JAY_EV_WOKE, 0);
    }
    j->trick = trick;
    j->t0 = lv_tick_get();
    j->caught = false;
    start_frames(j);
    if (trick < W_JAY_BLINK && j->cb)
        j->cb(W_JAY_EV_START, trick);
}

void w_jay_on_black(lv_obj_t *jay)
{
    w_raster_on_black(&jay_of(jay)->pic);
}

int w_jay_current(lv_obj_t *jay)
{
    return jay_of(jay)->trick;
}

void w_jay_on_event(lv_obj_t *jay, w_jay_cb_t cb)
{
    jay_of(jay)->cb = cb;
}

/* Screen off: nobody sees a blink, and on the charger the display keeps
 * running (the SDK pauses it only on battery). A trick in flight ends at
 * once, no timer is left, and the quirks start again when the screen does. */
void w_jay_dark(bool dark)
{
    s_dark = dark;
    for (int i = 0; i < LIVE_MAX; i++) {
        jay_t *j = s_live[i];
        if (!j)
            continue;
        if (dark) {
            if (j->trick != W_JAY_NONE)
                finish_trick(j);
            stop_frames(j);
        } else if (j->mode == W_JAY_SPEAK) {
            start_frames(j);
        }
        schedule_quirk(j);
    }
}

void w_jay_mode(lv_obj_t *jay, int mode)
{
    jay_t *j = jay_of(jay);
    if (j->mode == mode)
        return;
    j->mode = mode;
    j->napping = false;
    if (j->trick == W_JAY_NONE) {
        pose_t p;
        pose_rest(j, &p);
        apply_pose(j, &p);
    }
    if (mode == W_JAY_SPEAK)
        start_frames(j);
    schedule_quirk(j);
}

void w_jay_level(lv_obj_t *jay, int level)
{
    jay_t *j = jay_of(jay);
    j->level = level < 0 ? 0 : level > 100 ? 100 : level;
}

void w_jay_hat(lv_obj_t *jay, int hat)
{
    jay_t *j = jay_of(jay);
    if (j->hat != hat) {
        j->hat = hat;
        repaint(j);
    }
}

/* Where a touch landed, the way the round watch split him up: crest or crown,
 * feet, wings (beyond 0.62 of the body's half width), face, belly. */
static int zone_trick(jay_t *j, const lv_point_t *pt)
{
    lv_area_t oa;
    lv_obj_get_coords(j->obj, &oa);
    float ux = (float)(pt->x - oa.x1) / j->s - ORG_X;
    float uy = (float)(pt->y - oa.y1) / j->s - ORG_Y;
    if (uy < -150)
        return W_JAY_BOING;
    if (uy > 100)
        return W_JAY_DANCE;
    if (fabsf(ux) > 0.62f * U_BODY && uy > -40)
        return W_JAY_TWIRL;
    if (uy < -40)
        return W_JAY_HAPPY;
    return W_JAY_GIGGLE;
}

static void touch_cb(lv_event_t *e)
{
    jay_t *j = jay_of(lv_event_get_target(e));
    lv_event_code_t code = lv_event_get_code(e);
    if (!j->touch)
        return;
    if (code == LV_EVENT_LONG_PRESSED) { /* hold for a nap */
        j->trick = W_JAY_NONE;
        stop_frames(j);
        j->mode = W_JAY_IDLE; /* force the change through */
        w_jay_mode(j->obj, W_JAY_SLEEP);
        j->napping = true;
        if (j->cb)
            j->cb(W_JAY_EV_NAP, 0);
        return;
    }
    if (code != LV_EVENT_SHORT_CLICKED)
        return;
    lv_point_t pt;
    lv_indev_get_point(lv_indev_active(), &pt);
    int trick = zone_trick(j, &pt);
    if (j->napping)
        trick = W_JAY_BOING; /* a tap wakes him with a start */
    if (trick == W_JAY_GIGGLE) { /* four giggles in 2.5 s set off a tickle fit */
        uint32_t now = lv_tick_get();
        if (j->giggles == 0 || now - j->giggle_t0 > 2500) {
            j->giggles = 0;
            j->giggle_t0 = now;
        }
        if (++j->giggles >= 4) {
            j->giggles = 0;
            trick = W_JAY_LAUGH;
        }
    }
    w_jay_trick(j->obj, trick);
}

void w_jay_touchable(lv_obj_t *jay, bool on)
{
    jay_t *j = jay_of(jay);
    j->touch = on;
    if (on)
        lv_obj_add_flag(jay, LV_OBJ_FLAG_CLICKABLE);
    else
        lv_obj_remove_flag(jay, LV_OBJ_FLAG_CLICKABLE);
}

static void delete_cb(lv_event_t *e)
{
    jay_t *j = jay_of(lv_event_get_target(e));
    stop_frames(j);
    if (j->quirk)
        lv_timer_delete(j->quirk);
    w_raster_free(&j->pic);
    for (int i = 0; i < LIVE_MAX; i++) {
        if (s_live[i] == j)
            s_live[i] = NULL;
    }
    lv_free(j);
}

void w_jay_colour(int colour)
{
    s_pal = colour >= 0 && colour < W_JAY_COLOURS ? colour : 0;
    for (int i = 0; i < LIVE_MAX; i++)
        if (s_live[i])
            repaint(s_live[i]);
}

lv_obj_t *w_jay_create(lv_obj_t *parent, int body_px)
{
    jay_t *j = lv_malloc_zeroed(sizeof(*j));
    LV_ASSERT_MALLOC(j);
    j->s = (float)body_px / (2 * U_BODY);
    j->mode = W_JAY_STILL;
    j->seed = lv_tick_get() * 2654435761u + 12345u;
    lv_obj_t *o = w_box(parent, 0, 0, (int)(BOX_W * j->s), (int)(BOX_H * j->s));
    j->obj = o;
    for (int i = 0; i < LIVE_MAX; i++) {
        if (!s_live[i]) {
            s_live[i] = j;
            break;
        }
    }
    lv_obj_set_user_data(o, j);
    w_raster_init(&j->pic, (int)(BOX_W * j->s), (int)(BOX_H * j->s));
    pose_rest(j, &j->pose);
    j->stale = true;
    lv_obj_add_event_cb(o, jay_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, delete_cb, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(o, touch_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(o, touch_cb, LV_EVENT_LONG_PRESSED, NULL);
    return o;
}

/* ---- the clock's little pictures ------------------------------------------- */

static void pic_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    w_raster_draw(lv_event_get_layer(e), lv_obj_get_user_data(o), a.x1, a.y1);
}

static void pic_delete(lv_event_t *e)
{
    w_raster_t *r = lv_obj_get_user_data(lv_event_get_target(e));
    w_raster_free(r);
    lv_free(r);
}

lv_obj_t *w_jay_picture(lv_obj_t *parent, int which, int px)
{
    w_raster_t *r = lv_malloc_zeroed(sizeof(*r));
    LV_ASSERT_MALLOC(r);
    w_raster_init(r, px, px);
    const part_t *part = which == W_PIC_WALKER ? WALKER : NUT;
    int count = which == W_PIC_WALKER ? (int)(sizeof(WALKER) / sizeof(WALKER[0])) : (int)(sizeof(NUT) / sizeof(NUT[0]));
    float k = (float)px / 480, xy[2 * ART_MAX];
    for (int i = 0; i < count; i++) {
        for (int n = 0; n < 2 * part[i].n; n++)
            xy[n] = ((float)part[i].xy[n] + (which == W_PIC_WALKER && n % 2 == 0 ? 0 : 20)) * k;
        if (part[i].width)
            w_raster_stroke(r, xy, part[i].n, (float)part[i].width * k, COL[part[i].colour]);
        else
            w_raster_fill(r, xy, part[i].n, COL[part[i].colour]);
    }
    lv_obj_t *o = w_box(parent, 0, 0, px, px);
    lv_obj_set_user_data(o, r);
    lv_obj_add_event_cb(o, pic_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, pic_delete, LV_EVENT_DELETE, NULL);
    return o;
}

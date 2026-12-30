/* SPDX-License-Identifier: Apache-2.0 */
/* Steps out of raw acceleration.
 *
 * The motion chip's own step counter never counted, so the
 * watch counts. Only the length of the acceleration is used, so how the watch
 * sits on the wrist does not matter. A step is a rise and a fall big enough
 * for how hard she is walking just now. Steps count once W__ENTRY of them
 * came in a steady beat, the first ones included: a wave or a knock is not a
 * walk. Written for about 20 samples a second; whole numbers only.
 *
 * The numbers were chosen on 981 public recordings from adults' wrists (Bruno
 * et al., UCI "ADL recognition with wrist-worn accelerometer"): 83 to 91% of
 * the steps of a walk as judged from its beat, next to none while eating,
 * drinking or sitting down. Brushing teeth or hair does count. Not yet tried
 * on a child. */
#include "w_priv.h"

#define W__ENTRY 8          /* steps in a steady beat before any are counted */
#define W__STEP_MIN_MS 250  /* closer than this is one step */
#define W__STEP_MAX_MS 1300 /* further apart than this she stopped */
#define W__SWING_MIN 75     /* rise and fall of a step, thousandths of g */

static struct {
    bool primed, rising;
    int32_t base16;     /* the slow average (gravity), x 16 */
    int32_t s1, s2;     /* the last two samples less gravity */
    int32_t hi, lo;     /* the highest and lowest since the last turn */
    int32_t swing;      /* a running step's usual rise, 0 before the first */
    int32_t since_ms;   /* since the last step */
    int32_t beat_ms;    /* the usual time between steps, 0 = not known */
    int streak, odd;
} s;

void w_pedo_reset(void)
{
    memset(&s, 0, sizeof s);
}

static int32_t root(uint32_t v)
{
    uint32_t r = 0;
    for (uint32_t bit = 1u << 30; bit != 0; bit >>= 2) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
    }
    return (int32_t)r;
}

static void stop(void)
{
    s.streak = 0;
    s.odd = 0;
    s.beat_ms = 0;
    s.swing = 0;
}

/* A rise and fall is complete: how many steps to add for it. */
static int step(int32_t swing)
{
    const int32_t ms = s.since_ms;
    if (s.streak > 0 && ms < W__STEP_MIN_MS) {
        return 0;
    }
    s.since_ms = 0;
    s.swing = s.swing == 0 ? swing : s.swing + (swing - s.swing) / 4;
    if (s.streak == 0) {
        s.streak = 1;
        return 0;
    }
    const bool steady = s.beat_ms == 0 || (ms * 10 >= s.beat_ms * 6 && ms * 10 <= s.beat_ms * 16);
    if (!steady && (s.streak < W__ENTRY || ++s.odd >= 3)) {
        s.streak = 1;
        s.odd = 0;
        s.beat_ms = 0;
        return 0;
    }
    if (steady) {
        s.odd = 0;
        s.beat_ms = s.beat_ms == 0 ? ms : s.beat_ms + (ms - s.beat_ms) / 4;
    }
    if (s.streak >= W__ENTRY) {
        return 1;
    }
    return ++s.streak == W__ENTRY ? W__ENTRY : 0;
}

int w_pedo_sample(int x, int y, int z, int dt_ms)
{
    /* 16 g on an axis is far more than the chip can say. */
    x = x > 16000 ? 16000 : x < -16000 ? -16000 : x;
    y = y > 16000 ? 16000 : y < -16000 ? -16000 : y;
    z = z > 16000 ? 16000 : z < -16000 ? -16000 : z;
    const int32_t len = root((uint32_t)(x * x) + (uint32_t)(y * y) + (uint32_t)(z * z));
    if (!s.primed) {
        s.primed = true;
        s.base16 = len * 16;
    }
    s.base16 += len - s.base16 / 16;
    const int32_t raw = len - s.base16 / 16;
    const int32_t v = (raw + 2 * s.s1 + s.s2) / 4;
    s.s2 = s.s1;
    s.s1 = raw;
    s.since_ms += dt_ms;
    if (s.since_ms > W__STEP_MAX_MS) {
        stop();
        s.since_ms = W__STEP_MAX_MS;
    }
    int32_t need = s.swing / 5;
    if (need < W__SWING_MIN) {
        need = W__SWING_MIN;
    }
    int steps = 0;
    if (s.rising) {
        if (v > s.hi) {
            s.hi = v;
        } else if (s.hi - v >= need) {
            steps = step(s.hi - s.lo);
            s.rising = false;
            s.lo = v;
        }
    } else if (v < s.lo) {
        s.lo = v;
    } else if (v - s.lo >= need) {
        s.rising = true;
        s.hi = v;
    }
    return steps;
}

/* SPDX-License-Identifier: Apache-2.0 */
/* The math game: questions for the five levels, with two wrong answers that
 * are slips she could really make. */
#include "w_priv.h"

int w_math_level(void)
{
    const int sheet = w_cfg()->set.math_level;
    if (sheet >= 1 && sheet <= 5) {
        return sheet;
    }
    const int own = w_state()->math_level;
    return own < 1 ? 1 : own > 5 ? 5 : own;
}

static int rnd(int lo, int hi)
{
    return hi <= lo ? lo : lo + (int)w__rand_n((uint32_t)(hi - lo + 1));
}

/* Every question is one to do in the head. What makes a level harder is how
 * much has to be carried and held, never a method she would need paper for. */

/* a + b with a in [a_lo, a_hi], b at least b_lo, and the sum no more than
 * max_sum. */
static int gen_add(int a_lo, int a_hi, int b_lo, int b_hi, int max_sum, w_math_q_t *q)
{
    q->op = '+';
    q->a = rnd(a_lo, a_hi);
    int hi = max_sum - q->a < b_hi ? max_sum - q->a : b_hi;
    q->b = rnd(b_lo, hi < b_lo ? b_lo : hi);
    return q->a + q->b;
}

/* a - b with a in [a_lo, a_hi], b in [b_lo, b_hi], and at least `left` left over. */
static int gen_sub(int a_lo, int a_hi, int b_lo, int b_hi, int left, w_math_q_t *q)
{
    q->op = '-';
    q->a = rnd(a_lo, a_hi);
    int hi = q->a - left < b_hi ? q->a - left : b_hi;
    q->b = rnd(b_lo, hi < b_lo ? b_lo : hi);
    return q->a - q->b;
}

/* a x b, written in either order. */
static int gen_mul(int a, int b, w_math_q_t *q)
{
    q->op = 'x';
    if (w__rand_n(2) == 0) {
        q->a = a;
        q->b = b;
    } else {
        q->a = b;
        q->b = a;
    }
    return a * b;
}

/* (answer x divisor) / divisor: always comes out whole. */
static int gen_div(int answer, int divisor, w_math_q_t *q)
{
    q->op = '/';
    q->a = answer * divisor;
    q->b = divisor;
    return answer;
}

/* Second factors that are easy to work with: halve and double, or by ten. */
static int friendly(bool for_division)
{
    static const int8_t mul[8] = { 11, 12, 15, 20, 25, 30, 40, 50 };
    static const int8_t div[5] = { 11, 12, 15, 20, 25 };
    return for_division ? div[w__rand_n(5)] : mul[w__rand_n(8)];
}

static int generate(int level, w_math_q_t *q)
{
    const int kind = (int)w__rand_n(4); /* 0 add, 1 subtract, 2 times, 3 divide */
    switch (level) {
    case 1:
        /* 47 + 38, 83 - 29, and the upper tables: 4 to 9 times 6 to 12. */
        switch ((int)w__rand_n(3)) {
        case 0: return gen_add(14, 80, 13, 89, 100, q);
        case 1: return gen_sub(40, 100, 13, 89, 12, q);
        default: return gen_mul(rnd(4, 9), rnd(6, 12), q);
        }
    case 2:
        /* 86 + 57, 143 - 68, the harder tables to 12 and dividing by them. */
        switch (kind) {
        case 0: return gen_add(25, 150, 15, 99, 200, q);
        case 1: return gen_sub(60, 200, 15, 99, 5, q);
        case 2: return gen_mul(rnd(6, 12), rnd(3, 12), q);
        default: return gen_div(rnd(3, 12), rnd(3, 12), q);
        }
    case 3:
        /* 346 + 178, 520 - 185, 34 x 7, 252 / 7. */
        switch (kind) {
        case 0: return gen_add(120, 800, 25, 400, 999, q);
        case 1: return gen_sub(200, 999, 25, 500, 10, q);
        case 2: return gen_mul(rnd(13, 99), rnd(3, 9), q);
        default: return gen_div(rnd(13, 99), rnd(3, 9), q);
        }
    case 4:
        /* 478 + 365, 1204 - 687, 213 x 4, 36 x 25, 738 / 6, 900 / 25. */
        switch (kind) {
        case 0: return gen_add(150, 899, 150, 899, 1798, q);
        case 1: return gen_sub(400, 1500, 150, 900, 50, q);
        case 2:
            return w__rand_n(2) ? gen_mul(rnd(105, 499), rnd(3, 9), q) : gen_mul(rnd(13, 99), friendly(false), q);
        default:
            return w__rand_n(2) ? gen_div(rnd(105, 499), rnd(3, 9), q) : gen_div(rnd(13, 99), friendly(true), q);
        }
    default:
        /* 2746 + 1589, 5203 - 1875, 23 x 47, 487 x 6, 375 x 12, 2472 / 8,
         * 1564 / 23. */
        switch (kind) {
        case 0: return gen_add(1100, 6500, 450, 3400, 9900, q);
        case 1: return gen_sub(2000, 9999, 450, 4500, 100, q);
        case 2:
            switch ((int)w__rand_n(3)) {
            case 0: return gen_mul(rnd(12, 35), rnd(13, 99), q);
            case 1: return gen_mul(rnd(205, 999), rnd(3, 9), q);
            default: return gen_mul(25 * rnd(5, 39), rnd(11, 20), q);
            }
        default:
            return w__rand_n(2) ? gen_div(rnd(205, 999), rnd(3, 9), q) : gen_div(rnd(13, 99), rnd(11, 25), q);
        }
    }
}

/* The last few questions asked, so a round does not repeat itself. */
#define W__RECENT 4
static struct {
    int a, b;
    char op;
} s_recent[W__RECENT];
static int s_recent_at;

static bool asked_lately(const w_math_q_t *q)
{
    for (int i = 0; i < W__RECENT; i++) {
        if (s_recent[i].op == q->op && s_recent[i].a == q->a && s_recent[i].b == q->b) {
            return true;
        }
    }
    return false;
}

void w_math_make(int level, w_math_q_t *q)
{
    if (level < 1) {
        level = 1;
    } else if (level > 5) {
        level = 5;
    }
    memset(q, 0, sizeof *q);
    int answer = generate(level, q);
    for (int tries = 0; tries < 6 && asked_lately(q); tries++) {
        answer = generate(level, q);
    }
    s_recent[s_recent_at].a = q->a;
    s_recent[s_recent_at].b = q->b;
    s_recent[s_recent_at].op = q->op;
    s_recent_at = (s_recent_at + 1) % W__RECENT;

    /* Wrong answers are slips she could really make. In a small answer: one
     * or two out, ten out, or the next product in a table. In a big one they
     * keep the last digit (ten, twenty, a hundred, a thousand out, or one
     * "ten" of the smaller factor), so the last digit alone never gives the
     * answer away. Never negative, never the answer, never the same twice. */
    int deltas[12];
    int n_deltas = 0;
    const int small = q->a < q->b ? q->a : q->b;
    if (q->op == 'x' && q->a <= 12 && q->b <= 12) {
        deltas[n_deltas++] = q->a;
        deltas[n_deltas++] = -q->a;
        deltas[n_deltas++] = q->b;
        deltas[n_deltas++] = -q->b;
    } else if (q->op == 'x' && small * 10 < answer) {
        deltas[n_deltas++] = small * 10;
        deltas[n_deltas++] = -small * 10;
    }
    if (answer < 100) {
        deltas[n_deltas++] = 1;
        deltas[n_deltas++] = -1;
        deltas[n_deltas++] = 2;
        deltas[n_deltas++] = -2;
        if (q->op != '/' || answer >= 20) {
            deltas[n_deltas++] = 10;
            deltas[n_deltas++] = -10;
        }
    } else {
        deltas[n_deltas++] = 10;
        deltas[n_deltas++] = -10;
        deltas[n_deltas++] = 20;
        deltas[n_deltas++] = -20;
        if (answer >= 300) {
            deltas[n_deltas++] = 100;
            deltas[n_deltas++] = -100;
        }
        if (answer >= 3000) {
            deltas[n_deltas++] = 1000;
            deltas[n_deltas++] = -1000;
        }
    }
    int cand[12];
    int n_cand = 0;
    for (int i = 0; i < n_deltas; i++) {
        const int v = answer + deltas[i];
        bool ok = v >= 0 && v != answer;
        for (int j = 0; ok && j < n_cand; j++) {
            ok = cand[j] != v;
        }
        if (ok) {
            cand[n_cand++] = v;
        }
    }
    /* Two above the answer are always there (1 and 2, or 10 and 20). */
    const int first = (int)w__rand_n((uint32_t)n_cand);
    int second = (int)w__rand_n((uint32_t)(n_cand - 1));
    if (second >= first) {
        second++;
    }
    q->answer = (int)w__rand_n(3);
    int wrong[2] = { cand[first], cand[second] };
    int w = 0;
    for (int i = 0; i < 3; i++) {
        q->options[i] = i == q->answer ? answer : wrong[w++];
    }
}

void w_math_round_done(int level, int correct, int seconds)
{
    w_state_t *st = w_state();
    w_log("mth", level, correct, seconds);
    /* On Auto, a round at her level moves it. */
    if (w_cfg()->set.math_level == 0 && level == w_math_level()) {
        if (correct >= 9 && st->math_level < 5) {
            st->math_level++;
        } else if (correct <= 5 && st->math_level > 1) {
            st->math_level--;
        }
    }
    w__dirty();
}

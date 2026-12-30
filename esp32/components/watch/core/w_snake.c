/* SPDX-License-Identifier: Apache-2.0 */
/* Snake: the daily allowance, and the game on a 15 x 15 board that wraps. */
#include "w_priv.h"

/* ---- allowance ----------------------------------------------------------- */

int w_snake_left_s(void)
{
    const w_state_t *st = w_state();
    const int left = w_cfg()->set.snake_min * 60 + st->snake_bonus_s - st->snake_s;
    return left > 0 ? left : 0;
}

void w_snake_played(int seconds)
{
    if (seconds <= 0) {
        return;
    }
    w__roll();
    w_state_t *st = w_state();
    const int total = st->snake_s + (seconds > 65535 ? 65535 : seconds);
    st->snake_s = (uint16_t)(total > 65535 ? 65535 : total);
    w_log("snk", seconds, 0, 0);
    w__dirty();
}

const char *w_snake_back_text(void)
{
    return w_snake_left_s() > 0 ? "" : "Back tomorrow";
}

/* ---- the game ------------------------------------------------------------ */

static uint32_t snake_rand(w_snake_t *s, uint32_t n)
{
    uint32_t x = s->rng ? s->rng : 0x2545F491u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng = x;
    return (uint32_t)(((uint64_t)x * n) >> 32);
}

/* Puts the peanut on a free cell, each free cell equally likely. */
static void place_food(w_snake_t *s)
{
    uint8_t taken[(W_SNAKE_MAX + 7) / 8];
    memset(taken, 0, sizeof taken);
    for (unsigned i = 0; i < s->len; i++) {
        const unsigned cell = (unsigned)s->y[i] * W_SNAKE_W + s->x[i];
        taken[cell / 8] = (uint8_t)(taken[cell / 8] | (1u << (cell % 8)));
    }
    const unsigned free_cells = (unsigned)W_SNAKE_MAX - s->len;
    if (free_cells == 0) {
        return;
    }
    unsigned pick = snake_rand(s, free_cells);
    for (unsigned cell = 0; cell < W_SNAKE_MAX; cell++) {
        if (taken[cell / 8] & (1u << (cell % 8))) {
            continue;
        }
        if (pick-- == 0) {
            s->food_x = (uint8_t)(cell % W_SNAKE_W);
            s->food_y = (uint8_t)(cell / W_SNAKE_W);
            return;
        }
    }
}

void w_snake_init(w_snake_t *s, uint32_t seed)
{
    memset(s, 0, sizeof *s);
    s->rng = seed ? seed : 0x2545F491u;
    s->len = 3;
    for (int i = 0; i < 3; i++) {
        s->x[i] = (uint8_t)(W_SNAKE_W / 2 - i);
        s->y[i] = (uint8_t)(W_SNAKE_H / 2);
    }
    s->dir = W_DIR_RIGHT;
    s->next_dir = W_DIR_RIGHT;
    place_food(s);
}

void w_snake_turn(w_snake_t *s, int dir)
{
    if (dir < W_DIR_UP || dir > W_DIR_LEFT) {
        return;
    }
    /* Straight back into itself: ignored. */
    if (((dir + 2) & 3) == s->dir) {
        return;
    }
    s->next_dir = (uint8_t)dir;
}

void w_snake_step(w_snake_t *s)
{
    static const int8_t dx[4] = { 0, 1, 0, -1 };
    static const int8_t dy[4] = { -1, 0, 1, 0 };
    s->dir = (uint8_t)(s->next_dir & 3u);
    s->grew = 0;
    s->bumped = 0;
    if (s->len < 1 || s->len > W_SNAKE_MAX) {
        w_snake_init(s, s->rng);
        return;
    }
    const uint8_t hx = (uint8_t)((s->x[0] + dx[s->dir] + W_SNAKE_W) % W_SNAKE_W);
    const uint8_t hy = (uint8_t)((s->y[0] + dy[s->dir] + W_SNAKE_H) % W_SNAKE_H);
    const bool eats = hx == s->food_x && hy == s->food_y;
    if (eats && s->len < W_SNAKE_MAX) {
        s->len++;
    }
    /* Everything moves one place back; the tail cell is left unless it grew. */
    for (unsigned i = s->len - 1u; i > 0; i--) {
        s->x[i] = s->x[i - 1];
        s->y[i] = s->y[i - 1];
    }
    s->x[0] = hx;
    s->y[0] = hy;
    if (eats) {
        s->grew = 1;
        if (s->len >= W_SNAKE_MAX) {
            s->len = 3; /* the board is full: start small again */
        }
        place_food(s);
        return;
    }
    for (unsigned i = 1; i < s->len; i++) {
        if (s->x[i] == hx && s->y[i] == hy) {
            s->len = 3; /* a bite never ends the game */
            s->bumped = 1;
            break;
        }
    }
}

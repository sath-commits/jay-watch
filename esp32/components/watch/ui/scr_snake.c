/* SPDX-License-Identifier: Apache-2.0 */
/* Snake. Swipe to turn. No score. The walls wrap and
 * biting itself only shortens the snake, so a round never ends in a loss.
 * Play time is capped by the Sheet; when it runs out Jay is resting and the
 * screen says when Snake is back.
 *
 * Each step redraws only the cells that changed: the new head, the old head
 * and the cell the tail left. */
#include <stdio.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"

#define CELL 21
#define BOARD (W_SNAKE_W * CELL)   /* 315 */
#define BX ((W_W - BOARD) / 2)
#define BY 76
#define BODY 15                    /* body thickness */
#define SWIPE 22                   /* pixels of travel that make a turn */

static const uint32_t COLOUR[4][2] = {
    {0x3FC97A, 0x8EF0B4}, /* green: body, head */
    {0xF27DB8, 0xFFC2E0}, /* pink */
    {0x4DA3FF, 0xA9D3FF}, /* blue */
    {0xFFB84D, 0xFFDCA6}, /* amber */
};

static w_snake_t s_snake;
static lv_obj_t *s_root, *s_board, *s_left, *s_hint, *s_pause_icon;
static lv_timer_t *s_step;
static uint32_t s_play_ms, s_mark;
static bool s_paused, s_over;
static lv_point_t s_from;
static int s_colour;

static void account(void)
{
    if (!s_paused && !s_over)
        s_play_ms += lv_tick_elaps(s_mark);
    s_mark = lv_tick_get();
    if (s_play_ms >= 1000) {
        w_snake_played((int)(s_play_ms / 1000));
        s_play_ms %= 1000;
    }
}

static void show_left(void)
{
    char buf[24];
    int left = w_snake_left_s();
    if (left >= 60)
        snprintf(buf, sizeof(buf), "%d min left", (left + 59) / 60);
    else
        snprintf(buf, sizeof(buf), "%d s left", left);
    if (s_left)
        lv_label_set_text(s_left, buf);
}

static void cell_area(int cx, int cy, lv_area_t *a)
{
    lv_area_t b;
    lv_obj_get_coords(s_board, &b);
    a->x1 = b.x1 + cx * CELL;
    a->y1 = b.y1 + cy * CELL;
    a->x2 = a->x1 + CELL - 1;
    a->y2 = a->y1 + CELL - 1;
}

static void touch_cell(int cx, int cy)
{
    lv_area_t a;
    cell_area(cx, cy, &a);
    /* the joint to a neighbour reaches half a cell out */
    lv_area_increase(&a, CELL / 2, CELL / 2);
    lv_obj_invalidate_area(s_board, &a);
}

static bool overlaps(const lv_area_t *a, const lv_area_t *b)
{
    return a->x1 <= b->x2 && a->x2 >= b->x1 && a->y1 <= b->y2 && a->y2 >= b->y1;
}

static void board_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_area_t *clip = &layer->_clip_area;
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.radius = LV_RADIUS_CIRCLE;
    lv_area_t a, c;
    int pad = (CELL - BODY) / 2;

    /* the peanut */
    cell_area(s_snake.food_x, s_snake.food_y, &c);
    if (overlaps(&c, clip)) {
        r.bg_color = lv_color_hex(W_AMBER);
        a = (lv_area_t){c.x1 + 2, c.y1 + 2, c.x1 + 12, c.y1 + 12};
        lv_draw_rect(layer, &r, &a);
        a = (lv_area_t){c.x1 + 8, c.y1 + 8, c.x1 + 18, c.y1 + 18};
        lv_draw_rect(layer, &r, &a);
    }

    /* the body, tail first so the head sits on top */
    r.bg_color = lv_color_hex(COLOUR[s_colour][0]);
    for (int i = (int)s_snake.len - 1; i >= 0; i--) {
        cell_area(s_snake.x[i], s_snake.y[i], &c);
        a = (lv_area_t){c.x1 + pad, c.y1 + pad, c.x2 - pad, c.y2 - pad};
        if (i > 0) {
            /* stretch to the piece before it (nearer the head), unless that is across the wall */
            int dx = (int)s_snake.x[i - 1] - (int)s_snake.x[i], dy = (int)s_snake.y[i - 1] - (int)s_snake.y[i];
            if (dx == 1 && dy == 0)
                a.x2 += CELL;
            else if (dx == -1 && dy == 0)
                a.x1 -= CELL;
            else if (dy == 1 && dx == 0)
                a.y2 += CELL;
            else if (dy == -1 && dx == 0)
                a.y1 -= CELL;
        }
        if (!overlaps(&a, clip))
            continue;
        lv_draw_rect(layer, &r, &a);
    }
    /* the head: a lighter ball with two eyes */
    cell_area(s_snake.x[0], s_snake.y[0], &c);
    a = c;
    lv_area_increase(&a, 2, 2);
    if (overlaps(&a, clip)) {
        r.bg_color = lv_color_hex(COLOUR[s_colour][1]);
        lv_draw_rect(layer, &r, &a);
        r.bg_color = lv_color_hex(0x0B1220);
        int mx = (c.x1 + c.x2) / 2, my = (c.y1 + c.y2) / 2;
        bool across = s_snake.dir == W_DIR_UP || s_snake.dir == W_DIR_DOWN;
        for (int k = -1; k <= 1; k += 2) {
            int ex = across ? mx + k * 5 : mx + (s_snake.dir == W_DIR_RIGHT ? 3 : -3);
            int ey = across ? my + (s_snake.dir == W_DIR_DOWN ? 3 : -3) : my + k * 5;
            a = (lv_area_t){ex - 2, ey - 2, ex + 2, ey + 2};
            lv_draw_rect(layer, &r, &a);
        }
    }
}

static void resting(void);

static void step_cb(lv_timer_t *t)
{
    (void)t;
    account();
    if (w_snake_left_s() <= 0) {
        resting();
        return;
    }
    int tail = (int)s_snake.len - 1;
    int tx = s_snake.x[tail], ty = s_snake.y[tail];
    int t2x = s_snake.x[tail > 0 ? tail - 1 : 0], t2y = s_snake.y[tail > 0 ? tail - 1 : 0];
    int hx = s_snake.x[0], hy = s_snake.y[0];
    int fx = s_snake.food_x, fy = s_snake.food_y;
    w_snake_step(&s_snake);
    if (s_snake.bumped) {
        lv_obj_invalidate(s_board);
        w_ui_buzz(W_BUZZ_TAP);
    } else {
        touch_cell(tx, ty);
        touch_cell(t2x, t2y);
        touch_cell(hx, hy);
        touch_cell(s_snake.x[0], s_snake.y[0]);
        if (s_snake.grew) {
            touch_cell(fx, fy);
            touch_cell(s_snake.food_x, s_snake.food_y);
            w_ui_buzz(W_BUZZ_TAP);
        }
    }
    /* a little quicker as it grows, never frantic */
    int ms = 250 - (int)s_snake.len * 2;
    lv_timer_set_period(s_step, (uint32_t)(ms < 170 ? 170 : ms));
    static int shown = -1;
    int left = w_snake_left_s();
    int key = left >= 60 ? (left + 59) / 60 : -left;
    if (key != shown) {
        shown = key;
        show_left();
    }
}

static void touch(lv_event_t *e)
{
    lv_indev_t *in = lv_indev_active();
    if (!in || s_over)
        return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        s_from = p;
        return;
    }
    int dx = p.x - s_from.x, dy = p.y - s_from.y;
    int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
    if (ax < SWIPE && ay < SWIPE)
        return;
    w_snake_turn(&s_snake, ax > ay ? (dx > 0 ? W_DIR_RIGHT : W_DIR_LEFT) : (dy > 0 ? W_DIR_DOWN : W_DIR_UP));
    s_from = p; /* one long drag can make several turns */
}

static void pause_tap(lv_event_t *e)
{
    (void)e;
    account();
    s_paused = !s_paused;
    s_mark = lv_tick_get();
    lv_label_set_text(s_pause_icon, s_paused ? W_I_PLAY : W_I_PAUSE);
    lv_label_set_text(s_hint, s_paused ? "Paused" : "Swipe to turn");
    if (s_paused)
        lv_timer_pause(s_step);
    else
        lv_timer_resume(s_step);
}

static void more(lv_event_t *e)
{
    (void)e;
    w_ui_replace(W_SCR_TICKETS, 0);
}

static void leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

/* Time is up: Jay is resting, and here is when Snake is back. */
static void resting(void)
{
    account();
    s_over = true;
    if (s_step) {
        lv_timer_delete(s_step);
        s_step = NULL;
    }
    lv_obj_clean(s_root);
    s_left = NULL;
    w_ui_header(s_root, "Snake");
    lv_obj_t *jay = w_jay_create(s_root, 110);
    lv_obj_set_pos(jay, 102, 70);
    w_jay_hat(jay, w_ui_jay_hat());
    w_jay_mode(jay, W_JAY_SLEEP);
    lv_obj_t *t = w_text(s_root, &w_font_28, W_WHITE, "Snake is resting");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 300);
    const char *back = w_snake_back_text();
    lv_obj_t *b = w_text(s_root, &w_font_18, W_TEXT2, back[0] ? back : "Back tomorrow");
    lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 338);
    const w_cfg_t *cfg = w_cfg();
    bool ticket = false;
    for (int i = 0; i < cfg->n_rew; i++)
        ticket = ticket || cfg->rew[i].snake_min > 0;
    if (ticket) {
        int half = (W_CW - 12) / 2;
        w_pill(s_root, W_MX, 384, half, 56, W_CARD, W_WHITE, "OK", leave, NULL);
        w_pill(s_root, W_MX + half + 12, 384, half, 56, W_AMBER, W_INK, "Prizes", more, NULL);
    } else {
        w_pill(s_root, W_MX, 384, W_CW, 56, W_CARD, W_WHITE, "OK", leave, NULL);
    }
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_root = root;
    s_step = NULL;
    s_left = NULL;
    s_play_ms = 0;
    s_paused = false;
    s_over = false;
    s_mark = lv_tick_get();
    s_colour = w_state()->snake_colour & 3;
    if (w_snake_left_s() <= 0) {
        resting();
        return;
    }
    s_left = w_header(root, "Snake", "");
    show_left();

    lv_obj_t *frame = w_card(root, BX - 4, BY - 4, BOARD + 8, BOARD + 8, 22);
    lv_obj_set_style_bg_color(frame, lv_color_hex(0x080810), 0);
    lv_obj_set_style_border_color(frame, lv_color_hex(0x232A36), 0);
    lv_obj_set_style_border_width(frame, 3, 0);
    s_board = w_box(root, BX, BY, BOARD, BOARD);
    lv_obj_add_event_cb(s_board, board_draw, LV_EVENT_DRAW_MAIN, NULL);

    /* the whole screen takes the swipes */
    lv_obj_t *pad = w_box(root, 0, 0, W_W, W_H);
    lv_obj_add_flag(pad, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(pad, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(pad, touch, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(pad, touch, LV_EVENT_PRESSING, NULL);

    s_hint = w_text(root, &w_font_18, W_TEXT2, "Swipe to turn");
    lv_obj_set_pos(s_hint, W_MX + 8, 420);
    lv_obj_t *p = w_icon_disc(root, 48, W_CARD, &w_icon_20, W_I_PAUSE, W_WHITE);
    lv_obj_set_pos(p, W_W - W_MX - 8 - 48, 406);
    lv_obj_set_ext_click_area(p, 10);
    w_click(p, pause_tap, NULL);
    s_pause_icon = lv_obj_get_child(p, 0);

    w_snake_init(&s_snake, w_rand());
    s_step = lv_timer_create(step_cb, 250, NULL);
}

static void close(void)
{
    account();
    if (s_play_ms >= 500)
        w_snake_played(1);
    s_play_ms = 0;
    if (s_step) {
        lv_timer_delete(s_step);
        s_step = NULL;
    }
}

/* Dark with the game kept: the snake waits, and the dark time is not play time. */
static void dark(bool on)
{
    if (s_over || !s_step)
        return;
    if (on) {
        account();
        lv_timer_pause(s_step);
    } else {
        s_mark = lv_tick_get();
        if (!s_paused)
            lv_timer_resume(s_step);
    }
}

const w_screen_t w_scr_snake = {.name = "snake", .open = open, .close = close, .dark = dark, .flags = W_SCRF_GAME | W_SCRF_NOSWIPE};

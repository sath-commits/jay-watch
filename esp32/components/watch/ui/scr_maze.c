/* SPDX-License-Identifier: Apache-2.0 */
/* The tilt maze. Tip the watch and the ball rolls; get it to the star and
 * keep it out of the holes. No score and no way to lose: a ball that falls in
 * a hole starts the maze again, a finished maze makes the next one a little
 * bigger. Play time comes out of the same daily allowance as Snake.
 *
 * "Level" is how she holds the watch when a maze starts, not flat on a table:
 * the first frames are averaged and the tilt is measured from there.
 *
 * Which way the sensor's axes point on this watch is found, not assumed: the
 * first time, she tips the watch towards two stars and the two answers are
 * kept (port->pref). "Set tilt" on the paused game does it again.
 *
 * Each frame redraws only where the ball was and where it is. */
#include <stdio.h>
#include <stdlib.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"

#define BOARD 336
#define BX ((W_W - BOARD) / 2)
#define BY 74
#define FRAME_MS 33
#define LEVEL_FRAMES 12    /* frames averaged for "level" ... */
#define LEVEL_STILL_MG 60  /* ... which must agree this closely, summed over the axes ... */
#define LEVEL_GIVE_UP 90   /* ... but after this many frames of fidgeting, the last ones do */
#define SLICE_MS 16        /* the ball is rolled in steps this long, however long a frame took */
#define LEVEL_WAIT 30      /* after the setup's last tip: a second to bring the watch back */
#define FALL_FRAMES 9
#define SETUP_MG 280       /* a tip this big is an answer ... */
#define SETUP_FRAMES 6     /* ... when it holds this long */
#define LEVEL_MAX 99

#define FLOOR 0x131C29
#define WALL 0x62749A
#define BALL 0xFF7A5C
#define BALL_SHINE 0xFFD9CC
#define HOLE 0x000000
#define HOLE_RIM 0x05080D

enum { PLAY, FALLING, SETUP_FLAT, SETUP_DOWN, SETUP_RIGHT, OVER };

static w_maze_t s_maze;
static lv_obj_t *s_root, *s_board, *s_left, *s_hint, *s_pause_icon, *s_fix, *s_star;
static lv_timer_t *s_frame;
static int s_mode, s_level, s_cell, s_wall_px, s_ball_px;
static int s_f[3], s_n[3];            /* the axes smoothed, and at "level" */
static int s_level_frames;            /* frames still to average into s_n */
static int s_level_wait, s_level_tries, s_level_first[3];
static int32_t s_level_sum[3];
static lv_obj_t *s_setup_ball, *s_setup_text;
static int s_down, s_down_sign, s_right, s_right_sign; /* which axis grows when that edge dips */
static int s_setup_axis, s_setup_sign, s_setup_run;
static int s_fall_i, s_fall_x, s_fall_y;
static int s_bx, s_by, s_br;          /* the ball as last drawn, board pixels */
static uint32_t s_play_ms, s_mark, s_last;
static bool s_paused, s_have_f;

/* What a session was like, for tuning from afar: sent as "sys" events 8 to 10
 * when the maze closes (docs/protocol.md). */
static uint32_t s_diag_frames, s_diag_ms, s_diag_tip;
static int s_diag_peak;

static void build_game(void);
static void build_setup(int step);

/* ---- the kept tilt directions and level ------------------------------------- */

static int pref(int key, int set)
{
    const w_port_t *p = w_port();
    return p && p->pref ? p->pref(key, set) : 0;
}

static bool load_tilt(void)
{
    int v = pref(W_PREF_TILT, -1) - 1;
    if (v < 0 || v > 63)
        return false;
    s_down = v & 3;
    s_down_sign = (v & 4) ? -1 : 1;
    s_right = (v >> 3) & 3;
    s_right_sign = (v & 32) ? -1 : 1;
    return s_down < 3 && s_right < 3 && s_down != s_right;
}

static void save_tilt(void)
{
    pref(W_PREF_TILT, 1 + s_down + (s_down_sign < 0 ? 4 : 0) + s_right * 8 + (s_right_sign < 0 ? 32 : 0));
}

static bool read_tilt(void)
{
    const w_port_t *p = w_port();
    int raw[3];
    if (!p || !p->tilt || !p->tilt(raw))
        return false;
    for (int i = 0; i < 3; i++)
        s_f[i] = s_have_f ? s_f[i] + (raw[i] - s_f[i]) / 2 : raw[i];
    s_have_f = true;
    return true;
}

/* "Level" is the average of a few frames in a row that agree: a watch still
 * being moved into place is not level yet. */
static void find_level(int wait)
{
    s_level_wait = wait;
    s_level_tries = 0;
    s_level_frames = LEVEL_FRAMES;
    s_level_sum[0] = s_level_sum[1] = s_level_sum[2] = 0;
}

/* One frame of finding level; s_level_frames is 0 once s_n holds it. */
static void level_frame(void)
{
    if (s_level_wait > 0) {
        s_level_wait--;
        return;
    }
    if (s_level_frames == LEVEL_FRAMES)
        for (int i = 0; i < 3; i++)
            s_level_first[i] = s_f[i];
    int off = 0;
    for (int i = 0; i < 3; i++)
        off += abs(s_f[i] - s_level_first[i]);
    if (off > LEVEL_STILL_MG && ++s_level_tries < LEVEL_GIVE_UP) {
        s_level_frames = LEVEL_FRAMES;
        s_level_sum[0] = s_level_sum[1] = s_level_sum[2] = 0;
        return;
    }
    for (int i = 0; i < 3; i++)
        s_level_sum[i] += s_f[i];
    s_level_tries++;
    if (--s_level_frames == 0)
        for (int i = 0; i < 3; i++)
            s_n[i] = (int)(s_level_sum[i] / LEVEL_FRAMES);
}

/* ---- play time --------------------------------------------------------------- */

static void account(void)
{
    if (s_mode == PLAY && !s_paused)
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

/* ---- drawing ------------------------------------------------------------------ */

static int px(int32_t units)
{
    return (int)(units * s_cell / W_MAZE_ONE);
}

static bool overlaps(const lv_area_t *a, const lv_area_t *b)
{
    return a->x1 <= b->x2 && a->x2 >= b->x1 && a->y1 <= b->y2 && a->y2 >= b->y1;
}

static void disc(lv_layer_t *layer, const lv_area_t *clip, int cx, int cy, int r, uint32_t colour)
{
    lv_area_t a = {cx - r, cy - r, cx + r, cy + r};
    if (r <= 0 || !overlaps(&a, clip))
        return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_color = lv_color_hex(colour);
    lv_draw_rect(layer, &d, &a);
}

static void board_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    const lv_area_t *clip = &layer->_clip_area;
    lv_area_t b;
    lv_obj_get_coords(s_board, &b);
    const int n = s_maze.n, half = s_wall_px / 2;

    for (int k = 0; k < s_maze.n_holes; k++) {
        int cx = b.x1 + s_maze.hole_x[k] * s_cell + s_cell / 2, cy = b.y1 + s_maze.hole_y[k] * s_cell + s_cell / 2;
        int r = px(W_MAZE_HOLE_R);
        disc(layer, clip, cx, cy, r + 2, HOLE_RIM);
        disc(layer, clip, cx, cy, r, HOLE);
    }

    lv_draw_rect_dsc_t w;
    lv_draw_rect_dsc_init(&w);
    w.radius = half;
    w.bg_color = lv_color_hex(WALL);
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            int ox = b.x1 + x * s_cell, oy = b.y1 + y * s_cell;
            if (x + 1 < n && (s_maze.wall[y][x] & 1)) {
                lv_area_t a = {ox + s_cell - half, oy - half, ox + s_cell + half - 1, oy + s_cell + half - 1};
                if (overlaps(&a, clip))
                    lv_draw_rect(layer, &w, &a);
            }
            if (y + 1 < n && (s_maze.wall[y][x] & 2)) {
                lv_area_t a = {ox - half, oy + s_cell - half, ox + s_cell + half - 1, oy + s_cell + half - 1};
                if (overlaps(&a, clip))
                    lv_draw_rect(layer, &w, &a);
            }
        }
    }

    /* the ball: a marble with a little shine */
    disc(layer, clip, b.x1 + s_bx, b.y1 + s_by, s_br, BALL);
    disc(layer, clip, b.x1 + s_bx - s_br / 3, b.y1 + s_by - s_br / 3, s_br / 3, BALL_SHINE);
}

static void touch_ball(int x, int y, int r)
{
    lv_area_t b, a;
    lv_obj_get_coords(s_board, &b);
    a = (lv_area_t){b.x1 + x - r - 2, b.y1 + y - r - 2, b.x1 + x + r + 2, b.y1 + y + r + 2};
    lv_obj_invalidate_area(s_board, &a);
}

static void move_ball(int x, int y, int r)
{
    if (x == s_bx && y == s_by && r == s_br)
        return;
    touch_ball(s_bx, s_by, s_br);
    s_bx = x;
    s_by = y;
    s_br = r;
    touch_ball(s_bx, s_by, s_br);
}

/* ---- the end of a maze, and of the day's play ------------------------------------ */

static void stop_frames(void)
{
    if (s_frame) {
        lv_timer_delete(s_frame);
        s_frame = NULL;
    }
}

static void leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

static void again(lv_event_t *e)
{
    (void)e;
    w_ui_replace(W_SCR_MAZE, 0);
}

static void tickets(lv_event_t *e)
{
    (void)e;
    w_ui_replace(W_SCR_TICKETS, 0);
}

static void finished(void)
{
    account();
    s_mode = OVER;
    s_setup_ball = NULL;
    s_setup_text = NULL;
    stop_frames();
    if (s_level < LEVEL_MAX)
        pref(W_PREF_MAZE, s_level + 1);
    w_ui_buzz(W_BUZZ_DONE);
    w_ui_sound(W_SND_DONE);
    lv_obj_clean(s_root);
    s_left = NULL;
    char title[16];
    snprintf(title, sizeof(title), "Maze %d", s_level);
    w_header(s_root, title, "");
    lv_obj_t *jay = w_jay_create(s_root, 110);
    lv_obj_set_pos(jay, 205 - 103 - 6, 78);
    w_jay_hat(jay, w_ui_jay_hat());
    w_jay_mode(jay, W_JAY_IDLE);
    w_jay_trick(jay, W_JAY_DANCE);
    lv_obj_t *t = w_text(s_root, &w_font_28, W_WHITE, "You did it!");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 312);
    int half = (W_CW - 12) / 2;
    w_pill(s_root, W_MX, 384, half, 56, W_CARD, W_WHITE, "Done", leave, NULL);
    w_pill(s_root, W_MX + half + 12, 384, half, 56, W_AMBER, W_INK, "Next maze", again, NULL);
}

static void message(const char *title, const char *sub, bool jay_asleep)
{
    account();
    s_mode = OVER;
    s_setup_ball = NULL;
    s_setup_text = NULL;
    stop_frames();
    lv_obj_clean(s_root);
    s_left = NULL;
    w_ui_header(s_root, "Maze");
    lv_obj_t *jay = w_jay_create(s_root, 110);
    lv_obj_set_pos(jay, 102, 70);
    w_jay_hat(jay, w_ui_jay_hat());
    w_jay_mode(jay, jay_asleep ? W_JAY_SLEEP : W_JAY_IDLE);
    lv_obj_t *t = w_text(s_root, &w_font_28, W_WHITE, title);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 300);
    lv_obj_t *b = w_text(s_root, &w_font_18, W_TEXT2, sub);
    lv_obj_align(b, LV_ALIGN_TOP_MID, 0, 338);
}

/* Time is up: the same rest as Snake's, and the same way to more. */
static void resting(void)
{
    const char *back = w_snake_back_text();
    message("Games are resting", back[0] ? back : "Back tomorrow", true);
    const w_cfg_t *cfg = w_cfg();
    bool ticket = false;
    for (int i = 0; i < cfg->n_rew; i++)
        ticket = ticket || cfg->rew[i].snake_min > 0;
    if (ticket) {
        int half = (W_CW - 12) / 2;
        w_pill(s_root, W_MX, 384, half, 56, W_CARD, W_WHITE, "OK", leave, NULL);
        w_pill(s_root, W_MX + half + 12, 384, half, 56, W_AMBER, W_INK, "Prizes", tickets, NULL);
    } else {
        w_pill(s_root, W_MX, 384, W_CW, 56, W_CARD, W_WHITE, "OK", leave, NULL);
    }
}

/* ---- one frame ------------------------------------------------------------------- */

static void play_frame(int dt)
{
    account();
    if (w_snake_left_s() <= 0) {
        resting();
        return;
    }
    if (s_level_frames > 0) {
        /* finding "level": the ball waits */
        level_frame();
        if (s_level_frames == 0)
            lv_label_set_text(s_hint, "Tip to roll");
        return;
    }
    int ax = s_right_sign * (s_f[s_right] - s_n[s_right]);
    int ay = s_down_sign * (s_f[s_down] - s_n[s_down]);
    /* Real time, whatever the frame rate: a slow frame must not turn into slow motion. */
    for (int left = dt > 250 ? 250 : dt; left > 0 && !s_maze.fell && !s_maze.won; left -= SLICE_MS)
        w_maze_step(&s_maze, ax, ay, left > SLICE_MS ? SLICE_MS : left);
    int tip = abs(ax) > abs(ay) ? abs(ax) : abs(ay);
    s_diag_frames++;
    s_diag_ms += (uint32_t)dt;
    s_diag_tip += (uint32_t)tip;
    if (tip > s_diag_peak)
        s_diag_peak = tip;
    /* Her hands are busy tipping, not touching: moving is what keeps the screen on. */
    if (abs(ax) + abs(ay) > 70 || abs((int)s_maze.vx) + abs((int)s_maze.vy) > 150)
        lv_display_trigger_activity(NULL);
    move_ball(px(s_maze.x), px(s_maze.y), s_ball_px);
    if (s_maze.fell) {
        s_mode = FALLING;
        s_fall_i = 0;
        s_fall_x = s_maze.hole_x[s_maze.fell - 1] * s_cell + s_cell / 2;
        s_fall_y = s_maze.hole_y[s_maze.fell - 1] * s_cell + s_cell / 2;
        w_ui_buzz(W_BUZZ_TAP);
    } else if (s_maze.won) {
        finished();
        return;
    }
    static int shown = -1;
    int left = w_snake_left_s();
    int key = left >= 60 ? (left + 59) / 60 : -left;
    if (key != shown) {
        shown = key;
        show_left();
    }
}

/* The ball slips into the hole, then is back at the start. */
static void fall_frame(void)
{
    s_fall_i++;
    if (s_fall_i >= FALL_FRAMES) {
        /* Back at the start. "Level" stays as it was: the watch is still
         * tipped the way that rolled the ball in. */
        w_maze_start(&s_maze);
        s_mode = PLAY;
        s_mark = lv_tick_get();
        move_ball(px(s_maze.x), px(s_maze.y), s_ball_px);
        return;
    }
    int x = s_bx + (s_fall_x - s_bx) / 2, y = s_by + (s_fall_y - s_by) / 2;
    move_ball(x, y, s_ball_px * (FALL_FRAMES - s_fall_i) / FALL_FRAMES);
}

/* Setup: wait for a clear, steady tip, and take the axis that changed most.
 * The axis that carries gravity while the watch is held flat is the screen's
 * own and is left out. The ball in the picture slides with the tip. */
static void setup_frame(void)
{
    if (s_mode == SETUP_FLAT) {
        if (s_level_frames == 0)
            return; /* waiting for Ready */
        level_frame();
        if (s_level_frames > 0)
            return;
        /* Flat enough? Gravity must sit on one axis, three times the others. */
        int a[3] = {abs(s_n[0]), abs(s_n[1]), abs(s_n[2])};
        int up = a[0] >= a[1] && a[0] >= a[2] ? 0 : a[1] >= a[2] ? 1 : 2;
        if (a[up] < 3 * a[(up + 1) % 3] || a[up] < 3 * a[(up + 2) % 3]) {
            find_level(0);
            return;
        }
        w_ui_buzz(W_BUZZ_TAP);
        build_setup(SETUP_DOWN);
        return;
    }
    int up = 0;
    for (int i = 1; i < 3; i++)
        if (abs(s_n[i]) > abs(s_n[up]))
            up = i;
    int axis = -1, most = 0;
    for (int i = 0; i < 3; i++) {
        if (i == up || (s_mode == SETUP_RIGHT && i == s_down))
            continue;
        int d = s_f[i] - s_n[i];
        if (abs(d) > abs(most)) {
            most = d;
            axis = i;
        }
    }
    int slide = abs(most) > SETUP_MG ? SETUP_MG : abs(most);
    if (s_setup_ball)
        lv_obj_set_pos(s_setup_ball, BOARD / 2 - 18 + (s_mode == SETUP_RIGHT ? slide * 110 / SETUP_MG : 0),
                       110 - 18 + (s_mode == SETUP_DOWN ? slide * 62 / SETUP_MG : 0));
    if (axis < 0 || abs(most) < SETUP_MG) {
        s_setup_run = 0;
        return;
    }
    lv_display_trigger_activity(NULL);
    int sign = most > 0 ? 1 : -1;
    if (axis != s_setup_axis || sign != s_setup_sign) {
        s_setup_axis = axis;
        s_setup_sign = sign;
        s_setup_run = 0;
    }
    if (++s_setup_run < SETUP_FRAMES)
        return;
    s_setup_run = 0;
    s_setup_axis = -1;
    w_ui_buzz(W_BUZZ_TAP);
    if (s_mode == SETUP_DOWN) {
        s_down = axis;
        s_down_sign = sign;
        build_setup(SETUP_RIGHT);
    } else {
        s_right = axis;
        s_right_sign = sign;
        save_tilt();
        build_game();
        find_level(LEVEL_WAIT); /* she is still tipped to the right: let her come back */
    }
}

static void frame_cb(lv_timer_t *t)
{
    (void)t;
    int dt = (int)lv_tick_elaps(s_last);
    s_last = lv_tick_get();
    if (!read_tilt()) {
        message("No tilt sensor", "The maze needs it to play", false);
        w_pill(s_root, W_MX, 384, W_CW, 56, W_CARD, W_WHITE, "OK", leave, NULL);
        return;
    }
    if (s_mode == PLAY)
        play_frame(dt);
    else if (s_mode == FALLING)
        fall_frame();
    else if (s_mode != OVER)
        setup_frame();
}

/* ---- screens ---------------------------------------------------------------------- */

static void ready_tap(lv_event_t *e)
{
    (void)e;
    if (s_mode != SETUP_FLAT || s_level_frames > 0)
        return;
    find_level(0);
    lv_obj_add_flag(lv_event_get_target_obj(e), LV_OBJ_FLAG_HIDDEN);
    if (s_setup_text)
        lv_label_set_text(s_setup_text, "keep it flat and still...");
}

/* Three small steps: hold it flat, tip to the star below, tip to the star on
 * the right. The ball and the star are the whole instruction. */
static void build_setup(int step)
{
    s_mode = step;
    s_setup_axis = -1;
    s_setup_run = 0;
    s_level_frames = 0;
    lv_obj_clean(s_root);
    s_left = NULL;
    s_board = NULL;
    w_header(s_root, "Maze", step == SETUP_FLAT ? "1 of 3" : step == SETUP_DOWN ? "2 of 3" : "3 of 3");
    lv_obj_t *pad = w_card(s_root, BX, 96, BOARD, 220, 28);
    lv_obj_set_style_bg_color(pad, lv_color_hex(FLOOR), 0);
    s_setup_ball = w_card(pad, BOARD / 2 - 18, 110 - 18, 36, 36, 18);
    lv_obj_set_style_bg_color(s_setup_ball, lv_color_hex(BALL), 0);
    if (step != SETUP_FLAT) {
        lv_obj_t *star = w_icon(pad, &w_icon_30, W_I_STAR, W_AMBER);
        if (step == SETUP_DOWN)
            lv_obj_align(star, LV_ALIGN_BOTTOM_MID, 0, -14);
        else
            lv_obj_align(star, LV_ALIGN_RIGHT_MID, -18, 0);
    }
    const char *big = step == SETUP_FLAT ? "Hold the watch flat" : step == SETUP_DOWN ? "Tip the ball down" : "Now tip it right";
    const char *small = step == SETUP_FLAT ? "like a plate, then tap Ready"
                        : step == SETUP_DOWN ? "to the star, and hold it there" : "to the star, and hold it there";
    lv_obj_t *t = w_text(s_root, &w_font_28, W_WHITE, big);
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 332);
    s_setup_text = w_text(s_root, &w_font_18, W_TEXT2, small);
    lv_obj_align(s_setup_text, LV_ALIGN_TOP_MID, 0, 370);
    if (step == SETUP_FLAT)
        w_pill(s_root, W_MX, 412, W_CW, 56, W_AMBER, W_INK, "Ready", ready_tap, NULL);
}

static void pause_tap(lv_event_t *e)
{
    (void)e;
    if (s_mode != PLAY && s_mode != FALLING)
        return;
    account();
    s_paused = !s_paused;
    s_mark = lv_tick_get();
    lv_label_set_text(s_pause_icon, s_paused ? W_I_PLAY : W_I_PAUSE);
    if (s_paused) {
        lv_timer_pause(s_frame);
        lv_obj_add_flag(s_hint, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_fix, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_hint, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_fix, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_hint, "Hold still...");
        find_level(0);
        s_last = lv_tick_get();
        lv_timer_resume(s_frame);
    }
}

static void fix_tap(lv_event_t *e)
{
    (void)e;
    s_paused = false;
    s_last = lv_tick_get();
    lv_timer_resume(s_frame);
    build_setup(SETUP_FLAT);
}

static void build_game(void)
{
    char title[16];
    lv_obj_clean(s_root);
    s_mode = PLAY;
    s_paused = false;
    s_mark = lv_tick_get();
    snprintf(title, sizeof(title), "Maze %d", s_level);
    s_left = w_header(s_root, title, "");
    show_left();

    lv_obj_t *frame = w_card(s_root, BX - 5, BY - 5, BOARD + 10, BOARD + 10, 16);
    lv_obj_set_style_bg_color(frame, lv_color_hex(FLOOR), 0);
    lv_obj_set_style_border_color(frame, lv_color_hex(WALL), 0);
    lv_obj_set_style_border_width(frame, 4, 0);
    s_board = w_box(s_root, BX, BY, BOARD, BOARD);
    lv_obj_add_event_cb(s_board, board_draw, LV_EVENT_DRAW_MAIN, NULL);

    s_cell = BOARD / s_maze.n;
    s_wall_px = px(2 * W_MAZE_WALL_H) < 4 ? 4 : px(2 * W_MAZE_WALL_H);
    s_ball_px = px(W_MAZE_BALL_R);
    s_bx = px(s_maze.x);
    s_by = px(s_maze.y);
    s_br = s_ball_px;

    s_star = w_icon(s_board, s_cell >= 56 ? &w_icon_30 : &w_icon_20, W_I_STAR, W_AMBER);
    lv_obj_update_layout(s_star);
    lv_obj_set_pos(s_star, s_maze.goal_x * s_cell + (s_cell - lv_obj_get_width(s_star)) / 2,
                   s_maze.goal_y * s_cell + (s_cell - lv_obj_get_height(s_star)) / 2);

    s_hint = w_text(s_root, &w_font_18, W_TEXT2, "Hold still...");
    lv_obj_set_pos(s_hint, W_MX + 8, 448);
    s_fix = w_pill(s_root, W_MX, 434, 150, 48, W_CARD, W_WHITE, "Set tilt", fix_tap, NULL);
    lv_obj_add_flag(s_fix, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *p = w_icon_disc(s_root, 48, W_CARD, &w_icon_20, W_I_PAUSE, W_WHITE);
    lv_obj_set_pos(p, W_W - W_MX - 8 - 48, 434);
    lv_obj_set_ext_click_area(p, 10);
    w_click(p, pause_tap, NULL);
    s_pause_icon = lv_obj_get_child(p, 0);
    s_setup_ball = NULL;
    s_setup_text = NULL;
    find_level(0);
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_root = root;
    s_frame = NULL;
    s_left = NULL;
    s_board = NULL;
    s_setup_ball = NULL;
    s_setup_text = NULL;
    s_level_frames = 0;
    s_diag_frames = s_diag_ms = s_diag_tip = 0;
    s_diag_peak = 0;
    s_play_ms = 0;
    s_paused = false;
    s_have_f = false;
    s_mode = OVER;
    s_mark = s_last = lv_tick_get();
    if (w_snake_left_s() <= 0) {
        resting();
        return;
    }
    s_level = pref(W_PREF_MAZE, -1);
    if (s_level < 1)
        s_level = 1;
    if (s_level > LEVEL_MAX)
        s_level = LEVEL_MAX;
    w_maze_init(&s_maze, s_level, w_rand());
    if (load_tilt())
        build_game();
    else
        build_setup(SETUP_FLAT);
    s_frame = lv_timer_create(frame_cb, FRAME_MS, NULL);
}

static void close(void)
{
    account();
    if (s_play_ms >= 500)
        w_snake_played(1);
    s_play_ms = 0;
    stop_frames();
    if (s_diag_frames >= 90 && s_diag_ms > 0) {
        /* 8: how far she tipped (average, most). 9: where "level" was, down
         * and right of flat. 10: gravity on the screen's own axis at level
         * (a check of the sensor's scale: the three make 1000), frames a
         * second times 10. All tilt in thousandths of g. */
        int up = 3 - s_down - s_right;
        w_log("sys", 8, (int32_t)(s_diag_tip / s_diag_frames), s_diag_peak);
        w_log("sys", 9, s_down_sign * s_n[s_down], s_right_sign * s_n[s_right]);
        w_log("sys", 10, up >= 0 && up < 3 ? s_n[up] : 0, (int32_t)(s_diag_frames * 10000u / s_diag_ms));
    }
    s_diag_frames = 0;
}

/* Dark with the game kept: the ball waits, and the dark time is not play time. */
static void dark(bool on)
{
    if (!s_frame)
        return;
    if (on) {
        account();
        lv_timer_pause(s_frame);
    } else {
        s_mark = s_last = lv_tick_get();
        if (s_mode == PLAY) {
            find_level(0);
            lv_label_set_text(s_hint, "Hold still...");
        }
        if (!s_paused)
            lv_timer_resume(s_frame);
    }
}

const w_screen_t w_scr_maze = {.name = "maze", .open = open, .close = close, .dark = dark, .flags = W_SCRF_GAME};

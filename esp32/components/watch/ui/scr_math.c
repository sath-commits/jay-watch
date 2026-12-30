/* SPDX-License-Identifier: Apache-2.0 */
/* The math game: ten quick questions, three big answer
 * buttons. The level is the Sheet's, or adapts to her answers on Auto. No
 * score is shown or kept: the dots show how the round went and that is all.
 * The questions are for the head and some take a while, so the screen waits
 * W_THINK_S for an answer and not a game's 15 seconds. */
#include <stdio.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"

static lv_obj_t *s_root, *s_count, *s_dot[W_MATH_QUESTIONS], *s_q, *s_btn[3], *s_lbl[3];
static lv_timer_t *s_next;
static w_math_q_t s_cur;
static int s_i, s_right, s_level;
static uint32_t s_t0;
static bool s_locked;

static void show_question(void);

static void finish(void)
{
    w_math_round_done(s_level, s_right, (int)(lv_tick_elaps(s_t0) / 1000));
    lv_obj_clean(s_root);
    w_header(s_root, "Math", "Done");
    lv_obj_t *jay = w_jay_create(s_root, 110);
    lv_obj_set_pos(jay, 205 - 103 - 6, 78);
    w_jay_hat(jay, w_ui_jay_hat());
    w_jay_mode(jay, W_JAY_IDLE);
    w_jay_trick(jay, s_right >= 8 ? W_JAY_DANCE : W_JAY_BOING);
    lv_obj_t *t = w_text(s_root, &w_font_28, W_WHITE, s_right >= 8 ? "Super thinking!" : "Nice work!");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 312);
    int half = (W_CW - 12) / 2;
    extern void w_math_again(lv_event_t *e);
    extern void w_math_leave(lv_event_t *e);
    w_pill(s_root, W_MX, 384, half, 56, W_CARD, W_WHITE, "Done", w_math_leave, NULL);
    w_pill(s_root, W_MX + half + 12, 384, half, 56, W_AMBER, W_INK, "Again", w_math_again, NULL);
}

void w_math_again(lv_event_t *e)
{
    (void)e;
    w_ui_replace(W_SCR_MATH, 0);
}

void w_math_leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

static void next_cb(lv_timer_t *t)
{
    (void)t;
    s_next = NULL;
    s_i++;
    if (s_i >= W_MATH_QUESTIONS)
        finish();
    else
        show_question();
}

static void answer(lv_event_t *e)
{
    int pick = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_locked)
        return;
    s_locked = true;
    bool right = pick == s_cur.answer;
    if (right)
        s_right++;
    lv_obj_set_style_bg_color(s_btn[s_cur.answer], lv_color_hex(W_GREEN), 0);
    lv_obj_set_style_text_color(s_lbl[s_cur.answer], lv_color_hex(W_INK), 0);
    if (!right) {
        lv_obj_set_style_bg_color(s_btn[pick], lv_color_hex(w_tint(W_CORAL, 45)), 0);
        w_ui_buzz(W_BUZZ_TAP);
    }
    lv_obj_set_style_bg_color(s_dot[s_i], lv_color_hex(right ? W_GREEN : W_CORAL), 0);
    /* a right answer moves on fast; a wrong one leaves the right one showing a little longer */
    s_next = lv_timer_create(next_cb, right ? 380 : 1100, NULL);
    lv_timer_set_repeat_count(s_next, 1);
}

static void show_question(void)
{
    char buf[32];
    s_locked = false;
    w_math_make(s_level, &s_cur);
    snprintf(buf, sizeof(buf), "%d of %d", s_i + 1, W_MATH_QUESTIONS);
    lv_label_set_text(s_count, buf);
    lv_obj_set_style_bg_color(s_dot[s_i], lv_color_hex(W_BLUE), 0);
    const char *op = s_cur.op == '+' ? "+" : s_cur.op == '-' ? "\xE2\x88\x92" : s_cur.op == 'x' ? "\xC3\x97" : "\xC3\xB7";
    snprintf(buf, sizeof(buf), "%d %s %d", s_cur.a, op, s_cur.b);
    /* The huge digits as they are when they fit (level 1 and the times
     * tables); a wider question is shrunk to the content width, drawn once. */
    lv_point_t size;
    lv_text_get_size(&size, buf, &w_font_136, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_label_set_text(s_q, buf);
    lv_obj_update_layout(s_q);
    lv_obj_set_style_transform_pivot_x(s_q, size.x / 2, 0);
    lv_obj_set_style_transform_pivot_y(s_q, size.y / 2, 0);
    lv_obj_set_style_transform_scale(s_q, size.x <= W_CW ? 256 : (256 * W_CW) / size.x, 0);
    lv_obj_align(s_q, LV_ALIGN_TOP_MID, 0, 122);
    for (int i = 0; i < 3; i++) {
        snprintf(buf, sizeof(buf), "%d", s_cur.options[i]);
        lv_label_set_text(s_lbl[i], buf);
        /* Three digits fit a button as they are; four are shrunk to it. */
        const int room = (W_CW - 2 * 12) / 3 - 14;
        lv_text_get_size(&size, buf, &w_font_52, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_update_layout(s_lbl[i]);
        lv_obj_set_style_transform_pivot_x(s_lbl[i], size.x / 2, 0);
        lv_obj_set_style_transform_pivot_y(s_lbl[i], size.y / 2, 0);
        lv_obj_set_style_transform_scale(s_lbl[i], size.x <= room ? 256 : (256 * room) / size.x, 0);
        lv_obj_center(s_lbl[i]);
        lv_obj_set_style_bg_color(s_btn[i], lv_color_hex(W_CARD), 0);
        lv_obj_set_style_text_color(s_lbl[i], lv_color_hex(W_WHITE), 0);
    }
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_root = root;
    s_i = 0;
    s_right = 0;
    s_level = w_math_level();
    s_t0 = lv_tick_get();
    s_next = NULL;
    s_count = w_header(root, "Math", "");
    int x0 = (W_W - (W_MATH_QUESTIONS * 10 + (W_MATH_QUESTIONS - 1) * 8)) / 2;
    for (int i = 0; i < W_MATH_QUESTIONS; i++) {
        s_dot[i] = w_card(root, x0 + i * 18, 84, 10, 10, 5);
        lv_obj_set_style_bg_color(s_dot[i], lv_color_hex(W_DIM), 0);
    }
    s_q = w_text(root, &w_font_136, W_WHITE, "");
    lv_obj_t *hint = w_text(root, &w_font_18, W_TEXT2, "Tap the answer");
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 260);
    int bw = (W_CW - 2 * 12) / 3;
    for (int i = 0; i < 3; i++) {
        s_btn[i] = w_card(root, W_MX + i * (bw + 12), 300, bw, 132, 28);
        w_click(s_btn[i], answer, (void *)(intptr_t)i);
        s_lbl[i] = w_text(s_btn[i], &w_font_52, W_WHITE, "");
        lv_obj_center(s_lbl[i]);
    }
    show_question();
}

static void close(void)
{
    if (s_next) {
        lv_timer_delete(s_next);
        s_next = NULL;
    }
}

const w_screen_t w_scr_math = {.name = "math", .open = open, .close = close, .flags = W_SCRF_GAME | W_SCRF_THINK};

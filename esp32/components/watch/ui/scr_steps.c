/* SPDX-License-Identifier: Apache-2.0 */
/* Steps, moving minutes and last night's sleep. The
 * prompt asks for today's numbers only, so the week of bars in the picture is
 * left out. Targets appear after 14 days of logging. */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

#define STEP_TARGET 6000
#define ACTIVE_TARGET 60

static lv_obj_t *s_steps, *s_active, *s_bar;

static void fmt_steps(char *buf, size_t n, unsigned v)
{
    if (v >= 1000)
        snprintf(buf, n, "%u,%03u", v / 1000, v % 1000);
    else
        snprintf(buf, n, "%u", v);
}

static void fill(void)
{
    char buf[32];
    const w_state_t *st = w_state();
    fmt_steps(buf, sizeof(buf), (unsigned)st->steps);
    lv_label_set_text(s_steps, buf);
    snprintf(buf, sizeof(buf), "%d min", st->active_min);
    lv_label_set_text(s_active, buf);
    if (s_bar) {
        int w = (int)((W_CW - 40) * (st->steps > STEP_TARGET ? STEP_TARGET : st->steps) / STEP_TARGET);
        lv_obj_set_width(s_bar, w < 12 ? 12 : w);
    }
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    char buf[48], a[12], b[12];
    const w_state_t *st = w_state();
    bool targets = w_health_targets_on();
    w_ui_header(root, "Today");

    lv_obj_t *c = w_card(root, W_MX, 76, W_CW, targets ? 150 : 124, 26);
    s_steps = w_text(c, &w_font_52, W_BLUE, "0");
    lv_obj_set_pos(s_steps, 20, 18);
    lv_obj_t *l = w_text(c, &w_font_18, W_TEXT2, "steps today");
    lv_obj_set_pos(l, 22, 82);
    lv_obj_t *ic;
    s_bar = NULL;
    if (targets) {
        lv_obj_t *track = w_card(c, 20, 116, W_CW - 40, 12, 6);
        lv_obj_set_style_bg_color(track, lv_color_hex(W_DIM), 0);
        s_bar = w_card(c, 20, 116, 12, 12, 6);
        lv_obj_set_style_bg_color(s_bar, lv_color_hex(W_BLUE), 0);
    }
    int y = targets ? 238 : 212;
    int half = (W_CW - 12) / 2;

    lv_obj_t *sl = w_card(root, W_MX, y, half, 128, 24);
    ic = w_icon(sl, &w_icon_20, W_I_MOON, W_PURPLE);
    lv_obj_set_pos(ic, 18, 16);
    if (st->sleep_end > st->sleep_start && st->sleep_start) {
        unsigned mins = (st->sleep_end - st->sleep_start) / 60;
        snprintf(buf, sizeof(buf), "%u h %u min", mins / 60, mins % 60);
        l = w_text(sl, &w_font_22, W_WHITE, buf);
        lv_obj_set_pos(l, 18, 48);
        w_time_t t0, t1;
        w_time_from_epoch(st->sleep_start, w_clock_off(), &t0);
        w_time_from_epoch(st->sleep_end, w_clock_off(), &t1);
        snprintf(buf, sizeof(buf), "%s to %s", w_fmt_clock_ampm(t0.minute_of_day, a, sizeof(a)),
                 w_fmt_clock_ampm(t1.minute_of_day, b, sizeof(b)));
        l = w_text_box(sl, &w_font_15, W_TEXT2, buf, 18, 80, half - 30, false);
    } else {
        l = w_text(sl, &w_font_22, W_WHITE, "Sleep");
        lv_obj_set_pos(l, 18, 48);
        const w_set_t *set = &w_cfg()->set;
        l = w_text_box(sl, &w_font_15, W_TEXT2,
                       set->qb_start < 0 || set->qb_end < 0 ? "Set bedtime quiet hours in the Sheet"
                                                            : "shows after a night",
                       18, 80, half - 30, false);
    }

    lv_obj_t *ac = w_card(root, W_MX + half + 12, y, half, 128, 24);
    ic = w_icon(ac, &w_icon_20, W_I_ACTIVITY, W_GREEN);
    lv_obj_set_pos(ic, 18, 16);
    s_active = w_text(ac, &w_font_22, W_WHITE, "0 min");
    lv_obj_set_pos(s_active, 18, 48);
    if (targets)
        snprintf(buf, sizeof(buf), "moving, of %d", ACTIVE_TARGET);
    else
        snprintf(buf, sizeof(buf), "moving today");
    l = w_text(ac, &w_font_15, W_TEXT2, buf);
    lv_obj_set_pos(l, 18, 80);

    if (targets) {
        fmt_steps(a, sizeof(a), STEP_TARGET);
        snprintf(buf, sizeof(buf), "Today's goal: %s steps", a);
    } else {
        snprintf(buf, sizeof(buf), "%s and %s get a summary on Sunday", W_PARENT1, W_PARENT2);
    }
    l = w_text(root, &w_font_15, W_TEXT2, buf);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y + 144);
    fill();
}

const w_screen_t w_scr_steps = {.name = "steps", .open = open, .refresh = fill};

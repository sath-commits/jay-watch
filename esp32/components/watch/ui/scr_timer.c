/* SPDX-License-Identifier: Apache-2.0 */
/* The timer. She picks an activity and presses Start;
 * the screen then times out as usual and the watch buzzes when time is up. A
 * button press brings this ring back with the time left.
 *
 * The prompt wins over the PNG here: there is no "Done" button, because an
 * activity counts only when its timer runs out. */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

static lv_obj_t *s_arc, *s_big, *s_sub, *s_note, *s_tab[2], *s_btn_a, *s_btn_b;
static lv_timer_t *s_tick;
static uint16_t s_ids[W_MAX_ACT];
static int s_n, s_sel;

static const w_act_t *chosen(void)
{
    if (w_timer()->active)
        return w_cfg_act(w_timer()->act_id);
    return s_n ? w_cfg_act(s_ids[s_sel]) : NULL;
}

static void fill(void);

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    w_time_t now;
    w_ui_now(&now);
    if (w_timer()->active == 1 && w_timer_left_s() <= 0) {
        w_ui_tick(); /* shows the "done" card */
        return;
    }
    fill();
}

static void set_ticking(bool on)
{
    if (on && !s_tick)
        s_tick = lv_timer_create(tick_cb, 1000, NULL);
    else if (!on && s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
}

static void btn_a(lv_event_t *e)
{
    (void)e;
    const w_timer_t *t = w_timer();
    w_time_t now;
    w_ui_now(&now);
    if (t->active == 0) {
        const w_act_t *a = chosen();
        if (a && w_timer_start(a->id))
            w_ui_buzz(W_BUZZ_TAP);
    } else if (t->active == 1) {
        w_timer_pause();
    } else {
        w_timer_resume();
    }
    w_ui_replace(W_SCR_TIMER, 0);
}

static void btn_b(lv_event_t *e)
{
    (void)e;
    w_timer_cancel();
    w_ui_replace(W_SCR_TIMER, 0);
}

static void tab_tap(lv_event_t *e)
{
    (void)e;
    if (s_n > 1) {
        s_sel = (s_sel + 1) % s_n;
        w_ui_replace(W_SCR_TIMER, s_ids[s_sel]);
    }
}

static void fill(void)
{
    const w_timer_t *t = w_timer();
    const w_act_t *a = chosen();
    char buf[48];
    int total = t->active ? t->total_s : (a ? a->minutes * 60 : 0);
    int left = t->active ? w_timer_left_s() : total;
    if (left < 0)
        left = 0;
    snprintf(buf, sizeof(buf), "%d:%02d", left / 60, left % 60);
    lv_label_set_text(s_big, buf);
    if (t->active == 2)
        snprintf(buf, sizeof(buf), "paused");
    else if (t->active)
        snprintf(buf, sizeof(buf), "left of %d min", total / 60);
    else
        snprintf(buf, sizeof(buf), "%d minutes", total / 60);
    lv_label_set_text(s_sub, buf);
    lv_arc_set_value(s_arc, total > 0 ? (total - left) * 1000 / total : 0);
}

static void open(lv_obj_t *root, int arg)
{
    /* every Timer activity of today, Must do and Practice first, then Track only */
    s_n = 0;
    for (int g = W_GRP_MUST; g <= W_GRP_TRACK; g++) {
        uint16_t ids[W_MAX_ACT];
        int n = w_today_list(g, ids, W_MAX_ACT);
        for (int i = 0; i < n; i++) {
            const w_act_t *a = w_cfg_act(ids[i]);
            if (a && a->kind == W_KIND_TIMER && (a->group == W_GRP_TRACK || !w_today_is_done(a->id)))
                s_ids[s_n++] = a->id;
        }
    }
    s_sel = 0;
    for (int i = 0; i < s_n; i++)
        if (s_ids[i] == (uint16_t)arg)
            s_sel = i;
    const w_timer_t *t = w_timer();
    const w_act_t *a = chosen();

    if (!a) {
        w_ui_header(root, "Timer");
        w_text_box(root, &w_font_18, W_TEXT2, "All of today's timers are done.", W_MX, 210, W_CW, true);
        s_arc = s_big = s_sub = NULL;
        return;
    }

    /* the picker: this activity and the next one */
    lv_obj_t *bar = w_card(root, W_MX, W_MY, W_CW, 52, 26);
    bool two = !t->active && s_n > 1;
    int w = two ? W_CW / 2 : W_CW;
    s_tab[0] = w_pill(bar, 4, 4, w - 8, 44, W_AMBER, W_INK, NULL, NULL, NULL);
    lv_obj_remove_flag(s_tab[0], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *l = w_text(s_tab[0], &w_font_18, W_INK, a->name);
    w_dots(l);
    lv_obj_set_width(l, w - 32);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    if (two) {
        const w_act_t *next = w_cfg_act(s_ids[(s_sel + 1) % s_n]);
        s_tab[1] = w_pill(bar, w + 4, 4, w - 8, 44, W_CARD, W_WHITE, NULL, tab_tap, NULL);
        l = w_text(s_tab[1], &w_font_18, W_WHITE, next ? next->name : "");
        w_dots(l);
        lv_obj_set_width(l, w - 32);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_center(l);
    }

    s_arc = lv_arc_create(root);
    lv_obj_remove_style_all(s_arc);
    lv_obj_set_size(s_arc, 208, 208);
    lv_obj_set_pos(s_arc, (W_W - 208) / 2, 100);
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_range(s_arc, 0, 1000);
    lv_obj_remove_flag(s_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_arc, 16, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(0x1A2029), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(s_arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 16, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(W_AMBER), LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(s_arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_arc, true, LV_PART_INDICATOR);

    s_big = w_text(root, &w_font_52, W_WHITE, "");
    lv_obj_align(s_big, LV_ALIGN_TOP_MID, 0, 164);
    s_sub = w_text(root, &w_font_15, W_TEXT2, "");
    lv_obj_align(s_sub, LV_ALIGN_TOP_MID, 0, 226);

    char buf[64];
    if (a->group == W_GRP_TRACK)
        snprintf(buf, sizeof(buf), "%s today: %d min", a->name, w_state()->read_min);
    else if (t->active)
        snprintf(buf, sizeof(buf), "The watch buzzes when time is up");
    else
        snprintf(buf, sizeof(buf), "You get a peanut when it finishes");
    s_note = w_text(root, &w_font_15, W_TEXT2, buf);
    lv_obj_align(s_note, LV_ALIGN_TOP_MID, 0, 326);

    const int by = 358, bh = 56;
    if (!t->active) {
        s_btn_a = w_pill(root, W_MX, by, W_CW, bh, W_AMBER, W_INK, "Start", btn_a, NULL);
        s_btn_b = NULL;
    } else {
        int half = (W_CW - 12) / 2;
        s_btn_b = w_pill(root, W_MX, by, half, bh, W_CARD, W_WHITE, "Stop", btn_b, NULL);
        if (t->active == 1)
            s_btn_a = w_pill(root, W_MX + half + 12, by, half, bh, W_CARD, W_WHITE, "Pause", btn_a, NULL);
        else
            s_btn_a = w_pill(root, W_MX + half + 12, by, half, bh, W_AMBER, W_INK, "Go on", btn_a, NULL);
    }
    fill();
    set_ticking(t->active == 1);
}

static void close(void)
{
    set_ticking(false);
}

static void refresh(void)
{
    if (s_big)
        fill();
}

/* Dark with this screen kept: the timer itself runs in the model, only the
 * ring's once-a-second redraw stops. */
static void dark(bool on)
{
    if (!s_tick)
        return;
    if (on) {
        lv_timer_pause(s_tick);
    } else {
        lv_timer_resume(s_tick);
        lv_timer_ready(s_tick);
    }
}

const w_screen_t w_scr_timer = {.name = "timer", .open = open, .close = close, .refresh = refresh, .dark = dark};

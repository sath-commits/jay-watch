/* SPDX-License-Identifier: Apache-2.0 */
/* The Today list: Must do first, then Practice. A Tick
 * item is tapped done (and tapped again to take it back, the same day). A
 * Timer item opens the timer, and only a finished timer ticks it. A done
 * row ends in the peanut it earned. */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

#define ROW_H 50
#define ROW_PITCH 58

#define TOAST_MS 2500

static lv_obj_t *s_root, *s_list, *s_count, *s_nuts, *s_nut, *s_toast;
static lv_timer_t *s_toast_t; /* one shot, alive only while the toast is up */

static void build(void);

static void toast_drop(void)
{
    if (s_toast_t)
        lv_timer_delete(s_toast_t);
    if (s_toast)
        lv_obj_delete(s_toast);
    s_toast_t = NULL;
    s_toast = NULL;
}

static void toast_cb(lv_timer_t *t)
{
    (void)t;
    toast_drop();
}

/* "You got a peanut!" over the header for a moment. Still, not animated: two
 * small redraws, one to show it and one to take it away. */
static void toast(const char *txt)
{
    toast_drop();
    s_toast = w_card(s_root, W_MX, 14, W_CW, 52, 26);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(W_AMBER), 0);
    lv_obj_t *l = w_text(s_toast, &w_font_22, W_INK, txt);
    lv_obj_align(l, LV_ALIGN_CENTER, 13, 0);
    lv_obj_t *nut = w_peanut(s_toast, 11, W_INK);
    lv_obj_align_to(nut, l, LV_ALIGN_OUT_LEFT_MID, -9, 0);
    s_toast_t = lv_timer_create(toast_cb, TOAST_MS, NULL);
}

static void row_tap(lv_event_t *e)
{
    uint16_t id = (uint16_t)(uintptr_t)lv_event_get_user_data(e);
    const w_act_t *a = w_cfg_act(id);
    if (!a)
        return;
    if (a->kind == W_KIND_TIMER) {
        if (!w_today_is_done(id))
            w_ui_open(W_SCR_TIMER, id);
        return;
    }
    bool was_done = w_today_is_done(id), was_open = w_today_musts_done();
    bool changed = was_done ? w_today_untick(id) : w_today_tick(id);
    if (changed) {
        w_ui_buzz(W_BUZZ_TAP);
        build();
        if (was_done)
            toast_drop();
        else
            toast(!was_open && w_today_musts_done() ? "+1! Prizes are open!" : "You got a peanut!");
    }
}

static int add_section(const char *title, int y)
{
    lv_obj_t *l = w_text(s_list, &w_font_15, W_TEXT2, title);
    lv_obj_set_pos(l, W_MX + 6, y);
    return y + 24;
}

static int add_rows(int group, int y)
{
    uint16_t ids[W_MAX_ACT];
    int n = w_today_list(group, ids, W_MAX_ACT);
    for (int i = 0; i < n; i++) {
        const w_act_t *a = w_cfg_act(ids[i]);
        if (!a)
            continue;
        bool done = w_today_is_done(a->id);
        lv_obj_t *row = w_card(s_list, W_MX, y, W_CW, ROW_H, 18);
        w_click(row, row_tap, (void *)(uintptr_t)a->id);
        if (done) {
            lv_obj_t *d = w_icon_disc(row, 26, W_GREEN, &w_icon_20, W_I_CHECK, W_INK);
            lv_obj_set_pos(d, 14, 12);
        } else {
            lv_obj_t *ring = w_card(row, 14, 12, 26, 26, 13);
            lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(ring, 3, 0);
            lv_obj_set_style_border_color(ring, lv_color_hex(0x6B7482), 0);
        }
        bool timer = a->kind == W_KIND_TIMER && !done;
        lv_obj_t *name = w_text(row, &w_font_18, done ? W_TEXT2 : W_WHITE, a->name);
        w_dots(name);
        lv_obj_set_width(name, W_CW - 54 - (timer ? 104 : 44));
        lv_obj_set_pos(name, 54, 13);
        if (done)
            lv_obj_set_pos(w_peanut(row, 10, W_AMBER), W_CW - 32, 17);
        if (timer) {
            char buf[16];
            snprintf(buf, sizeof(buf), "%d min", a->minutes);
            lv_obj_t *tag = w_card(row, W_CW - 98, 11, 84, 28, 14);
            lv_obj_set_style_bg_color(tag, lv_color_hex(w_tint(W_AMBER, 16)), 0);
            lv_obj_t *ic = w_icon(tag, &w_icon_20, W_I_PLAY, W_AMBER);
            lv_obj_set_pos(ic, 5, 4); /* never scaled: LVGL draws a scaled label through a layer, slow to scroll */
            lv_obj_t *t = w_text(tag, &w_font_15, W_AMBER, buf);
            lv_obj_align(t, LV_ALIGN_RIGHT_MID, -10, 0);
        }
        y += ROW_PITCH;
    }
    return y;
}

static void build(void)
{
    int scroll = lv_obj_get_scroll_y(s_list);
    lv_obj_clean(s_list);
    char buf[24];
    snprintf(buf, sizeof(buf), "%d of %d", w_today_must_done(), w_today_must_total());
    lv_label_set_text(s_count, buf);
    /* Placed by digits, not measured: lv_obj_align_to lays the whole screen out again. */
    int digits = snprintf(buf, sizeof(buf), "%d", w_peanuts());
    lv_label_set_text(s_nuts, buf);
    lv_obj_set_pos(s_nut, W_W - W_MX - 6 - 88 - digits * 11 - 25, W_MY + 4);

    int y = 4;
    uint16_t ids[W_MAX_ACT];
    if (w_today_list(W_GRP_MUST, ids, W_MAX_ACT) > 0) {
        y = add_section("Must do first", y);
        y = add_rows(W_GRP_MUST, y) + 2;
    }
    if (w_today_list(W_GRP_PRACTICE, ids, W_MAX_ACT) > 0) {
        y = add_section("Earn more peanuts", y);
        y = add_rows(W_GRP_PRACTICE, y) + 2;
    }
    if (w_today_total() == 0) {
        w_text_box(s_list, &w_font_18, W_TEXT2, "Nothing on the list today. Go play!", W_MX, 90, W_CW, true);
        y = 150;
    }
    /* prizes banner */
    bool open = w_today_musts_done();
    uint32_t c = open ? W_GREEN : W_AMBER;
    lv_obj_t *ban = w_card(s_list, W_MX, y, W_CW, 38, 19);
    lv_obj_set_style_bg_color(ban, lv_color_hex(w_tint(c, 16)), 0);
    lv_obj_t *t = w_text(ban, &w_font_15, c, open ? "Prizes are open" : "Prizes open after must-dos");
    lv_obj_align(t, LV_ALIGN_CENTER, 12, 0);
    lv_obj_t *ic = w_icon(ban, &w_icon_20, open ? W_I_CHECK : W_I_LOCK, c);
    lv_obj_align_to(ic, t, LV_ALIGN_OUT_LEFT_MID, -4, 0);
    y += 38;
    lv_obj_t *pad = w_box(s_list, 0, y, 10, W_MY);
    (void)pad;
    lv_obj_scroll_to_y(s_list, scroll, LV_ANIM_OFF);
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_list = w_box(root, 0, 68, W_W, W_H - 68);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    s_root = root;
    s_toast = NULL;
    s_toast_t = NULL;
    s_count = w_header(root, "Today", "");
    s_nuts = w_text(root, &w_font_18, W_AMBER, "");
    lv_obj_align(s_nuts, LV_ALIGN_TOP_RIGHT, -(W_MX + 6 + 88), W_MY + 2);
    s_nut = w_peanut(root, 11, W_AMBER);
    build();
}

static void close(void)
{
    toast_drop();
}

static void dark(bool on)
{
    if (on)
        toast_drop();
}

static void refresh(void)
{
    build();
}

const w_screen_t w_scr_today = {.name = "today", .open = open, .close = close, .refresh = refresh, .dark = dark};

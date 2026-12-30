/* SPDX-License-Identifier: Apache-2.0 */
/* School day: today's timetable from the Sheet
 * with the row in progress marked, and the nearest countdown under it. Also
 * the list of every countdown. */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

#define ROW_H 54
#define MAX_ROWS 16

static const char *const DAY[7] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};

static void to_countdowns(lv_event_t *e)
{
    (void)e;
    w_ui_open(W_SCR_COUNTDOWN, 0);
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    w_time_t now;
    w_ui_now(&now);
    char buf[48];
    char cd_name[W_NAME_LEN];
    int cd_days = 0;
    bool cd = false;
#ifdef W_FEAT_COUNTDOWNS
    cd = w_countdown_next(cd_name, sizeof(cd_name), &cd_days);
#endif
    /* whole rows, so nothing is cut in half until she scrolls */
    int list_h = cd ? 5 * ROW_H : 7 * ROW_H;

    const w_tt_t *rows[MAX_ROWS];
    int now_i = -1;
    int n = w_timetable_today(rows, MAX_ROWS, &now_i);

    lv_obj_t *list = w_box(root, 0, 76, W_W, list_h);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    for (int i = 0; i < n; i++) {
        bool cur = i == now_i;
        lv_obj_t *row = w_card(list, W_MX, i * ROW_H, W_CW, ROW_H - 6, 18);
        lv_obj_set_style_bg_color(row, lv_color_hex(cur ? w_tint(W_BLUE, 30) : W_BLACK), 0);
        lv_obj_t *t = w_text(row, &w_font_18, W_TEXT2, w_fmt_clock(rows[i]->start, buf, sizeof(buf)));
        lv_obj_align(t, LV_ALIGN_LEFT_MID, 12, 0);
        lv_obj_t *name = w_text(row, &w_font_22, W_WHITE, rows[i]->name);
        w_dots(name);
        lv_obj_set_width(name, W_CW - 84 - (cur ? 70 : 12));
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 84, 0);
        if (cur) {
            lv_obj_t *tag = w_tag(row, "Now", W_BLUE, W_INK);
            lv_obj_align(tag, LV_ALIGN_RIGHT_MID, -12, 0);
        }
    }
    if (n == 0) {
        w_text_box(list, &w_font_22, W_WHITE, now.wday >= 5 ? "No school today" : "Nothing on the list today", W_MX,
                   list_h / 2 - 40, W_CW, true);
        w_text_box(list, &w_font_15, W_TEXT2, "The timetable comes from the Sheet.", W_MX, list_h / 2, W_CW, true);
    } else if (now_i > 2) {
        /* keep the row in progress in view, with two before it */
        lv_obj_scroll_to_y(list, (now_i - 2) * ROW_H, LV_ANIM_OFF);
    }

    lv_obj_t *bar = w_card(root, 0, 0, W_W, 72, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    w_header(root, DAY[now.wday], "School");

    if (cd) {
        lv_obj_t *c = w_card(root, W_MX, 380, W_CW, 88, 24);
        w_click(c, to_countdowns, NULL);
        snprintf(buf, sizeof(buf), "%d", cd_days);
        lv_obj_t *d = w_text(c, &w_font_52, W_CORAL, buf);
        lv_obj_align(d, LV_ALIGN_LEFT_MID, 20, 0);
        lv_obj_update_layout(d);
        int x = 20 + lv_obj_get_width(d) + 14;
        lv_obj_t *l = w_text(c, &w_font_15, W_TEXT2, cd_days == 0 ? "it is today!" : cd_days == 1 ? "day until" : "days until");
        lv_obj_set_pos(l, x, 20);
        lv_obj_t *nm = w_text(c, &w_font_22, W_WHITE, cd_name);
        w_dots(nm);
        lv_obj_set_width(nm, W_CW - x - 56);
        lv_obj_set_pos(nm, x, 40);
        lv_obj_t *star = w_icon(c, &w_icon_30, W_I_STAR, W_CORAL);
        lv_obj_align(star, LV_ALIGN_RIGHT_MID, -20, 0);
    }
}

const w_screen_t w_scr_school = {.name = "school", .open = open};

/* ---- every countdown -------------------------------------------------------- */

static void cd_open(lv_obj_t *root, int arg)
{
    (void)arg;
    w_time_t now;
    w_ui_now(&now);
    const w_cfg_t *cfg = w_cfg();
    char buf[16];
    lv_obj_t *list = w_box(root, 0, 76, W_W, W_H - 76);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    int y = 0;
    for (int i = 0; i < cfg->n_cd; i++) {
        int days = w_days_between(now.ymd, cfg->cd[i].ymd);
        if (days < 0)
            continue;
        lv_obj_t *c = w_card(list, W_MX, y, W_CW, 88, 24);
        snprintf(buf, sizeof(buf), "%d", days);
        lv_obj_t *d = w_text(c, &w_font_52, W_CORAL, buf);
        lv_obj_align(d, LV_ALIGN_LEFT_MID, 20, 0);
        lv_obj_update_layout(d);
        int x = 20 + lv_obj_get_width(d) + 14;
        lv_obj_t *l = w_text(c, &w_font_15, W_TEXT2, days == 0 ? "it is today!" : days == 1 ? "day until" : "days until");
        lv_obj_set_pos(l, x, 20);
        lv_obj_t *nm = w_text(c, &w_font_22, W_WHITE, cfg->cd[i].name);
        w_dots(nm);
        lv_obj_set_width(nm, W_CW - x - 20);
        lv_obj_set_pos(nm, x, 40);
        y += 96;
    }
    if (y == 0) {
        w_text_box(list, &w_font_22, W_WHITE, "Nothing to count down to", W_MX, 130, W_CW, true);
        w_text_box(list, &w_font_15, W_TEXT2, "Ask a grown-up to add a day to the Sheet.", W_MX, 170, W_CW, true);
    } else {
        w_box(list, 0, y, 10, W_MY - 8);
    }
    lv_obj_t *bar = w_card(root, 0, 0, W_W, 72, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    w_ui_header(root, "Countdown");
}

const w_screen_t w_scr_countdown = {.name = "countdown", .open = cd_open};

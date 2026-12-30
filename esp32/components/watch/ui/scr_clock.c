/* SPDX-License-Identifier: Apache-2.0 */
/* The clock face, after a hand-drawn design: date and battery,
 * the time, Jay behind the button that says what is next, steps and peanuts.
 * Her drawing had a sky and a bright button. Black costs this panel nothing,
 * so the sky went and the button is dark, and the screen dims while she only
 * looks (w_ui.c). Jay keeps still but for a blink: calm by day, cheering for a
 * while after she earned a peanut, asleep after bedtime. Six colour themes and
 * the wizard: a long press on the time changes theme. */
#include <stdio.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"

static lv_obj_t *s_date, *s_bat_txt, *s_bat_fill, *s_bat_zap, *s_h, *s_colon, *s_m, *s_next, *s_next_icon, *s_next_name,
    *s_steps, *s_peanuts, *s_jay;
static lv_obj_t *s_wiz[3];
static int s_shown_min;
static int s_nuts = -1;     /* peanuts when last looked, to see that she earned one */
static int64_t s_glad_until;

#define GLAD_S 600
#define TIME_X 27
#define BTN_Y 336
#define BTN_H 66
#define NIGHT_TEXT 0xB9BEC8
#define WIZ_DIGITS 0xFFF0CC

static const char *const WDAY[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
static const char *const MONTH[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                      "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

static void layout_time(void)
{
    lv_obj_update_layout(s_h);
    lv_obj_update_layout(s_colon);
    lv_obj_update_layout(s_m);
    int wh = lv_obj_get_width(s_h), wc = lv_obj_get_width(s_colon);
    int x = TIME_X;
    const int y = 69;
    lv_obj_set_pos(s_h, x, y);
    lv_obj_set_pos(s_colon, x + wh, y);
    lv_obj_set_pos(s_m, x + wh + wc, y);
}

static void group_digits(char *out, size_t n, uint32_t v)
{
    if (v >= 1000)
        snprintf(out, n, "%u,%03u", (unsigned)(v / 1000), (unsigned)(v % 1000));
    else
        snprintf(out, n, "%u", (unsigned)v);
}

/* The button's words with the icon before them, together in the middle; a long
 * name gets smaller letters, and dots if even those do not fit. */
static void show_next(const char *txt)
{
    const int gap = 12, icon = 30, most = W_CW - 44 - icon - gap;
    const lv_font_t *f = &w_font_28;
    lv_point_t size;
    lv_text_get_size(&size, txt, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (size.x > most) {
        f = &w_font_22;
        lv_text_get_size(&size, txt, f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    }
    int w = LV_MIN(size.x + 1, most);
    int x = (W_CW - w - icon - gap) / 2;
    lv_obj_set_style_text_font(s_next_name, f, 0);
    lv_obj_set_width(s_next_name, w);
    lv_label_set_text(s_next_name, txt);
    lv_obj_align(s_next_icon, LV_ALIGN_LEFT_MID, x, 0);
    lv_obj_align(s_next_name, LV_ALIGN_LEFT_MID, x + icon + gap, 0);
}

static void refresh(void)
{
    w_time_t now;
    w_ui_now(&now);
    char buf[64];
    uint32_t face = w_ui_face_colour();

    if (now.minute_of_day != s_shown_min) {
        s_shown_min = now.minute_of_day;
        int h12 = now.hour % 12 == 0 ? 12 : now.hour % 12;
        snprintf(buf, sizeof(buf), "%d", h12);
        lv_label_set_text(s_h, buf);
        snprintf(buf, sizeof(buf), "%02d", now.min);
        lv_label_set_text(s_m, buf);
        layout_time();
        snprintf(buf, sizeof(buf), "%s, %d %s", WDAY[now.wday], now.day, MONTH[now.month - 1]);
        lv_label_set_text(s_date, buf);
    }
    /* The wizard face: warm digits, a bolt and sparkles. Still, so they cost
     * nothing after the first frame. */
    const bool wiz = w_state()->face_theme == W_FACE_WIZARD;
    const bool night = w_night_now();
    const uint32_t text = night ? NIGHT_TEXT : W_WHITE;
    const uint32_t digits = wiz ? WIZ_DIGITS : text;
    lv_obj_set_style_text_color(s_h, lv_color_hex(digits), 0);
    lv_obj_set_style_text_color(s_m, lv_color_hex(digits), 0);
    lv_obj_set_style_text_color(s_colon, lv_color_hex(w_state()->face_theme == 0 ? digits : face), 0);
    lv_obj_set_style_text_color(s_steps, lv_color_hex(text), 0);
    lv_obj_set_style_text_color(s_peanuts, lv_color_hex(text), 0);
    lv_obj_set_style_bg_color(s_next, lv_color_hex(w_state()->face_theme == 0 ? 0x122B55 : w_tint(face, 28)), 0);
    lv_obj_set_style_text_color(s_next_icon, lv_color_hex(face), 0);
    for (int i = 0; i < 3; i++) {
        if (wiz)
            lv_obj_remove_flag(s_wiz[i], LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_add_flag(s_wiz[i], LV_OBJ_FLAG_HIDDEN);
    }

    int pct = 0, state = 0;
    if (w_port()->battery)
        w_port()->battery(&pct, NULL, &state);
    snprintf(buf, sizeof(buf), "%d%%", pct);
    lv_label_set_text(s_bat_txt, buf);
    lv_obj_set_width(s_bat_fill, LV_MAX(2, 17 * pct / 100));
    lv_obj_set_style_bg_color(s_bat_fill, lv_color_hex(pct <= 15 && state == W_BAT_USING ? W_CORAL : W_GREEN), 0);
    if (state == W_BAT_USING)
        lv_obj_add_flag(s_bat_zap, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_remove_flag(s_bat_zap, LV_OBJ_FLAG_HIDDEN);

    char name[W_NAME_LEN];
    const char *icon = W_I_CHECK;
    int at;
    if (w_timer()->active) {
        const w_act_t *a = w_cfg_act(w_timer()->act_id);
        icon = W_I_TIMER;
        snprintf(buf, sizeof(buf), "%s, %d min", a ? a->name : "Timer", (w_timer_left_s() + 59) / 60);
    } else if (w_remind_next(name, sizeof(name), &at)) {
        icon = W_I_BELL;
        snprintf(buf, sizeof(buf), "%s at %d:%02d", name, at / 60 % 12 == 0 ? 12 : at / 60 % 12, at % 60);
    } else if (night) {
        icon = W_I_MOON;
        snprintf(buf, sizeof(buf), "Good night");
    } else if (w_today_must_total() > 0 && w_today_musts_done()) {
        snprintf(buf, sizeof(buf), "Must-dos done!");
    } else {
        int left = w_today_must_total() - w_today_must_done(); /* optional jobs never nag */
        if (left > 0) {
            snprintf(buf, sizeof(buf), "%d to do", left);
        } else {
            icon = W_I_STAR;
            snprintf(buf, sizeof(buf), "Free time");
        }
    }
    lv_label_set_text(s_next_icon, icon);
    show_next(buf);

    group_digits(buf, sizeof(buf), w_state()->steps);
    lv_label_set_text(s_steps, buf);
    snprintf(buf, sizeof(buf), "%d", w_peanuts());
    lv_label_set_text(s_peanuts, buf);
    w_jay_hat(s_jay, w_ui_jay_hat());

    /* A peanut more than last time: he is glad with her for a while. One less
     * (a job ticked by mistake, a prize) ends it. */
    const int64_t now_s = w_port()->utc ? w_port()->utc() : 0;
    if (s_nuts >= 0 && w_peanuts() > s_nuts)
        s_glad_until = now_s + GLAD_S;
    else if (w_peanuts() < s_nuts)
        s_glad_until = 0;
    s_nuts = w_peanuts();
    w_jay_mode(s_jay, night ? W_JAY_SLEEP : now_s < s_glad_until ? W_JAY_GLAD : W_JAY_CALM);
}

static void go(lv_event_t *e)
{
    w_ui_open((int)(intptr_t)lv_event_get_user_data(e), 0);
}

#ifdef W_FEAT_FACES
/* The next theme she owns: 0-2 and the wizard always, 3-5 once an egg unlocked them. */
static void next_face(lv_event_t *e)
{
    (void)e;
    static const int8_t NEED[W_FACE_COUNT] = {-1, -1, -1, W_UNLOCK_FACE_GREEN, W_UNLOCK_FACE_PURPLE,
                                              W_UNLOCK_FACE_CORAL, -1};
    w_state_t *s = w_state();
    for (int i = 1; i <= W_FACE_COUNT; i++) {
        int f = (s->face_theme + i) % W_FACE_COUNT;
        if (NEED[f] < 0 || w_unlocked(NEED[f])) {
            s->face_theme = (uint8_t)f;
            break;
        }
    }
    w_state_mark_dirty();
    w_ui_buzz(W_BUZZ_TAP);
    refresh();
}
#endif

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_shown_min = -1;
    /* Jay first: the digits lie over his crest, the button over his feet. His
     * box ends behind the button, so his tail does not show below it. */
    lv_obj_t *nook = w_box(root, 120, 120, W_W - 120, BTN_Y + 6 - 120);
    s_jay = w_jay_create(nook, 143);
    w_jay_on_black(s_jay);
    lv_obj_set_pos(s_jay, 20, 8);
    lv_obj_add_flag(s_jay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_jay, go, LV_EVENT_CLICKED, (void *)(intptr_t)W_SCR_JAY);

    s_date = w_text(root, &w_font_18, W_TEXT2, "");
    lv_obj_set_pos(s_date, W_MX + 4, W_MY + 6);

    /* battery: percent, then a little cell */
    lv_obj_t *cell = w_box(root, W_W - W_MX - 4 - 25, W_MY + 10, 25, 13);
    lv_obj_t *shell = w_card(cell, 0, 0, 22, 13, 4);
    lv_obj_set_style_bg_opa(shell, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(shell, 2, 0);
    lv_obj_set_style_border_color(shell, lv_color_hex(W_TEXT2), 0);
    lv_obj_t *nub = w_card(cell, 23, 4, 2, 5, 1);
    lv_obj_set_style_bg_color(nub, lv_color_hex(W_TEXT2), 0);
    s_bat_fill = w_card(cell, 3, 3, 16, 7, 2);
    s_bat_txt = w_text(root, &w_font_18, W_TEXT2, "");
    lv_obj_align_to(s_bat_txt, cell, LV_ALIGN_OUT_LEFT_MID, -6, -1);
    lv_obj_set_style_text_align(s_bat_txt, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_width(s_bat_txt, 60);
    lv_obj_align_to(s_bat_txt, cell, LV_ALIGN_OUT_LEFT_MID, -6, -1);
    s_bat_zap = w_icon(root, &w_icon_20, W_I_ZAP, W_AMBER);
    lv_obj_align_to(s_bat_zap, s_bat_txt, LV_ALIGN_OUT_LEFT_MID, 4, 0);

    s_wiz[0] = w_icon(root, &w_icon_30, W_I_ZAP, 0xFFD24D);
    lv_obj_align(s_wiz[0], LV_ALIGN_TOP_MID, 0, W_MY + 2);
    s_wiz[1] = w_icon(root, &w_icon_20, W_I_SPARKLES, 0xFFD24D);
    lv_obj_set_pos(s_wiz[1], 44, 208);
    s_wiz[2] = w_icon(root, &w_icon_20, W_I_SPARKLES, 0xE04A4A);
    lv_obj_set_pos(s_wiz[2], 96, 262);
    s_h = w_text(root, &w_font_136, W_WHITE, "");
    s_colon = w_text(root, &w_font_136, W_WHITE, ":");
    s_m = w_text(root, &w_font_136, W_WHITE, "");
#ifdef W_FEAT_FACES
    lv_obj_t *hit = w_box(root, 0, 72, W_W, 100);
    lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(hit, next_face, LV_EVENT_LONG_PRESSED, NULL);
#endif

    s_next = w_card(root, W_MX, BTN_Y, W_CW, BTN_H, BTN_H / 2);
    w_click(s_next, go, (void *)(intptr_t)W_SCR_TODAY);
    s_next_icon = w_icon(s_next, &w_icon_30, W_I_CHECK, W_BLUE);
    s_next_name = w_text(s_next, &w_font_28, 0xCFE8FF, "");
    w_dots(s_next_name);

    /* steps | peanuts */
    const int fy = 408, fh = 66;
    lv_obj_t *c1 = w_box(root, 40, fy, 175, fh);
    lv_obj_t *c2 = w_box(root, 230, fy, 140, fh);
#ifdef W_FEAT_STEPS
    w_click(c1, go, (void *)(intptr_t)W_SCR_STEPS);
#endif
    w_click(c2, go, (void *)(intptr_t)W_SCR_TICKETS);
    lv_obj_set_pos(w_jay_picture(c1, W_PIC_WALKER, 48), 22, 10);
    lv_obj_t *l = w_text(c1, &w_font_15, W_TEXT2, "Steps");
    lv_obj_set_pos(l, 76, 10);
    s_steps = w_text(c1, &w_font_22, W_WHITE, "");
    lv_obj_set_pos(s_steps, 76, 28);
    lv_obj_t *bar = w_card(root, 221, fy + 12, 2, 44, 1);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x3A404C), 0);
    lv_obj_set_pos(w_jay_picture(c2, W_PIC_NUT, 48), 26, 10);
    s_peanuts = w_text(c2, &w_font_28, W_WHITE, "");
    lv_obj_set_pos(s_peanuts, 86, 16);
    refresh();
}

const w_screen_t w_scr_clock = {.name = "clock", .open = open, .refresh = refresh};

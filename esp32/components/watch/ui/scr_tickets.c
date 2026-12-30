/* SPDX-License-Identifier: Apache-2.0 */
/* Prizes, the Rewards tab of the Sheet. She earns
 * peanuts and spends them here; the word "ticket" is only in the code, the
 * Sheet and the log, because two words for one thing confused her. Locked until
 * today's must-dos are done. Buying asks once, spends the peanuts, shows the
 * ticket to hold up, and tells Dad and Mom at the next sync (which the
 * platform starts at once for a ticket). */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

static lv_obj_t *s_list, *s_count, *s_note;

static const struct {
    const char *icon;
    uint32_t colour;
} LOOK[] = {{W_I_PLAY, 0xE8553D}, {W_I_MOON, 0x12909A}, {W_I_STAR, 0x7C5CE6},
            {W_I_ICECREAM, 0xD9408F}, {W_I_SNAKE, 0x1F9D55}, {W_I_GIFT, 0x2F7BE8}};

static void note(const char *txt, uint32_t colour)
{
    lv_label_set_text(s_note, txt);
    lv_obj_set_style_text_color(s_note, lv_color_hex(colour), 0);
}

static void row_tap(lv_event_t *e)
{
    uint16_t id = (uint16_t)(uintptr_t)lv_event_get_user_data(e);
    const w_rew_t *r = w_cfg_rew(id);
    char buf[64];
    switch (w_ticket_check(id)) {
    case W_TKT_OK:
        w_ui_open(W_SCR_TICKET, id);
        return;
    case W_TKT_LOCKED:
        note("Finish your must-dos first", W_AMBER);
        break;
    case W_TKT_WEEKEND:
        note("That one is for the weekend", W_AMBER);
        break;
    case W_TKT_MAX:
        note("No more of that one this week", W_AMBER);
        break;
    case W_TKT_PEANUTS: {
        int need = r ? r->peanuts - w_peanuts() : 0;
        snprintf(buf, sizeof(buf), need == 1 ? "You need 1 more peanut" : "You need %d more peanuts", need);
        note(buf, W_AMBER);
        break;
    }
    default:
        break;
    }
    w_ui_buzz(W_BUZZ_TAP);
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_list = w_box(root, 0, 68, W_W, W_H - 68);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);

    bool open_now = w_today_musts_done();
    uint32_t c = open_now ? W_GREEN : W_AMBER;
    lv_obj_t *ban = w_card(s_list, W_MX, 4, W_CW, 38, 19);
    lv_obj_set_style_bg_color(ban, lv_color_hex(w_tint(c, 16)), 0);
    lv_obj_t *t = w_text(ban, &w_font_15, c, open_now ? "Open, must-dos are done" : "Closed until must-dos are done");
    lv_obj_align(t, LV_ALIGN_CENTER, 12, 0);
    lv_obj_t *ic = w_icon(ban, &w_icon_20, open_now ? W_I_CHECK : W_I_LOCK, c);
    lv_obj_align_to(ic, t, LV_ALIGN_OUT_LEFT_MID, -6, 0);

    const w_cfg_t *cfg = w_cfg();
    int y = 52;
    for (int i = 0; i < cfg->n_rew; i++) {
        const w_rew_t *r = &cfg->rew[i];
        bool ok = w_ticket_check(r->id) == W_TKT_OK;
        lv_obj_t *row = w_card(s_list, W_MX, y, W_CW, 60, 20);
        w_click(row, row_tap, (void *)(uintptr_t)r->id);
        unsigned look = (unsigned)i % (sizeof(LOOK) / sizeof(LOOK[0]));
        lv_obj_t *d = w_icon_disc(row, 38, ok ? LOOK[look].colour : 0x2A3140, &w_icon_20, LOOK[look].icon,
                                  ok ? W_WHITE : W_TEXT2);
        lv_obj_set_pos(d, 12, 11);
        lv_obj_t *name = w_text(row, &w_font_18, ok ? W_WHITE : W_TEXT2, r->name);
        w_dots(name);
        lv_obj_set_width(name, W_CW - 62 - 76);
        lv_obj_set_pos(name, 62, 18);
        lv_obj_t *price = w_card(row, W_CW - 68, 15, 56, 30, 10);
        lv_obj_set_style_bg_color(price, lv_color_hex(w_tint(W_AMBER, 16)), 0);
        lv_obj_t *nut = w_peanut(price, 8, W_AMBER);
        lv_obj_set_pos(nut, 8, 9);
        char buf[8];
        snprintf(buf, sizeof(buf), "%d", r->peanuts);
        lv_obj_t *p = w_text(price, &w_font_18, W_AMBER, buf);
        lv_obj_align(p, LV_ALIGN_RIGHT_MID, -9, 0);
        y += 68;
    }
    if (cfg->n_rew == 0) {
        w_text_box(s_list, &w_font_18, W_TEXT2, "No prizes in the Sheet yet.", W_MX, 110, W_CW, true);
        y = 170;
    }
    s_note = w_text(s_list, &w_font_15, W_TEXT2, "Every job you finish earns a peanut");
    lv_obj_set_width(s_note, W_CW);
    lv_obj_set_style_text_align(s_note, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_note, W_MX, y + 4);
    lv_obj_t *pad = w_box(s_list, 0, y + 28, 10, W_MY);
    (void)pad;

    /* header on top of the list */
    lv_obj_t *bar = w_card(root, 0, 0, W_W, 68, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    w_header(root, "Prizes", NULL);
    s_count = w_text(root, &w_font_18, W_WHITE, "");
    char buf[12];
    snprintf(buf, sizeof(buf), "%d", w_peanuts());
    lv_label_set_text(s_count, buf);
    lv_obj_align(s_count, LV_ALIGN_TOP_RIGHT, -(W_MX + 6), W_MY + 6);
    lv_obj_update_layout(s_count);
    lv_obj_t *nut = w_peanut(root, 11, W_AMBER);
    lv_obj_align_to(nut, s_count, LV_ALIGN_OUT_LEFT_MID, -8, 0);
}

const w_screen_t w_scr_tickets = {.name = "tickets", .open = open};

/* ---- one ticket: ask, then show ------------------------------------------- */

static uint16_t s_id;
static bool s_bought;

static void buy(lv_event_t *e)
{
    (void)e;
    if (w_ticket_buy(s_id) == W_TKT_OK) {
        s_bought = true;
        w_ui_buzz(W_BUZZ_DONE);
        w_ui_sound(W_SND_DONE);
    }
    w_ui_replace(W_SCR_TICKET, s_bought ? (int)s_id | 0x10000 : (int)s_id);
}

static void leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

static void notch(lv_obj_t *card, int x)
{
    lv_obj_t *n = w_card(card, x, 96, 28, 28, 14);
    lv_obj_set_style_bg_color(n, lv_color_black(), 0);
}

static void ticket_open(lv_obj_t *root, int arg)
{
    s_id = (uint16_t)(arg & 0xFFFF);
    s_bought = (arg & 0x10000) != 0;
    const w_rew_t *r = w_cfg_rew(s_id);
    if (!r) {
        w_ui_back();
        return;
    }
    char buf[64];
    w_header(root, s_bought ? "Your prize" : "Get this prize?", NULL);

    /* the ticket: an amber card with a notch each side */
    lv_obj_t *card = w_card(root, W_MX, 84, W_CW, 220, 26);
    lv_obj_set_style_bg_color(card, lv_color_hex(W_AMBER), 0);
    lv_obj_set_style_clip_corner(card, true, 0);
    notch(card, -14);
    notch(card, W_CW - 14);
    lv_obj_t *who = w_text(card, &w_font_15, W_INK, s_bought ? "Prize for " W_CHILD_NAME : "Prize");
    lv_obj_align(who, LV_ALIGN_TOP_MID, 0, 22);
    lv_obj_t *name = w_text_box(card, &w_font_28, W_INK, r->name, 24, 50, W_CW - 48, true);
    lv_obj_set_style_text_line_space(name, -2, 0);
    w_time_t now;
    w_ui_now(&now);
    static const char *const WD[7] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
    if (s_bought) {
        char t[12];
        snprintf(buf, sizeof(buf), "%s, %s", WD[now.wday], w_fmt_clock_ampm(now.minute_of_day, t, sizeof(t)));
    } else {
        snprintf(buf, sizeof(buf), r->peanuts == 1 ? "costs 1 peanut" : "costs %d peanuts", r->peanuts);
    }
    lv_obj_t *when = w_text(card, &w_font_18, W_INK, buf);
    lv_obj_align(when, LV_ALIGN_BOTTOM_MID, 0, -24);

    if (s_bought) {
        w_text_box(root, &w_font_15, W_TEXT2, "Show this to " W_PARENT1 " or " W_PARENT2 ". They get a message too.", W_MX, 318, W_CW,
                   true);
        w_pill(root, W_MX, 384, W_CW, 56, W_CARD, W_WHITE, "Done", leave, NULL);
    } else {
        snprintf(buf, sizeof(buf), "You have %d. You will have %d left.", w_peanuts(), w_peanuts() - r->peanuts);
        w_text_box(root, &w_font_15, W_TEXT2, buf, W_MX, 318, W_CW, true);
        int half = (W_CW - 12) / 2;
        w_pill(root, W_MX, 384, half, 56, W_CARD, W_WHITE, "Not now", leave, NULL);
        w_pill(root, W_MX + half + 12, 384, half, 56, W_AMBER, W_INK, "Get it", buy, NULL);
    }
}

const w_screen_t w_scr_ticket = {.name = "ticket", .open = ticket_open};

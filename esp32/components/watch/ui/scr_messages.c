/* SPDX-License-Identifier: Apache-2.0 */
/* Voice messages. Two fixed people. Hold a picture,
 * talk, let go: the message is saved on the watch and goes out over Wi-Fi.
 * Messages for her arrive at a sync, and opening this screen starts one.
 *
 * With arg 1 it is the pull-down from the clock: the same screen with smaller
 * pictures, the date for a title and the next class above the messages. */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

#define MAX_SECS 60
#define SHOWN 5

static const char *const WHO[2] = {W_PARENT1, W_PARENT2};
static const uint32_t WHO_COLOUR[2] = {W_BLUE2, 0xD9408F};

static lv_obj_t *s_card[2], *s_sub[2], *s_list, *s_foot;
static lv_timer_t *s_tick;
static int s_rec = -1; /* who is being recorded for, -1 none */
static uint32_t s_t0;
static w_vm_t s_vm[SHOWN];
static int s_n;
static bool s_panel;

static void fill_list(void);

#ifdef W_FEAT_TIMETABLE
static void to_school(lv_event_t *e)
{
    (void)e;
    w_ui_open(W_SCR_SCHOOL, 0);
}

/* The class in progress, or the next one today. Returns the height used. */
static int class_card(lv_obj_t *list, int y)
{
    const w_tt_t *rows[16];
    int now_i = -1, next_i = -1;
    int n = w_timetable_today(rows, 16, &now_i);
    w_time_t now;
    w_ui_now(&now);
    for (int i = 0; i < n; i++) {
        if (rows[i]->start > now.minute_of_day) {
            next_i = i;
            break;
        }
    }
    char top[64], main[W_NAME_LEN + 16], t[12];
    if (now_i >= 0) {
        if (next_i >= 0)
            snprintf(top, sizeof(top), "Now, then %s at %s", rows[next_i]->name,
                     w_fmt_clock(rows[next_i]->start, t, sizeof(t)));
        else
            snprintf(top, sizeof(top), "Now");
        snprintf(main, sizeof(main), "%s", rows[now_i]->name);
    } else if (next_i >= 0) {
        snprintf(top, sizeof(top), "Next class");
        snprintf(main, sizeof(main), "%s at %s", rows[next_i]->name, w_fmt_clock(rows[next_i]->start, t, sizeof(t)));
    } else {
        snprintf(top, sizeof(top), "School");
        snprintf(main, sizeof(main), "%s", n > 0 ? "Done for today" : "No classes today");
    }
    lv_obj_t *c = w_card(list, W_MX, y, W_CW, 72, 22);
    w_click(c, to_school, NULL);
    lv_obj_t *d = w_icon_disc(c, 48, w_tint(W_BLUE, 26), &w_icon_20, W_I_CALENDAR, W_BLUE);
    lv_obj_set_pos(d, 14, 12);
    lv_obj_t *l = w_text(c, &w_font_15, W_TEXT2, top);
    w_dots(l);
    lv_obj_set_width(l, W_CW - 76 - 14);
    lv_obj_set_pos(l, 76, 12);
    l = w_text(c, &w_font_18, W_WHITE, main);
    w_dots(l);
    lv_obj_set_width(l, W_CW - 76 - 14);
    lv_obj_set_pos(l, 76, 34);
    return 80;
}
#endif

static void rec_stop(int action)
{
    if (s_rec < 0)
        return;
    int to = s_rec;
    s_rec = -1;
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    bool ok = w_port() && w_port()->vm_record && w_port()->vm_record(to, action);
    lv_obj_set_style_bg_color(s_card[to], lv_color_hex(W_CARD), 0);
    if (action == 0 && ok) {
        lv_label_set_text(s_sub[to], "Sent!");
        w_ui_buzz(W_BUZZ_DONE);
    } else {
        lv_label_set_text(s_sub[to], action == 0 ? "Try again" : "Hold to talk");
    }
}

static void rec_tick(lv_timer_t *t)
{
    (void)t;
    if (s_rec < 0)
        return;
    int secs = (int)(lv_tick_elaps(s_t0) / 1000);
    if (secs >= MAX_SECS) {
        rec_stop(0);
        return;
    }
    lv_label_set_text_fmt(s_sub[s_rec], "Talking, %d s", secs);
}

static void person(lv_event_t *e)
{
    int who = (int)(intptr_t)lv_event_get_user_data(e);
    switch (lv_event_get_code(e)) {
    case LV_EVENT_LONG_PRESSED:
        if (s_rec >= 0 || !w_port() || !w_port()->vm_record || !w_port()->vm_record(who, 1))
            break;
        s_rec = who;
        s_t0 = lv_tick_get();
        w_ui_buzz(W_BUZZ_TAP);
        lv_obj_set_style_bg_color(s_card[who], lv_color_hex(w_tint(WHO_COLOUR[who], 38)), 0);
        lv_label_set_text(s_sub[who], "Talk now");
        s_tick = lv_timer_create(rec_tick, 1000, NULL);
        break;
    case LV_EVENT_RELEASED:
        if (s_rec == who)
            rec_stop(lv_tick_elaps(s_t0) < 600 ? -1 : 0); /* nothing worth sending in half a second */
        break;
    case LV_EVENT_PRESS_LOST:
        if (s_rec == who)
            rec_stop(-1);
        break;
    case LV_EVENT_SHORT_CLICKED:
        lv_label_set_text(s_sub[who], "Hold, then talk");
        break;
    default:
        break;
    }
}

static void play(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < s_n && w_port() && w_port()->vm_play && w_port()->vm_play(s_vm[i].id)) {
        w_log("msg", (int32_t)s_vm[i].id, 1, 0); /* docs/protocol.md: an incoming message was heard */
        fill_list();
    }
}

static const char *foot_text(void)
{
    int st = w_port() && w_port()->sync_state ? w_port()->sync_state() : W_SYNC_IDLE;
    if (st == W_SYNC_BUSY)
        return "Looking for new messages...";
    if (st == W_SYNC_FAIL)
        return "No Wi-Fi here. Messages go when you are home";
    return "New messages arrive every 60 minutes";
}

static void fill_list(void)
{
    char buf[48], t[12];
    lv_obj_clean(s_list);
    s_n = w_port() && w_port()->vm_list ? w_port()->vm_list(s_vm, SHOWN) : 0;
    int y = 0;
#ifdef W_FEAT_TIMETABLE
    if (s_panel)
        y += class_card(s_list, y);
#endif
    if (s_n > 0) {
        lv_obj_t *h = w_text(s_list, &w_font_15, W_TEXT2, "For you");
        lv_obj_set_pos(h, W_MX + 6, y);
        y += 26;
    }
    for (int i = 0; i < s_n; i++) {
        const w_vm_t *m = &s_vm[i];
        lv_obj_t *row = w_card(s_list, W_MX, y, W_CW, 72, 22);
        w_click(row, play, (void *)(intptr_t)i);
        lv_obj_t *d = w_icon_disc(row, 48, m->unheard ? W_GREEN : W_CARD2, &w_icon_20, W_I_PLAY,
                                  m->unheard ? W_INK : W_WHITE);
        lv_obj_set_pos(d, 14, 12);
        lv_obj_t *nm = w_text(row, &w_font_18, W_WHITE, WHO[m->from & 1]);
        lv_obj_set_pos(nm, 76, 12);
        w_time_t tm;
        w_time_from_epoch(m->t, w_clock_off(), &tm);
        snprintf(buf, sizeof(buf), "%s, %d seconds", w_fmt_clock_ampm(tm.minute_of_day, t, sizeof(t)), m->secs);
        lv_obj_t *s = w_text(row, &w_font_15, W_TEXT2, buf);
        lv_obj_set_pos(s, 76, 38);
        if (m->unheard) {
            lv_obj_t *tag = w_tag(row, "New", w_tint(W_PINK, 22), W_PINK);
            lv_obj_align(tag, LV_ALIGN_RIGHT_MID, -14, 0);
        }
        y += 80;
    }
    s_foot = w_text_box(s_list, &w_font_15, W_TEXT2, foot_text(), W_MX, y + 6, W_CW, true);
    w_box(s_list, 0, y + 50, 10, W_MY - 10);
}

static void refresh(void)
{
    if (s_rec < 0)
        fill_list();
}

static void open(lv_obj_t *root, int arg)
{
    s_rec = -1;
    s_tick = NULL;
    s_panel = arg == 1;
    if (s_panel) {
        static const char *const WDAY[7] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
        static const char *const MONTH[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                              "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
        w_time_t now;
        w_ui_now(&now);
        char title[24];
        snprintf(title, sizeof(title), "%s %d %s", WDAY[now.wday], now.day, MONTH[now.month - 1]);
        w_ui_header(root, title);
    } else {
        w_ui_header(root, "Messages");
    }
    /* the pull-down keeps the two people, smaller, to leave room under them */
    const int card_h = s_panel ? 126 : 176, disc = s_panel ? 60 : 88;
    int half = (W_CW - 12) / 2;
    for (int i = 0; i < 2; i++) {
        lv_obj_t *c = w_card(root, W_MX + i * (half + 12), 76, half, card_h, 26);
        s_card[i] = c;
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, person, LV_EVENT_ALL, (void *)(intptr_t)i);
        lv_obj_t *d = w_icon_disc(c, disc, WHO_COLOUR[i], s_panel ? &w_icon_30 : &w_icon_56, W_I_USER, W_WHITE);
        lv_obj_align(d, LV_ALIGN_TOP_MID, 0, s_panel ? 10 : 18);
        lv_obj_t *n = w_text(c, s_panel ? &w_font_18 : &w_font_22, W_WHITE, WHO[i]);
        lv_obj_align(n, LV_ALIGN_TOP_MID, 0, s_panel ? 74 : 114);
        s_sub[i] = w_text(c, &w_font_15, W_TEXT2, "Hold to talk");
        lv_obj_align(s_sub[i], LV_ALIGN_TOP_MID, 0, s_panel ? 98 : 142);
    }
    const int list_y = s_panel ? 76 + card_h + 10 : 264;
    s_list = w_box(root, 0, list_y, W_W, W_H - list_y);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    /* Opening Messages is one of the things that brings the radio up. The
     * pull-down is not: it is a glance, and she may glance often. */
    if (!s_panel && w_port() && w_port()->sync_now)
        w_port()->sync_now();
    fill_list();
}

static void close(void)
{
    rec_stop(-1);
}

static bool busy(void)
{
    return s_rec >= 0;
}

const w_screen_t w_scr_messages = {.name = "messages", .open = open, .close = close, .refresh = refresh, .busy = busy};

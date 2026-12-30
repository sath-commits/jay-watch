/* SPDX-License-Identifier: Apache-2.0 */
/* Full-screen cards: a reminder or alarm, a timer
 * that finished, a voice message, a hatched egg, a treasure. A card is not a
 * place to come back to: leaving it returns to wherever she was. */
#include <stdio.h>
#include <string.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_shape.h"
#include "w_theme.h"

extern const char *w_treasure_name(int i);
extern uint32_t w_treasure_colour(int i);
extern const char *w_treasure_icon(int i);

#define STAY_MS 30000      /* a reminder card keeps the screen on this long */
#define ALARM_EVERY_MS 3000

static int s_kind, s_detail;
static bool s_answered, s_alarm;
static uint32_t s_t0;
static lv_timer_t *s_ring;

/* ---- shared pieces ----------------------------------------------------------- */

/* The round badge at the top, with "sound" arcs on both sides when ringing. */
static lv_obj_t *badge(lv_obj_t *root, uint32_t colour, const char *glyph, bool arcs)
{
    lv_obj_t *d = w_icon_disc(root, 108, colour, &w_icon_56, glyph, W_INK);
    lv_obj_set_pos(d, (W_W - 108) / 2, 56);
    if (arcs) {
        static const int16_t R[2] = {68, 86};
        for (int i = 0; i < 2; i++) {
            for (int side = 0; side < 2; side++) {
                lv_obj_t *a = lv_arc_create(root);
                lv_obj_remove_style_all(a);
                lv_obj_remove_flag(a, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_set_size(a, R[i] * 2, R[i] * 2);
                lv_obj_set_pos(a, W_W / 2 - R[i], 110 - R[i]);
                lv_arc_set_bg_angles(a, side ? 150 : 330, side ? 210 : 30);
                lv_obj_set_style_arc_width(a, 5, 0);
                lv_obj_set_style_arc_rounded(a, true, 0);
                lv_obj_set_style_arc_color(a, lv_color_hex(colour), 0);
                lv_obj_set_style_arc_opa(a, i ? LV_OPA_60 : LV_OPA_COVER, 0);
                lv_arc_set_value(a, 0);
                lv_obj_set_style_arc_opa(a, LV_OPA_TRANSP, LV_PART_INDICATOR);
            }
        }
    }
    return d;
}

static void title(lv_obj_t *root, const char *txt, const char *sub)
{
    lv_obj_t *t = w_text_box(root, &w_font_28, W_WHITE, txt, W_MX, 184, W_CW, true);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(t, 36);
    if (sub && sub[0]) {
        lv_obj_t *s = w_text_box(root, &w_font_18, W_TEXT2, sub, W_MX, 228, W_CW, true);
        (void)s;
    }
}

static void jay_line(lv_obj_t *root, const char *txt)
{
    lv_obj_t *l = w_text(root, &w_font_15, W_WHITE, txt);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 22, 284);
    lv_obj_update_layout(l);
    lv_obj_t *jay = w_jay_create(root, 22);
    lv_obj_set_pos(jay, lv_obj_get_x(l) - 50, 262);
    w_jay_mode(jay, W_JAY_STILL);
}

static void leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

/* ---- reminder and alarms ------------------------------------------------------ */

static void ring_once(void)
{
    const w_reminder_t *r = w_remind_current();
    if (!r)
        return;
    w_ui_buzz(s_alarm ? W_BUZZ_ALARM : W_BUZZ_REMIND);
    if (r->sound) {
        if (s_alarm && w_port() && w_port()->sound)
            w_port()->sound(W_SND_ALARM); /* the wake-up alarm sounds even in quiet mode */
        else
            w_ui_sound(W_SND_REMIND);
    }
}

static void ring_cb(lv_timer_t *t)
{
    (void)t;
    if (s_answered || !w_remind_current() || lv_tick_elaps(s_t0) >= STAY_MS) {
        lv_timer_pause(s_ring);
        return;
    }
    ring_once();
}

static void rem_start(lv_event_t *e)
{
    (void)e;
    const w_reminder_t *r = w_remind_current();
    bool timer = r && r->is_timer;
    s_answered = true;
    w_ui_sound(W_SND_STOP);
    w_remind_answer(1);
    if (timer)
        w_ui_replace(W_SCR_TIMER, 0);
    else if (r && r->act_id >= 0)
        w_ui_replace(W_SCR_TODAY, 0);
    else
        w_ui_back();
}

static void rem_later(lv_event_t *e)
{
    (void)e;
    s_answered = true;
    w_ui_sound(W_SND_STOP);
    w_remind_answer(2);
    w_ui_back();
}

static void reminder(lv_obj_t *root)
{
    const w_reminder_t *r = w_remind_current();
    if (!r) {
        s_answered = true;
        w_ui_back();
        return;
    }
    bool wake = r->act_id == -1, bed = r->act_id == -2;
    s_alarm = wake;
    badge(root, bed ? W_PURPLE : W_AMBER, wake ? W_I_SUN : bed ? W_I_MOON : r->is_timer ? W_I_MUSIC : W_I_BELL, true);
    title(root, r->title, r->detail);
    if (r->earns_peanut)
        jay_line(root, "You get a peanut when you finish");
    else if (wake)
        jay_line(root, "Jay is awake too!");
    else if (bed)
        jay_line(root, "Jay is going to sleep too");
    const char *go = wake ? "I am up!" : bed ? "Good night" : "Start";
    if (r->second) {
        /* the second and last buzz: one button, no more snoozing */
        w_pill(root, W_MX, 366, W_CW, 60, bed ? W_PURPLE : W_AMBER, W_INK, go, rem_start, NULL);
    } else {
        w_pill(root, W_MX, 332, W_CW, 60, bed ? W_PURPLE : W_AMBER, W_INK, go, rem_start, NULL);
        w_pill(root, W_MX, 402, W_CW, 52, W_CARD, W_WHITE, "In 10 minutes", rem_later, NULL);
    }
    ring_once();
    /* the wake-up alarm keeps going until she answers or the card gives up */
    if (wake)
        s_ring = lv_timer_create(ring_cb, ALARM_EVERY_MS, NULL);
}

/* ---- timer finished ------------------------------------------------------------ */

static void to_jay(lv_event_t *e)
{
    (void)e;
    w_ui_replace(W_SCR_JAY, 0);
}

static void timer_done(lv_obj_t *root)
{
    char buf[64], sub[64];
    const w_act_t *a = w_cfg_act((uint16_t)s_detail);
    bool track = a && a->group == W_GRP_TRACK;
    badge(root, W_GREEN, W_I_CHECK, false);
    snprintf(buf, sizeof(buf), "%s is done!", a ? a->name : "Time");
    if (track)
        snprintf(sub, sizeof(sub), "%d minutes today", w_state()->read_min);
    else
        snprintf(sub, sizeof(sub), "You earned a peanut");
    title(root, buf, sub);
    if (!track) {
        snprintf(buf, sizeof(buf), "You have %d now", w_peanuts());
        jay_line(root, buf);
        int half = (W_CW - 12) / 2;
        w_pill(root, W_MX, 366, half, 60, W_CARD, W_WHITE, "OK", leave, NULL);
        w_pill(root, W_MX + half + 12, 366, half, 60, W_AMBER, W_INK, "Feed Jay", to_jay, NULL);
    } else {
        w_pill(root, W_MX, 366, W_CW, 60, W_GREEN, W_INK, "OK", leave, NULL);
    }
    w_ui_buzz(W_BUZZ_DONE);
    w_ui_sound(W_SND_DONE);
}

/* ---- a voice message came in ---------------------------------------------------- */

static void listen(lv_event_t *e)
{
    (void)e;
    w_vm_t vm[5];
    int n = w_port() && w_port()->vm_list ? w_port()->vm_list(vm, 5) : 0;
    /* the oldest one from this person that she has not heard */
    for (int i = n - 1; i >= 0; i--) {
        if (vm[i].unheard && vm[i].from == s_detail) {
            if (w_port()->vm_play && w_port()->vm_play(vm[i].id))
                w_log("msg", (int32_t)vm[i].id, 1, 0); /* docs/protocol.md: an incoming message was heard */
            break;
        }
    }
    w_ui_replace(W_SCR_MESSAGES, 0);
}

static void message(lv_obj_t *root)
{
    static const char *const WHO[2] = {W_PARENT1, W_PARENT2};
    char buf[48];
    int who = s_detail & 1;
    lv_obj_t *d = badge(root, who ? 0xD9408F : W_BLUE2, W_I_USER, true);
    lv_obj_set_style_text_color(lv_obj_get_child(d, 0), lv_color_white(), 0);
    snprintf(buf, sizeof(buf), "%s sent a message", WHO[who]);
    title(root, buf, "A voice message for you");
    w_pill(root, W_MX, 332, W_CW, 60, W_GREEN, W_INK, "Listen", listen, NULL);
    w_pill(root, W_MX, 402, W_CW, 52, W_CARD, W_WHITE, "Later", leave, NULL);
    w_ui_buzz(W_BUZZ_MESSAGE);
}

/* ---- the egg hatched -------------------------------------------------------------- */

static void try_it(lv_event_t *e)
{
    (void)e;
    w_state_t *s = w_state();
    int u = s_detail;
    int kind = u % 4; /* hat, snake colour, face colour, trick: the order of W_UNLOCK_* */
    int nth = u / 4;
    if (kind == 0) {
        s->hat = (uint8_t)(nth + 1);
        w_state_mark_dirty();
        w_ui_replace(W_SCR_JAY, 0);
    } else if (kind == 1) {
        s->snake_colour = (uint8_t)(nth + 1);
        w_state_mark_dirty();
        w_ui_replace(w_ui_has(W_SCR_SNAKE) ? W_SCR_SNAKE : W_SCR_CLOCK, 0);
    } else if (kind == 2) {
        s->face_theme = (uint8_t)(nth + 3);
        w_state_mark_dirty();
        w_ui_home();
    } else {
        w_ui_replace(W_SCR_JAY, 2 + nth); /* Jay shows the new trick */
    }
}

static void hatch(lv_obj_t *root)
{
    char buf[64];
    int u = s_detail;
    int kind = u % 4, nth = u / 4;
    lv_obj_t *jay = w_jay_create(root, 84);
    lv_obj_set_pos(jay, 205 - (235 * 168) / 500, 40);
    w_jay_hat(jay, kind == 0 ? nth + 1 : w_state()->hat);
    w_jay_mode(jay, W_JAY_IDLE);
    static const uint8_t TRICK[3] = {W_JAY_FLIP, W_JAY_SPIN, W_JAY_WAVE};
    w_jay_trick(jay, kind == 3 ? TRICK[nth % 3] : W_JAY_DANCE);
    lv_obj_t *t = w_text(root, &w_font_28, W_WHITE, "The egg hatched!");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 232);
    const w_treat_t *treat = w_quest_treat();
    if (treat)
        snprintf(buf, sizeof(buf), "%s", treat->name);
    else
        snprintf(buf, sizeof(buf), "New: %s", w_unlock_name(u));
    lv_obj_t *s = w_text_box(root, &w_font_22, W_AMBER, buf, W_MX, 270, W_CW, true);
    lv_label_set_long_mode(s, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s, 28);
    static const char *const WHAT[4] = {"A hat for Jay", "A new colour for Snake", "A new colour for the clock",
                                        "A new trick for Jay"};
    if (treat) {
        w_text_box(root, &w_font_15, W_WHITE, treat->snake_min ? "Yours to play today" : "Show " W_PARENT1 " or " W_PARENT2 "!", W_MX, 304,
                   W_CW, true);
        snprintf(buf, sizeof(buf), "Also new: %s", w_unlock_name(u));
    }
    w_text_box(root, &w_font_15, W_TEXT2, treat ? buf : WHAT[kind], W_MX, treat ? 330 : 308, W_CW, true);
    int half = (W_CW - 12) / 2;
    w_pill(root, W_MX, 366, half, 60, W_CARD, W_WHITE, "Later", leave, NULL);
    w_pill(root, W_MX + half + 12, 366, half, 60, W_AMBER, W_INK, "Try it", try_it, NULL);
}

/* ---- Jay brought a treasure --------------------------------------------------------- */

static void to_nest(lv_event_t *e)
{
    (void)e;
    w_ui_replace(w_ui_has(W_SCR_NEST) ? W_SCR_NEST : W_SCR_JAY, 0);
}

static void treasure(lv_obj_t *root)
{
    char buf[64];
    uint32_t c = w_treasure_colour(s_detail);
    lv_obj_t *halo = w_card(root, (W_W - 148) / 2, 36, 148, 148, 74);
    lv_obj_set_style_bg_color(halo, lv_color_hex(w_tint(c, 22)), 0);
    lv_obj_t *d = w_icon_disc(root, 108, W_CARD, &w_icon_56, w_treasure_icon(s_detail), c);
    lv_obj_set_pos(d, (W_W - 108) / 2, 56);
    lv_obj_t *t = w_text(root, &w_font_22, W_TEXT2, "Jay found");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 200);
    lv_obj_t *n = w_text_box(root, &w_font_28, W_WHITE, w_treasure_name(s_detail), W_MX, 228, W_CW, true);
    (void)n;
    int have = w_nest_count();
    if (have == 0) /* the 12th finished the album and a new one started */
        snprintf(buf, sizeof(buf), "The album is full! A new one starts");
    else
        snprintf(buf, sizeof(buf), "%d of %d in the nest", have, W_TREASURES);
    lv_obj_t *s = w_text(root, &w_font_15, W_TEXT2, buf);
    lv_obj_align(s, LV_ALIGN_TOP_MID, 0, 284);
    int half = (W_CW - 12) / 2;
    w_pill(root, W_MX, 366, half, 60, W_CARD, W_WHITE, "OK", leave, NULL);
    w_pill(root, W_MX + half + 12, 366, half, 60, W_AMBER, W_INK, "The nest", to_nest, NULL);
    w_ui_buzz(W_BUZZ_DONE);
    w_ui_sound(W_SND_TREASURE);
}

/* ---- peanuts from Dad or Mom -------------------------------------------------------- */

static void bonus_ok(lv_event_t *e)
{
    (void)e;
    if (w_bonus_waiting())
        w_ui_replace(W_SCR_CARD, W_CARD_BONUS);
    else
        w_ui_back();
}

static void bonus(lv_obj_t *root)
{
    w_bonus_t b;
    char buf[48];
    if (!w_bonus_take(&b)) {
        w_ui_back();
        return;
    }
    badge(root, W_PINK, W_I_HEART, false);
    if (b.n == 0) {
        title(root, "A treat for you!", b.why);
        jay_line(root, "It's free. Have fun!");
    } else {
        snprintf(buf, sizeof(buf), b.n == 1 ? "%d peanut for you!" : "%d peanuts for you!", b.n);
        title(root, buf, b.why);
        snprintf(buf, sizeof(buf), "You have %d now", w_peanuts());
        jay_line(root, buf);
    }
    w_pill(root, W_MX, 366, W_CW, 60, W_PINK, W_INK, "Yay!", bonus_ok, NULL);
    w_ui_buzz(W_BUZZ_DONE);
    w_ui_sound(W_SND_DONE);
}

/* ------------------------------------------------------------------------------------- */

static void open(lv_obj_t *root, int arg)
{
    s_kind = arg & 0xFF;
    s_detail = arg >> 8;
    s_answered = false;
    s_alarm = false;
    s_ring = NULL;
    s_t0 = lv_tick_get();
    switch (s_kind) {
    case W_CARD_REMINDER:
        reminder(root);
        break;
    case W_CARD_TIMER_DONE:
        timer_done(root);
        break;
    case W_CARD_MESSAGE:
        message(root);
        break;
    case W_CARD_HATCH:
        hatch(root);
        break;
    case W_CARD_TREASURE:
        treasure(root);
        break;
    case W_CARD_BONUS:
        bonus(root);
        break;
    default:
        w_ui_back();
        break;
    }
}

static void close(void)
{
    if (s_ring) {
        lv_timer_delete(s_ring);
        s_ring = NULL;
    }
    if (s_kind == W_CARD_REMINDER && !s_answered && w_remind_current()) {
        /* She walked away from it: the same as no answer, so the second buzz still comes. */
        w_ui_sound(W_SND_STOP);
        w_remind_answer(3);
    }
}

/* The model gave up on the reminder by itself (two minutes with no answer). */
static void refresh(void)
{
    if (s_kind == W_CARD_REMINDER && !s_answered && !w_remind_current()) {
        s_answered = true;
        w_ui_back();
    }
}

/* A reminder or a message keeps the screen on for half a minute, not the usual five seconds. */
static bool busy(void)
{
    if (s_kind == W_CARD_REMINDER)
        return !s_answered && lv_tick_elaps(s_t0) < STAY_MS;
    return lv_tick_elaps(s_t0) < 12000;
}

/* BOOT answers the main button of a reminder, so she never has to aim. */
static bool key(int k)
{
    if (s_kind == W_CARD_REMINDER && k == W_KEY_BOOT && !s_answered && w_remind_current()) {
        rem_start(NULL);
        return true;
    }
    return false;
}

const w_screen_t w_scr_card = {.name = "card", .open = open, .close = close, .refresh = refresh, .key = key, .busy = busy};

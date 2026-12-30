/* SPDX-License-Identifier: Apache-2.0 */
/* Jay's screen: feed him, play, tap him for tricks,
 * hold for a nap. He is always glad to see her, whatever happened yesterday. */
#include <stdio.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"

static lv_obj_t *s_jay, *s_say, *s_count, *s_hat;
static int s_treasure;

static const int8_t HAT_UNLOCK[3] = {W_UNLOCK_HAT_PARTY, W_UNLOCK_HAT_CROWN, W_UNLOCK_HAT_BEANIE};

static void say(const char *txt)
{
    lv_label_set_text(s_say, txt);
}

static void show_count(void)
{
    char buf[12];
    snprintf(buf, sizeof(buf), "%d", w_peanuts());
    lv_label_set_text(s_count, buf);
}

static void greet(void)
{
    if (w_night_now())
        say("Shh. It is sleepy time.");
    else /* never "I am hungry": he must not talk her out of saving for a prize */
        say("Hi " W_CHILD_NAME "! Want to play?");
}

static void jay_event(int ev, int trick)
{
    switch (ev) {
    case W_JAY_EV_START:
        if (trick == W_JAY_GIGGLE)
            say("Hee hee! That tickles!");
        else if (trick == W_JAY_LAUGH)
            say("Ha ha ha! Stop, stop!");
        else if (trick == W_JAY_DANCE)
            say("Dance with me!");
        else if (trick == W_JAY_TWIRL || trick == W_JAY_SPIN)
            say("Wheee!");
        else if (trick == W_JAY_BOING)
            say("Boing!");
        else if (trick == W_JAY_HAPPY)
            say("I like that.");
        else if (trick == W_JAY_FLIP)
            say("Watch this!");
        else if (trick == W_JAY_WAVE)
            say("Hello, hello!");
        break;
    case W_JAY_EV_CATCH:
        say("Yum! Thank you!");
        w_ui_buzz(W_BUZZ_TAP);
        break;
    case W_JAY_EV_END:
        if (trick == W_JAY_FEED && s_treasure >= 0) {
            int t = s_treasure;
            s_treasure = -1;
            w_ui_open(W_SCR_CARD, W_CARD_ARG(W_CARD_TREASURE, t));
            return;
        }
        greet();
        break;
    case W_JAY_EV_NAP:
        say("Zzz...");
        break;
    case W_JAY_EV_WOKE:
        say("Oh! I am awake!");
        break;
    default:
        break;
    }
}

static void feed(lv_event_t *e)
{
    (void)e;
    if (w_jay_current(s_jay) == W_JAY_FEED)
        return;
    int treasure = -1;
    if (!w_jay_feed(&treasure)) {
        say("No peanuts yet. Finish something on your list!");
        w_jay_trick(s_jay, W_JAY_TILT);
        return;
    }
    s_treasure = treasure;
    show_count();
    w_jay_trick(s_jay, W_JAY_FEED);
}

static void play(lv_event_t *e)
{
    (void)e;
    /* A trick she owns, never the same one twice running. */
    static int last;
    int pool[8], n = 0;
    static const int BASE[] = {W_JAY_BOING, W_JAY_TWIRL, W_JAY_DANCE, W_JAY_GIGGLE};
    for (unsigned i = 0; i < sizeof(BASE) / sizeof(BASE[0]); i++)
        pool[n++] = BASE[i];
    if (w_unlocked(W_UNLOCK_TRICK_FLIP))
        pool[n++] = W_JAY_FLIP;
    if (w_unlocked(W_UNLOCK_TRICK_SPIN))
        pool[n++] = W_JAY_SPIN;
    if (w_unlocked(W_UNLOCK_TRICK_WAVE))
        pool[n++] = W_JAY_WAVE;
    int pick;
    do {
        pick = pool[w_rand() % (uint32_t)n];
    } while (pick == last);
    last = pick;
    w_jay_trick(s_jay, pick);
}

/* Hats she has hatched: tap the hat chip to change. */
static void next_hat(lv_event_t *e)
{
    (void)e;
    w_state_t *s = w_state();
    for (int i = 1; i <= 4; i++) {
        int h = (s->hat + i) % 4;
        if (h == 0 || w_unlocked(HAT_UNLOCK[h - 1])) {
            s->hat = (uint8_t)h;
            break;
        }
    }
    w_state_mark_dirty();
    w_jay_hat(s_jay, s->hat);
    w_ui_buzz(W_BUZZ_TAP);
}

/* His colour: always hers to change, nothing to unlock. The button ends where
 * his box starts, so his tricks do not redraw it. */
static void next_colour(lv_event_t *e)
{
    (void)e;
    if (!w_port() || !w_port()->pref)
        return;
    int c = (w_port()->pref(W_PREF_JAY, -1) + 1) % W_JAY_COLOURS;
    w_port()->pref(W_PREF_JAY, c);
    w_jay_colour(c);
    w_ui_buzz(W_BUZZ_TAP);
}

static void open(lv_obj_t *root, int arg)
{
    s_treasure = -1;
    w_header(root, "Jay", NULL);
    s_count = w_text(root, &w_font_18, W_WHITE, "");
    lv_obj_align(s_count, LV_ALIGN_TOP_RIGHT, -(W_MX + 6), W_MY + 6);
    lv_obj_t *nut = w_peanut(root, 11, W_AMBER);
    lv_obj_set_pos(nut, W_W - W_MX - 6 - 46, W_MY + 9);
    show_count();

    lv_obj_t *bubble = w_card(root, 86, 72, W_W - 172, 46, 23);
    lv_obj_set_height(bubble, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(bubble, 10, 0);
    lv_obj_set_style_pad_hor(bubble, 14, 0);
    s_say = w_text(bubble, &w_font_18, W_WHITE, "");
    lv_label_set_long_mode(s_say, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_say, W_W - 172 - 28);
    lv_obj_set_style_text_align(s_say, LV_TEXT_ALIGN_CENTER, 0);

    s_jay = w_jay_create(root, 125);
    lv_obj_set_pos(s_jay, 205 - 117 - 8, 265 - 157);
    w_jay_hat(s_jay, w_ui_jay_hat());
    w_jay_on_event(s_jay, jay_event);
    w_jay_touchable(s_jay, true);
    w_jay_mode(s_jay, w_night_now() ? W_JAY_SLEEP : W_JAY_IDLE);
    lv_obj_move_background(s_jay);

    lv_obj_t *col = w_pill(root, W_MX, 138, 52, 40, W_CARD, W_WHITE, NULL, next_colour, NULL);
    lv_obj_center(w_text(col, &w_font_15, W_TEXT2, "Color"));

    bool any_hat = false;
    for (int i = 0; i < 3; i++)
        any_hat |= w_unlocked(HAT_UNLOCK[i]);
    if (any_hat) {
        s_hat = w_pill(root, W_W - W_MX - 76, 138, 76, 40, W_CARD, W_WHITE, NULL, next_hat, NULL);
        lv_obj_t *l = w_text(s_hat, &w_font_15, W_TEXT2, "Hat");
        lv_obj_center(l);
    }

    lv_obj_t *hint = w_text(root, &w_font_15, W_TEXT2, "Tap Jay for tricks. Hold for a nap.");
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 352);
    int half = (W_CW - 12) / 2;
    w_pill(root, W_MX, 380, half, 56, W_AMBER, W_INK, "Feed", feed, NULL);
    w_pill(root, W_MX + half + 12, 380, half, 56, W_BLUE2, W_WHITE, "Play", play, NULL);
    greet();
    if (arg == 1) /* came from the nest's Feed button */
        feed(NULL);
}

static void refresh(void)
{
    show_count();
}

const w_screen_t w_scr_jay = {.name = "jay", .open = open, .refresh = refresh};

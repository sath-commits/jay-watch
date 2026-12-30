/* SPDX-License-Identifier: Apache-2.0 */
#include "w_jay.h"
#include "w_ui.h"

#include <stdio.h>
#include <string.h>

#include "w_screens.h"
#include "w_theme.h"

#define HOLD_TALK_MS 300   /* BOOT held this long is "talk", shorter is a press */
#define HOLD_BOTH_MS 3000  /* both buttons: parent settings */
#define STACK_MAX 6

static const w_port_t *s_port;
static lv_obj_t *s_root;
static const w_screen_t *s_cur;
static int s_cur_id = -1, s_cur_arg;
static struct {
    uint8_t id;
    int arg;
} s_stack[STACK_MAX];
static int s_depth;
static bool s_pending;
static int s_pending_id, s_pending_arg;
static lv_timer_t *s_minute, *s_idle, *s_keys;
static lv_obj_t *s_hdr_clock;
static bool s_asleep;
static bool s_kept;          /* dark, with the screen she was on still built */
static int64_t s_slept_at;   /* seconds, on the clock of dark_clock() */

static struct {
    bool down[2];
    uint32_t t0[2];
    bool swallow[2];   /* this press already did its job (it woke the screen) */
    bool talking;      /* talk(1) was sent for this BOOT press */
    bool muse_open;    /* ... and it became a hold */
    bool both_done;
} s_key;

static const w_screen_t *const TABLE[W_SCR_COUNT] = {
    [W_SCR_CLOCK] = &w_scr_clock,
    [W_SCR_APPS] = &w_scr_apps,
    [W_SCR_TODAY] = &w_scr_today,
    [W_SCR_TIMER] = &w_scr_timer,
    [W_SCR_JAY] = &w_scr_jay,
#ifdef W_FEAT_NEST
    [W_SCR_NEST] = &w_scr_nest,
#endif
#ifdef W_FEAT_QUEST
    [W_SCR_WEEK] = &w_scr_week,
#endif
    [W_SCR_TICKETS] = &w_scr_tickets,
    [W_SCR_TICKET] = &w_scr_ticket,
#ifdef W_FEAT_MATH
    [W_SCR_MATH] = &w_scr_math,
#endif
#ifdef W_FEAT_WORDS
    [W_SCR_WORDS] = &w_scr_words,
#endif
#ifdef W_FEAT_SNAKE
    [W_SCR_SNAKE] = &w_scr_snake,
#endif
#ifdef W_FEAT_STEPS
    [W_SCR_STEPS] = &w_scr_steps,
#endif
#ifdef W_FEAT_TIMETABLE
    [W_SCR_SCHOOL] = &w_scr_school,
#endif
#ifdef W_FEAT_COUNTDOWNS
    [W_SCR_COUNTDOWN] = &w_scr_countdown,
#endif
#ifdef W_FEAT_MESSAGES
    [W_SCR_MESSAGES] = &w_scr_messages,
#endif
#ifdef W_FEAT_MUSE
    [W_SCR_MUSE] = &w_scr_muse,
#endif
    [W_SCR_CARD] = &w_scr_card,
    [W_SCR_SETTINGS] = &w_scr_settings,
#ifdef W_FEAT_TORCH
    [W_SCR_TORCH] = &w_scr_torch,
#endif
#ifdef W_FEAT_MAZE
    [W_SCR_MAZE] = &w_scr_maze,
#endif
    [W_SCR_WIFI] = &w_scr_wifi,
    [W_SCR_WIFI_KEY] = &w_scr_wifi_key,
};

const w_port_t *w_port(void)
{
    return s_port;
}

bool w_ui_has(int id)
{
    return id >= 0 && id < W_SCR_COUNT && TABLE[id] != NULL;
}

void *w_ui_big_alloc(size_t n)
{
    return s_port && s_port->big_alloc ? s_port->big_alloc(n) : lv_malloc(n);
}

void w_ui_big_free(void *p)
{
    if (!p)
        return;
    if (s_port && s_port->big_free)
        s_port->big_free(p);
    else
        lv_free(p);
}

void w_ui_buzz(int pattern)
{
    if (s_port && s_port->buzz)
        s_port->buzz(pattern);
}

void w_ui_sound(int id)
{
    if (!s_port || !s_port->sound)
        return;
    /* Quiet mode is vibration only. The wake-up alarm is the one exception,
     * and the reminder card passes W_SND_ALARM only when the model said to
     * sound. */
    if (id != W_SND_STOP && id != W_SND_ALARM && w_quiet_now())
        return;
    s_port->sound(id);
}

void w_ui_now(w_time_t *out)
{
    if (s_port && s_port->utc)
        w_clock_set(s_port->utc(), w_clock_off());
    w_clock_now(out);
}

uint32_t w_ui_face_colour(void)
{
    static const uint32_t FACE[W_FACE_COUNT] = {W_BLUE, W_AMBER, W_PINK, W_GREEN, W_PURPLE, W_CORAL, 0xFFD24D};
    unsigned f = w_state()->face_theme;
    return FACE[f < W_FACE_COUNT ? f : 0];
}

int w_ui_jay_hat(void)
{
#ifdef W_FEAT_FACES
    if (w_state()->face_theme == W_FACE_WIZARD)
        return 4;
#endif
    return w_state()->hat;
}

/* ---- timers ---------------------------------------------------------------- */

/* The clock dims this long after the last touch: long enough to read it. */
#define DIM_MS 4000
static bool s_dim;

static void dim(bool on)
{
    if (s_dim == on)
        return;
    s_dim = on;
    if (s_port && s_port->dim)
        s_port->dim(on);
}

static uint32_t timeout_ms(void)
{
    if (s_cur && (s_cur->flags & W_SCRF_THINK))
        return W_THINK_S * 1000u;
    return (uint32_t)w_screen_timeout_s(w_ui_in_game()) * 1000u;
}

static void idle_arm(uint32_t ms)
{
    if (!s_idle)
        return;
    lv_timer_set_period(s_idle, ms < 50 ? 50 : ms);
    lv_timer_reset(s_idle);
    lv_timer_resume(s_idle);
}

static void idle_cb(lv_timer_t *t)
{
    (void)t;
    if (s_asleep) {
        lv_timer_pause(s_idle);
        return;
    }
    if (w_ui_keep_on()) {
        idle_arm(1000);
        return;
    }
    uint32_t idle = lv_display_get_inactive_time(NULL);
    uint32_t limit = timeout_ms();
    if (idle + 20 >= limit) {
        lv_timer_pause(s_idle);
        dim(false); /* for the next time it lights */
        if (s_port && s_port->screen_off)
            s_port->screen_off();
        return;
    }
    if (s_cur_id == W_SCR_CLOCK && limit > DIM_MS) {
        if (idle + 20 < DIM_MS) {
            idle_arm(DIM_MS - idle);
            return;
        }
        dim(true);
    }
    idle_arm(limit - idle);
}

static void activity(void)
{
    lv_display_trigger_activity(NULL);
    if (!s_asleep) {
        dim(false);
        idle_arm(s_cur_id == W_SCR_CLOCK ? LV_MIN(timeout_ms(), DIM_MS) : timeout_ms());
    }
}

/* A touch on the dimmed clock lights it at once. */
static void touch_cb(lv_event_t *e)
{
    (void)e;
    if (s_dim)
        activity();
}

static void minute_arm(void)
{
    w_time_t n;
    w_ui_now(&n);
    lv_timer_set_period(s_minute, (uint32_t)(60 - n.sec) * 1000u + 30u);
    lv_timer_reset(s_minute);
    lv_timer_resume(s_minute);
}

static void minute_cb(lv_timer_t *t)
{
    (void)t;
    w_ui_tick();
    if (!s_asleep)
        minute_arm();
    else
        lv_timer_pause(s_minute);
}

/* ---- screens --------------------------------------------------------------- */

/* Peanuts from Dad or Mom: told when she is at the clock with the screen
 * on. It never lights the screen or breaks into a game. */
static void show_bonus(void)
{
    if (!s_asleep && !s_pending && s_cur_id == W_SCR_CLOCK && w_bonus_waiting())
        w_ui_open(W_SCR_CARD, W_CARD_BONUS);
}

static void show_now(void *unused)
{
    (void)unused;
    if (!s_pending)
        return;
    s_pending = false;
    int id = s_pending_id, arg = s_pending_arg;
    if (!w_ui_has(id))
        id = W_SCR_CLOCK;
    if (s_cur && s_cur->close)
        s_cur->close();
    lv_obj_clean(s_root);
    s_hdr_clock = NULL;
    s_cur = TABLE[id];
    s_cur_id = id;
    s_cur_arg = arg;
    s_cur->open(s_root, arg);
    activity();
    if (id == W_SCR_CLOCK)
        show_bonus();
}

static void request(int id, int arg)
{
    s_pending_id = id;
    s_pending_arg = arg;
    if (!s_pending) {
        s_pending = true;
        lv_async_call(show_now, NULL);
    }
}

void w_ui_open(int id, int arg)
{
    if (!w_ui_has(id))
        return;
    int here = s_pending ? s_pending_id : s_cur_id;
    int here_arg = s_pending ? s_pending_arg : s_cur_arg;
    /* Cards are not places to come back to. */
    if (here >= 0 && here != W_SCR_CARD && here != W_SCR_TICKET && here != id) {
        if (s_depth == STACK_MAX) {
            memmove(&s_stack[0], &s_stack[1], sizeof(s_stack[0]) * (STACK_MAX - 1));
            s_depth--;
        }
        s_stack[s_depth].id = (uint8_t)here;
        s_stack[s_depth].arg = here_arg;
        s_depth++;
    }
    request(id, arg);
}

void w_ui_replace(int id, int arg)
{
    if (w_ui_has(id))
        request(id, arg);
}

void w_ui_back(void)
{
    if (s_depth > 0) {
        s_depth--;
        request(s_stack[s_depth].id, s_stack[s_depth].arg);
    } else {
        request(W_SCR_CLOCK, 0);
    }
}

void w_ui_home(void)
{
    s_depth = 0;
    request(W_SCR_CLOCK, 0);
}

int w_ui_current(void)
{
    return s_pending ? s_pending_id : s_cur_id;
}

void w_ui_refresh(void)
{
    if (s_hdr_clock) {
        w_time_t n;
        char buf[8];
        w_ui_now(&n);
        lv_label_set_text(s_hdr_clock, w_fmt_clock(n.minute_of_day, buf, sizeof(buf)));
    }
    if (s_cur && s_cur->refresh && !s_pending)
        s_cur->refresh();
    show_bonus();
}

lv_obj_t *w_ui_header(lv_obj_t *root, const char *title)
{
    w_time_t n;
    char buf[8];
    w_ui_now(&n);
    s_hdr_clock = w_header(root, title, w_fmt_clock(n.minute_of_day, buf, sizeof(buf)));
    return s_hdr_clock;
}

bool w_ui_in_game(void)
{
    return s_cur && (s_cur->flags & W_SCRF_GAME);
}

bool w_ui_keep_on(void)
{
    if (s_key.down[0] || s_key.down[1])
        return true;
    if (s_cur && (s_cur->flags & W_SCRF_STAY))
        return true;
    if (s_cur && s_cur->busy && !s_pending && s_cur->busy())
        return true;
    return false;
}

/* The clock has a screen on each side, as a phone's home screen does. A
 * child tries swipes before she finds a button.
 *   swipe up     her list (Today), "below" the clock
 *   swipe down   messages and the next class, pulled down like a phone's
 *                notifications
 *   swipe right  steps and sleep, "left" of the clock
 *   swipe left   Apps, "right" of the clock
 * Screens change by an instant cut (a slide cannot hold 30 fps on this panel),
 * so the sides are a habit, not a picture. Pushing a side screen back the way
 * it came closes it; a swipe right is "back" everywhere, as before. A list
 * that is being scrolled takes the swipe for itself. */
static int s_side_id = -1;          /* the screen a clock swipe opened */
static lv_dir_t s_side_back;        /* the swipe that pushes it back */

static void gesture_cb(lv_event_t *e)
{
    (void)e;
    lv_indev_t *indev = lv_indev_active();
    if (!indev || !s_cur || (s_cur->flags & W_SCRF_NOSWIPE))
        return;
    lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (s_cur_id == W_SCR_CLOCK) {
        int to = W_SCR_APPS, arg = 0;
        lv_dir_t back = LV_DIR_RIGHT;
        if (dir == LV_DIR_TOP && w_ui_has(W_SCR_TODAY)) {
            to = W_SCR_TODAY;
            back = LV_DIR_BOTTOM;
        } else if (dir == LV_DIR_BOTTOM && w_ui_has(W_SCR_MESSAGES)) {
            to = W_SCR_MESSAGES;
            arg = 1;   /* the pull-down: the next class on top */
            back = LV_DIR_TOP;
        } else if (dir == LV_DIR_RIGHT && w_ui_has(W_SCR_STEPS)) {
            to = W_SCR_STEPS;
            back = LV_DIR_LEFT;
        }
        if (w_ui_has(to)) {
            s_side_id = to;
            s_side_back = back;
            lv_indev_wait_release(indev);
            w_ui_open(to, arg);
        }
    } else if (dir == LV_DIR_RIGHT || (s_cur_id == s_side_id && s_depth == 1 && dir == s_side_back)) {
        lv_indev_wait_release(indev);
        w_ui_back();
    }
}

/* ---- keeping her place while dark ------------------------------------------ */

/* Seconds that keep counting while the screen is dark. */
static int64_t dark_clock(void)
{
    if (s_port && s_port->utc)
        return s_port->utc();
    return (int64_t)(lv_tick_get() / 1000u);
}

/* The screen she left is dropped for the clock: nothing to build at the next
 * wake, and its memory is free. */
static void forget_place(void)
{
    if (!s_kept)
        return;
    s_kept = false;
    /* Something was asked for meanwhile (a reminder's card): that stays. */
    if (!s_pending && s_cur_id != W_SCR_CLOCK && s_cur_id != W_SCR_CARD) {
        s_depth = 0;
        s_pending = true;
        s_pending_id = W_SCR_CLOCK;
        s_pending_arg = 0;
        show_now(NULL);
    }
}

static bool place_expired(void)
{
    int64_t dt = dark_clock() - s_slept_at;
    return dt < 0 || dt >= W_RESUME_S;
}

/* ---- what came due --------------------------------------------------------- */

bool w_ui_tick(void)
{
    w_time_t now;
    w_ui_now(&now);
    /* The platform ticks the model while the screen is dark: the moment to
     * let go of a place she has not come back to. */
    if (s_asleep && s_kept && place_expired())
        forget_place();
    /* Finish a due timer here so we know which activity it was. */
    uint16_t finished = w_timer_finish_if_due();
    unsigned due = w_tick();
    if (due & W_DUE_HOUR)
        w_steps_log_hour();
    bool card = false;
    if (due & W_DUE_REMINDER) {
        const w_reminder_t *r = w_remind_current();
        if (r) {
            w_ui_open(W_SCR_CARD, W_CARD_REMINDER);
            card = true;
        }
    }
    if (finished && !card) {
        w_ui_open(W_SCR_CARD, W_CARD_ARG(W_CARD_TIMER_DONE, finished));
        card = true;
    } else if (finished) {
        w_ui_buzz(W_BUZZ_DONE);
    }
    if (!card)
        w_ui_refresh();
    return card;
}

void w_ui_message(int from)
{
    w_ui_open(W_SCR_CARD, W_CARD_ARG(W_CARD_MESSAGE, from));
}

void w_ui_wake(int key)
{
    s_asleep = false;
    lv_indev_enable(NULL, true);
    w_jay_dark(false);
    if (key == W_KEY_BOOT || key == W_KEY_PWR)
        s_key.swallow[key] = true;
    /* Back within W_RESUME_S: the screen she left is still there. */
    bool kept = s_kept && !place_expired();
    if (!kept)
        forget_place();
    s_kept = false;
    bool card = w_ui_tick();
    if (kept) {
        if (!card && !s_pending && s_cur && s_cur->dark)
            s_cur->dark(false);
    } else if (!card) {
        /* A running timer is what she wants to see: the ring with the time left.
         * Not over a card: on the watch the tick that found it may have run
         * before this wake (plat/w_plat.c ticks the model while the screen is
         * off), and the card is why the screen came on. */
        if (w_timer()->active && w_ui_current() != W_SCR_TIMER && w_ui_current() != W_SCR_CARD) {
            s_depth = 0;
            request(W_SCR_TIMER, 0);
        }
    }
    if (s_port && s_port->brightness)
        s_port->brightness(w_brightness());
    minute_arm();
    activity();
}

void w_ui_sleep(void)
{
    s_asleep = true;
    lv_timer_pause(s_idle);
    lv_timer_pause(s_minute);
    /* A screen change that was asked for and not yet made happens now, so
     * what is kept is where she was going. */
    if (s_pending)
        show_now(NULL);
    /* A card or a ticket is not a place: under it is. The flashlight is over
     * when the light is. Everything else is kept as it is for W_RESUME_S, its
     * own timers stopped, so a button brings her back to it. The clock needs
     * nothing: it is ready for the next wake as it stands. */
    if (s_cur_id == W_SCR_CARD || s_cur_id == W_SCR_TICKET || s_cur_id == W_SCR_TORCH) {
        s_pending = true;
        if (s_depth > 0) {
            s_depth--;
            s_pending_id = s_stack[s_depth].id;
            s_pending_arg = s_stack[s_depth].arg;
        } else {
            s_pending_id = W_SCR_CLOCK;
            s_pending_arg = 0;
        }
        show_now(NULL);
    }
    s_kept = s_cur_id != W_SCR_CLOCK;
    s_slept_at = dark_clock();
    if (s_kept && s_cur && s_cur->dark)
        s_cur->dark(true);
    /* Dark means dark: no touch reaches a screen nobody can see (the display
     * keeps running on the charger), and Jay does not blink at nobody. */
    lv_indev_enable(NULL, false);
    w_jay_dark(true);
}

/* ---- buttons --------------------------------------------------------------- */

static void keys_stop(void)
{
    if (s_keys && !s_key.down[0] && !s_key.down[1])
        lv_timer_pause(s_keys);
}

static void talk(int action)
{
#ifdef W_FEAT_MUSE
    if (s_port && s_port->talk)
        s_port->talk(action);
#else
    (void)action;
#endif
}

static void keys_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get();
    if (s_key.down[W_KEY_BOOT] && s_key.down[W_KEY_PWR]) {
        uint32_t since = now - LV_MAX(s_key.t0[0], s_key.t0[1]);
        if (!s_key.both_done && since >= HOLD_BOTH_MS) {
            s_key.both_done = true;
            w_ui_buzz(W_BUZZ_TAP);
            w_ui_open(W_SCR_SETTINGS, 1); /* 1: with the parents' rows */
        }
        return;
    }
    if (s_key.down[W_KEY_BOOT] && s_key.talking && !s_key.muse_open && now - s_key.t0[W_KEY_BOOT] >= HOLD_TALK_MS) {
        s_key.muse_open = true;
        if (w_ui_has(W_SCR_MUSE) && w_ui_current() != W_SCR_MUSE)
            w_ui_open(W_SCR_MUSE, 1);
    }
    keys_stop();
}

static void short_press(int key)
{
    if (s_cur && s_cur->key && s_cur->key(key))
        return;
    if (key == W_KEY_PWR) {
        if (s_cur_id != W_SCR_CLOCK)
            w_ui_home();
        else if (s_port && s_port->screen_off)
            s_port->screen_off();
        return;
    }
    if (s_cur_id == W_SCR_CLOCK)
        w_ui_open(W_SCR_APPS, 0);
    else
        w_ui_back();
}

void w_ui_key(int key, bool down)
{
    if (key != W_KEY_BOOT && key != W_KEY_PWR)
        return;
    if (s_key.down[key] == down)
        return;
    s_key.down[key] = down;
    activity();
    int other = key == W_KEY_BOOT ? W_KEY_PWR : W_KEY_BOOT;
    if (down) {
        s_key.t0[key] = lv_tick_get();
        if (s_key.down[other]) { /* both: this is not talk and not a press */
            if (s_key.talking) {
                talk(-1);
                s_key.talking = false;
            }
            s_key.both_done = false;
            s_key.swallow[0] = s_key.swallow[1] = true;
        } else if (key == W_KEY_BOOT && w_ui_has(W_SCR_MUSE)) {
            /* Record from the first instant; a short press throws it away. */
            s_key.talking = true;
            s_key.muse_open = false;
            talk(1);
        }
        lv_timer_resume(s_keys);
        return;
    }
    /* released */
    bool was_talk = false;
    if (key == W_KEY_BOOT && s_key.talking) {
        s_key.talking = false;
        if (s_key.muse_open) {
            talk(0);
            was_talk = true;
        } else {
            talk(-1);
        }
    }
    bool swallow = s_key.swallow[key];
    s_key.swallow[key] = false;
    keys_stop();
    if (!swallow && !was_talk)
        short_press(key);
}

void w_ui_init(const w_port_t *port)
{
    s_port = port;
    w_theme_init();
    s_root = lv_screen_active();
    lv_obj_remove_style_all(s_root);
    lv_obj_set_style_bg_color(s_root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_root, gesture_cb, LV_EVENT_GESTURE, NULL);
    s_minute = lv_timer_create(minute_cb, 60000, NULL);
    s_idle = lv_timer_create(idle_cb, 5000, NULL);
    s_keys = lv_timer_create(keys_cb, 50, NULL);
    lv_timer_pause(s_keys);
    s_depth = 0;
    s_asleep = false;
    memset(&s_key, 0, sizeof(s_key));
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
        lv_indev_add_event_cb(i, touch_cb, LV_EVENT_PRESSED, NULL);
    w_jay_colour(s_port && s_port->pref ? s_port->pref(W_PREF_JAY, -1) : 0);
    w_time_t now;
    w_ui_now(&now);
    w_tick();
    if (s_port && s_port->brightness)
        s_port->brightness(w_brightness());
    s_pending = true;
    s_pending_id = W_SCR_CLOCK;
    s_pending_arg = 0;
    show_now(NULL);
    minute_arm();
}

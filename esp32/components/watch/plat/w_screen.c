/* SPDX-License-Identifier: Apache-2.0 */
/* The screen: on, off and three brightness levels.
 *
 * "Asleep" is the SDK's word for screen off (muse_state_asleep()), and the
 * rest of the SDK acts on it: on battery the voice task closes the codecs,
 * the input task pauses LVGL and lets the CPU light-sleep, and Wi-Fi naps
 * after two minutes. The watch drives that flag instead of the SDK's own idle
 * timer: w_port_t.screen_off sets it, a button or a card clears it. If the
 * SDK changes it (a pairing prompt wakes, the console's z/w keys), the screen
 * follows.
 *
 * Off: brightness 0, then the panel's sleep command, as the stock UI does.
 * With CONFIG_WATCH_PANEL_POWER_OFF the display's supply (ALDO2) goes too and
 * the panel is restarted on wake.
 *
 * Everything but w_screen_on(), w_screen_off() and the getters runs on the
 * LVGL task.
 *
 * Unverified: someone saw 4% and called it bad; the levels since (25, 50, 90
 * and 10 at night) have not been seen by anyone. >watch_bri=<pct> tries one
 * live. ALDO2 switching has never been tried. */
#include <stdatomic.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "muse_board.h"
#include "muse_state.h"
#include "muse_watch.h"
#include "w_plat.h"

static const char *TAG = "w_screen";

/* Percent of the panel's range, Low, Mid, High. The first try had Low at 4%
 * to save battery, and on the wrist it was too dim to use. The stock menu's
 * steps are 10, 25, 50, 75, 100. The screens are mostly black and lit for
 * well under an hour a day, so brightness costs little (docs/battery.md). */
static const uint8_t LEVEL_PCT[3] = { 25, 50, 90 };
/* In the bedtime quiet hours: the stock menu's lowest. */
#define NIGHT_PCT 10

#define NO_KEY (-2)

static atomic_bool s_on;
static atomic_bool s_want_off;
static atomic_int s_wake_key = NO_KEY;
static int s_level = 1;
static int64_t s_changed_us;      /* when it last went on or off */
static _Atomic int64_t s_asked_us; /* when the wake was asked for (a button, a card) */
static atomic_uint s_awake_total_s;

/* Waking: the whole screen is redrawn dark, then lit. While the panel sleeps
 * it takes no pixels, so what LVGL drew in the meantime (the clock, put there
 * as the screen went off) never reached the glass. A photo: the Today
 * list still on the panel with only the clock's changing pieces drawn over it.
 * The stock UI gets its full redraw from the black cover it hides on wake. */
static bool s_light_pending;
static lv_timer_t *s_light_late;

static void apply_brightness(void);

static void light_up(void *arg)
{
    (void)arg;
    if (s_light_pending && atomic_load(&s_on)) {
        s_light_pending = false;
        apply_brightness();
        ESP_LOGI(TAG, "lit %d ms after it was asked", (int)((esp_timer_get_time() - atomic_load(&s_asked_us)) / 1000));
    }
}

static void refr_ready_cb(lv_event_t *e)
{
    (void)e;
    if (s_light_pending) {
        lv_async_call(light_up, NULL);   /* after this refresh, not inside it */
    }
}

static void light_late_cb(lv_timer_t *t)
{
    (void)t;
    lv_timer_pause(s_light_late);
    light_up(NULL);   /* no frame came: better lit and stale than dark */
}

static bool s_torch;   /* the flashlight is on: full brightness, whatever the level */

static bool s_dim;     /* she only looks at the clock: half as bright, but not at night, when it is low already */

static void apply_brightness(void)
{
    const int day = s_dim ? LEVEL_PCT[s_level] / 2 : LEVEL_PCT[s_level];
    muse_board->set_brightness(s_torch ? 100 : w_night_now() ? NIGHT_PCT : day);
}

void w_screen_init(bool lit)
{
    atomic_store(&s_on, true);
    s_changed_us = esp_timer_get_time();
    s_level = w_brightness();   /* the caller holds the display lock */
    if (s_level < 0 || s_level > 2) {
        s_level = 1;
    }
    lv_display_t *disp = lv_display_get_default();
    if (disp) {
        lv_display_add_event_cb(disp, refr_ready_cb, LV_EVENT_REFR_READY, NULL);
    }
    s_light_late = lv_timer_create(light_late_cb, 250, NULL);
    lv_timer_pause(s_light_late);
    if (lit) {
        apply_brightness();
    } else {
        /* A deep sleep ended on its timer: stay dark until start-up knows
         * whether there is a card to show. */
        muse_board->set_brightness(0);
    }
    muse_state_set_asleep(false);
}

void w_screen_brightness(int level)
{
    s_level = level < 0 ? 0 : level > 2 ? 2 : level;
    if (atomic_load(&s_on) && !s_light_pending) {
        apply_brightness();
    }
}

void w_screen_dim(bool on)
{
    s_dim = on;
    if (atomic_load(&s_on) && !s_light_pending) {
        apply_brightness();
    }
}

void w_screen_torch(bool on)
{
    s_torch = on;
    if (atomic_load(&s_on) && !s_light_pending) {
        apply_brightness();
    }
}

void w_screen_try_pct(int pct)
{
    if (atomic_load(&s_on) && !s_light_pending) {
        muse_board->set_brightness(pct < 1 ? 1 : pct > 100 ? 100 : pct);
    }
}

void w_screen_off(void)
{
    atomic_store(&s_want_off, true);
}

void w_screen_on(int key)
{
    if (!atomic_load(&s_on)) {
        int none = NO_KEY;
        /* The first cause wins: a key that woke it is the key to swallow. */
        if (atomic_compare_exchange_strong(&s_wake_key, &none, key)) {
            atomic_store(&s_asked_us, esp_timer_get_time());
        }
    }
    atomic_store(&s_want_off, false);
    muse_state_set_asleep(false);
    muse_input_kick();   /* the input task resumes the display */
}

bool w_screen_is_on(void)
{
    return atomic_load(&s_on);
}

uint32_t w_screen_dark_s(void)
{
    if (atomic_load(&s_on)) {
        return 0;
    }
    return (uint32_t)((esp_timer_get_time() - s_changed_us) / 1000000);
}

uint32_t w_screen_awake_s(void)
{
    uint32_t total = atomic_load(&s_awake_total_s);
    if (atomic_load(&s_on)) {
        total += (uint32_t)((esp_timer_get_time() - s_changed_us) / 1000000);
    }
    return total;
}

static void go_off(void)
{
    w_ui_sleep();
    w_buttons_forget();
    s_light_pending = false;
    s_torch = false;
    s_dim = false;
    lv_timer_pause(s_light_late);
    muse_board->set_brightness(0);
    if (muse_board->panel_sleep) {
        muse_board->panel_sleep(true);
    }
#if CONFIG_WATCH_PANEL_POWER_OFF
    muse_watch_panel_power(false);
#endif
    int64_t now = esp_timer_get_time();
    atomic_fetch_add(&s_awake_total_s, (unsigned)((now - s_changed_us) / 1000000));
    s_changed_us = now;
    atomic_store(&s_wake_key, NO_KEY);
    atomic_store(&s_on, false);          /* muse_ui_dark(): the SDK may pause the display now */
    muse_state_set_asleep(true);
    w_plat_kick();                        /* the plat task takes over the model's tick */
    ESP_LOGI(TAG, "off");
}

static void go_on(void)
{
    int key = atomic_exchange(&s_wake_key, NO_KEY);
#if CONFIG_WATCH_PANEL_POWER_OFF
    muse_watch_panel_power(true);
#endif
    if (muse_board->panel_sleep) {
        muse_board->panel_sleep(false);
    }
    s_changed_us = esp_timer_get_time();
    s_light_pending = true;   /* before anything can set a brightness */
    atomic_store(&s_on, true);
    w_buttons_listen();
    /* Sets the brightness through the port, for the hour it now is. */
    w_ui_wake(key == W_KEY_BOOT || key == W_KEY_PWR ? key : -1);
    /* Send every pixel, and light up when that frame is out. */
    lv_obj_invalidate(lv_screen_active());
    lv_timer_reset(s_light_late);
    lv_timer_resume(s_light_late);
    /* Button to lit clock: the budget is one second. "lit" follows. */
    ESP_LOGI(TAG, "on (%s) %d ms after it was asked", key == W_KEY_BOOT ? "boot" : key == W_KEY_PWR ? "pwr" : "card",
             (int)((esp_timer_get_time() - atomic_load(&s_asked_us)) / 1000));
}

void w_screen_service(void)
{
    bool asleep = muse_state_asleep();
    if (atomic_load(&s_on)) {
        bool want = atomic_load(&s_want_off);
        if (want && w_sound_busy()) {
            /* Screen off closes the codecs (the SDK's voice task does it on
             * battery): stop our sound first, and go off once it has. */
            w_sound(W_SND_STOP);
            return;
        }
        if (want || asleep) {
            atomic_store(&s_want_off, false);
            go_off();
        }
    } else if (!asleep) {
        go_on();
    }
}

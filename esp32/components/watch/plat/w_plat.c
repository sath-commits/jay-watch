/* SPDX-License-Identifier: Apache-2.0 */
/* Start-up glue. With CONFIG_WATCH_APP the SDK's own screen (muse_ui.c) is not
 * built; this file provides muse_ui.h's functions in its place, so
 * muse_app_run() starts the watch where it would have started the Muse face.
 *
 * muse_ui_start(): restore the model from flash, start the display, build
 * the watch UI on it under the display lock, then start the platform's task.
 * Two loops keep it going:
 *   - ui_service(), an LVGL timer every 20 ms: screen on/off, button edges,
 *     pairing prompts, and anything other tasks left for the UI.
 *   - plat_task(): the model's tick while the screen is dark, and once a
 *     minute steps, battery, saving, the sync and update schedule.
 * It is the only task of ours that always exists (4 KB of internal RAM);
 * the sync and the sounds start theirs when there is work.
 *
 * Unverified without the board: everything here was only compiled. The
 * calls into LVGL made from plat_task() while the display is paused (the
 * dark tick) rely on the display lock alone. */
#include "w_dev.h"
#include "w_plat.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "muse_board.h"
#include "muse_input.h"
#include "muse_menu.h"
#include "muse_settings.h"
#include "muse_state.h"
#include "muse_ui.h"
#include "muse_voice.h"
#include "muse_watch.h"
#include "muse_wifi.h"

static const char *TAG = "watch";

#define SETTLED_S 20   /* boot is over: log what memory is left */

static bool s_lockable;      /* the display started: its lock exists */
static bool s_started;
static TaskHandle_t s_task;
static atomic_bool s_refresh;
static atomic_int s_msg_from = -1;

/* ---- the lock ------------------------------------------------------------ */

bool w_plat_lock(void)
{
    /* Before the display starts only the boot task runs: nothing to lock. */
    return !s_lockable || muse_board->display_lock(-1);
}

void w_plat_unlock(void)
{
    if (s_lockable) {
        muse_board->display_unlock();
    }
}

void w_plat_kick(void)
{
    if (s_task) {
        xTaskNotifyGive(s_task);
    }
}

uint32_t w_plat_uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

bool w_plat_ui_started(void)
{
    return s_started;
}

void w_plat_ui_refresh(void)
{
    atomic_store(&s_refresh, true);
}

void w_plat_ui_message(int from)
{
    atomic_store(&s_msg_from, from);
    w_screen_on(-1);   /* the card is worth lighting the screen for */
}

void *w_big_alloc(size_t n)
{
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void w_big_free(void *p)
{
    heap_caps_free(p);
}

int w_plat_status(char *out, size_t n)
{
    int pct = 0, mv = 0, state = 0;
    w_battery(&pct, &mv, &state);
    return snprintf(out, n,
                    "{\"fw\":\"%s\",\"up\":%u,\"internal\":%u,\"largest\":%u,\"min\":%u,\"psram\":%u,"
                    "\"screen\":%d,\"sync\":%d,\"synced\":%d,\"server\":%d,\"files\":%d,\"rtc\":%d,\"imu\":%d,"
                    "\"bat\":[%d,%d,%d],\"usb\":%d,\"awake\":%d,\"trial\":%d,\"tts\":%d}",
                    w_fw_version(), (unsigned)w_plat_uptime_s(),
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                    (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                    w_screen_is_on(), w_net_sync_state(), w_net_synced_once(), w_net_have_server(),
                    w_store_files_ok(), w_rtc_valid(), w_motion_ok(), mv, pct, state, w_battery_on_usb(),
                    w_power_awake_flag(), w_ota_on_trial(), w_tts_ready());
}

/* ---- the port ------------------------------------------------------------ */

static int64_t p_utc(void)
{
    return w_rtc_utc();
}

static void p_talk(int action)
{
    /* Muse's talk is the SDK's: these become the talk edges its input task
     * would have had from the button. A press starts its recording (with the
     * pre-roll it always keeps); a release sends it if the SDK's own rule
     * for a real hold is met. Cancel marks the note to be dropped first. */
    if (action == 1) {
        muse_voice_watch_drop(false);
        muse_input_touch_talk(true);
    } else {
        if (action < 0) {
            muse_voice_watch_drop(true);
        }
        muse_input_touch_talk(false);
    }
}

static int p_muse(char *caption, size_t n, int *level)
{
    static uint32_t version;
    if (caption && n) {
        caption[0] = '\0';
        muse_state_caption(caption, n, &version);
    }
    if (level) {
        float v = muse_state_level() * 100.0f;
        *level = v < 0 ? 0 : v > 100 ? 100 : (int)v;
    }
    switch (muse_state_mode(NULL)) {
    case MUSE_MODE_LISTENING:
        return W_MUSE_LISTEN;
    case MUSE_MODE_THINKING:
        return W_MUSE_THINK;
    case MUSE_MODE_SPEAKING:
        return W_MUSE_SPEAK;
    case MUSE_MODE_ERROR:
        return W_MUSE_ERROR;
    default:
        return W_MUSE_IDLE;
    }
}

static int p_volume(int set)
{
    if (set >= 0) {
        muse_settings_set_volume(set > 100 ? 100 : set);
    }
    return muse_settings_volume();
}

static void p_update(bool ask, char *msg, size_t n)
{
    if (ask) {
        w_ota_check_now();
        w_net_sync_now();
    }
    w_ota_status(msg, n);
}

/* Asked from the settings screen, on the LVGL task: the plat task does it. */
static atomic_bool s_restart_asked;

static void p_restart(void)
{
    atomic_store(&s_restart_asked, true);
    w_plat_kick();
}

/* Wi-Fi cannot start its radio (wifi_mgr.c). */
void muse_watch_restart(void)
{
    p_restart();
}

/* One side chat per watch, for good: its id is made from the chip's own number,
 * so an erased or restored watch goes back to the same one. */
const char *muse_watch_chat(void)
{
    static char id[40];
    static atomic_bool ready;
    if (!w_cfg()->set.muse_side) {
        return "";
    }
    if (!atomic_load(&ready)) {
        uint8_t m[6];
        if (esp_read_mac(m, ESP_MAC_WIFI_STA) != ESP_OK) {
            return "";
        }
        /* Two tasks at once would write the same thing. */
        snprintf(id, sizeof(id), "ad175a7c-0206-4c4a-a1d1-%02x%02x%02x%02x%02x%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
        atomic_store(&ready, true);
    }
    return id;
}

/* Small numbers the screens keep (the maze's tilt directions and level). They
 * live in RAM; a change is written to NVS by the plat task, because the LVGL
 * task must not touch flash. */
static uint8_t s_prefs[W_PREF_COUNT];
static atomic_bool s_prefs_changed;

static int p_pref(int key, int set)
{
    if (key < 0 || key >= W_PREF_COUNT) {
        return 0;
    }
    if (set >= 0 && s_prefs[key] != (uint8_t)set) {
        s_prefs[key] = (uint8_t)(set > 255 ? 255 : set);
        atomic_store(&s_prefs_changed, true);
        w_plat_kick();
    }
    return s_prefs[key];
}

static const w_port_t s_port = {
    .utc = p_utc,
    .buzz = w_buzz,
    .sound = w_sound,
    .brightness = w_screen_brightness,
    .dim = w_screen_dim,
    .screen_off = w_screen_off,
    .talk = p_talk,
    .muse = p_muse,
    .sync_now = w_net_sync_now,
    .sync_state = w_net_sync_state,
    .vm_record = w_vm_record,
    .vm_list = w_vm_list,
    .vm_play = w_vm_play,
    .word_picture = w_pics_get,
    .battery = w_battery,
    .wifi_name = w_pair_wifi_name,
    .wifi_setup = w_pair_setup,
    .big_alloc = w_big_alloc,
    .big_free = w_big_free,
    .volume = p_volume,
    .last_sync = w_net_last_sync,
    .version = w_fw_version,
    .update = p_update,
    .restart = p_restart,
    .torch = w_screen_torch,
    .tilt = w_motion_axes,
    .pref = p_pref,
    .wifi_list = w_wifi_list,
    .wifi_join = w_wifi_join,
    .wifi_join_state = w_wifi_join_state,
    .wifi_forget = muse_wifi_forget,
};

/* ---- the UI's service loop (LVGL task) ----------------------------------- */

static void ui_service(lv_timer_t *t)
{
    (void)t;
    w_screen_service();
    if (!w_screen_is_on()) {
        return;
    }
    /* The watch decides when the screen sleeps: the SDK's own idle timer
     * (Settings > Sleep on the stock UI) never gets to run out. */
    muse_state_poke();
    if (w_sound_talking() || muse_state_mode(NULL) != MUSE_MODE_IDLE) {
        /* A voice message, or Muse listening, thinking or speaking its reply
         * (the SDK plays it: CONFIG_MUSE_LOCAL_TTS), is not cut off by the
         * screen timeout, and the reply's text stays up while it is spoken. */
        lv_display_trigger_activity(NULL);
    }
    w_buttons_drain();
    w_dev_service();
    w_pair_service();
    w_wifi_service();
    int from = atomic_exchange(&s_msg_from, -1);
    if (from >= 0) {
        w_ui_message(from);
    }
    if (atomic_exchange(&s_refresh, false)) {
        w_ui_refresh();
    }
}

/* ---- the platform's task -------------------------------------------------- */

static void plat_task(void *arg)
{
    (void)arg;
    uint32_t minute_at = 0;
    bool settled = false;
    bool planned = false;     /* dark: full_at holds */
    uint32_t full_at = 0;     /* when the model next needs its tick */
    for (;;) {
        /* Awake: once a second is plenty. Dark: until the model next needs a
         * tick (a reminder, a timer's end, the hour), a minute at most. The
         * wait is a FreeRTOS one, so in light sleep the chip wakes for it. */
        uint32_t wait_s = 1;
        const bool dark = !w_screen_is_on();
        if (dark) {
            const uint32_t at = w_plat_uptime_s();
            if (!planned) {
                w_plat_lock();
                int next = w_next_wake_s();
                w_plat_unlock();
                full_at = at + (next < 1 ? 1 : next > 60 ? 60 : (uint32_t)next);
                planned = true;
            }
            wait_s = full_at > at ? full_at - at : 1;
            const uint32_t motion_s = (uint32_t)w_motion_next_s();
            if (motion_s < wait_s) {
                wait_s = motion_s;
            }
        }
        const uint32_t asked = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_s * 1000));
        w_motion_service();
        if (dark && asked == 0 && !w_screen_is_on() && w_plat_uptime_s() < full_at) {
            continue;   /* only the motion chip's samples were due: back to sleep */
        }
        planned = false;

        if (!w_screen_is_on()) {
            /* Nobody is ticking the model: do it here. A card is the cue to
             * light the screen. */
            w_plat_lock();
            bool card = !w_screen_is_on() && w_ui_tick();
            w_plat_unlock();
            if (card) {
                w_screen_on(-1);
            }
        }

        uint32_t now = w_plat_uptime_s();
        if (now - minute_at >= 60) {
            minute_at = now;
            w_motion_minute();
            w_battery_service();
        }
        if (!settled && now >= SETTLED_S) {
            settled = true;
            /* The numbers to hold against the budget (64 KB free internal). */
            ESP_LOGI(TAG, "settled: free internal %u, largest block %u, lowest %u, psram %u",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        }
        w_buzz_service();
        w_sound_service();
        w_vm_service();
        w_store_service(false);
        w_net_service();
        w_ota_service();
        w_power_service();
        if (atomic_exchange(&s_prefs_changed, false)) {
            uint8_t prefs[W_PREF_COUNT];
            memcpy(prefs, s_prefs, sizeof(prefs));
            w_store_set_blob("prefs", prefs, sizeof(prefs));
        }
        if (atomic_exchange(&s_restart_asked, false)) {
            w_power_restart("asked in settings");
        }
    }
}

/* ---- in place of muse_ui.c ------------------------------------------------ */

esp_err_t muse_ui_start(void)
{
    /* Flash first, on this (internal-stack) task, before any other task of
     * ours exists: the model is restored single-threaded. */
    w_power_init();
    w_store_init();
    w_power_load();
    w_tts_init();
    w_rtc_init();
    w_store_restore();
    /* An older version stored fewer numbers: keep those, the new ones start at
     * 0. Without this an update would forget the maze's tilt set-up. */
    for (size_t n = sizeof(s_prefs); n > 0; n--) {
        memset(s_prefs, 0, sizeof(s_prefs));
        if (w_store_get_blob("prefs", s_prefs, n)) {
            break;
        }
    }

    lv_indev_t *touch = NULL;
    lv_display_t *disp = muse_board->display_start(&touch);
    if (!disp) {
        ESP_LOGE(TAG, "display init failed");
        return ESP_FAIL;
    }
    muse_board->display_lock(-1);
    s_lockable = true;
    /* A deep sleep that ended on its timer (nobody pressed anything) starts
     * dark: the screen lights only if the model has a card to show. */
    bool quiet = w_power_woke_quietly();
    w_screen_init(!quiet);
    w_ui_init(&s_port);
    w_dev_init();
    if (quiet) {
        if (w_ui_tick()) {
            w_screen_brightness(w_brightness());
        } else {
            w_screen_off();
        }
    }
    lv_timer_create(ui_service, 20, NULL);
    /* Start-up is "sys" event 1 (docs/protocol.md), with why the chip reset. */
    w_log("sys", 1, (int32_t)esp_reset_reason(), 0);
    muse_board->display_unlock();
    s_started = true;

    w_buzz_init();
    w_sound_init();
    w_motion_init();
    w_vm_init();
    w_net_init();
    w_ota_boot();
    if (xTaskCreate(plat_task, "w_plat", 4096, NULL, 4, &s_task) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the platform task");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "watch %s up: free internal %u, largest block %u", w_fw_version(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    return ESP_OK;
}

bool muse_ui_dark(void)
{
    return !w_screen_is_on();
}

/* The Muse face's extras have no place on the watch: an app's brightness, an
 * image over the face, the camera hint, screenshots and the button menu. */
void muse_ui_app_brightness(int pct) { (void)pct; }
bool muse_ui_face_active(void) { return false; }
bool muse_ui_volume_swiping(void) { return false; }
void muse_ui_show_face(void) {}
void muse_ui_set_swipe_enabled(bool enabled) { (void)enabled; }
void muse_ui_preview_brightness(int pct) { (void)pct; }
bool muse_ui_text_size_applies(void) { return false; }

bool muse_ui_image_size(int *w, int *h)
{
    (void)w;
    (void)h;
    return false;
}

int muse_ui_image_bits(void) { return 16; }
void muse_ui_image_done(void) {}

bool muse_ui_image_draw(int x, int y, int w, int h, const uint16_t *pixels)
{
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)pixels;
    return false;
}

void muse_ui_image_hide(void) {}
void muse_ui_camera_hint(bool visible) { (void)visible; }
void muse_ui_request_snapshot(void) { w_dev_request_shot(); }
void muse_menu_key(muse_menu_key_t key) { (void)key; }
bool muse_menu_is_open(void) { return false; }

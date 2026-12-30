/* SPDX-License-Identifier: Apache-2.0 */
/* Developer tools on the serial console (CONFIG_WATCH_DEV_TOOLS): drive the
 * watch without a finger on it, and see its screen without a camera.
 *
 *   p                           a screenshot (the SDK's format: tools/muse/snap.py)
 *   >watch_btn=boot|pwr|both[,ms]   press a button for ms (default 80)
 *   >watch_tap=x,y              a tap
 *   >watch_swipe=x1,y1,x2,y2[,ms]   a swipe (default 200 ms)
 *   >watch_open=<screen>[,arg]  open a screen by name ("today", "snake", ...)
 *   >watch_home                 back to the clock
 *   >watch_wake                 screen on
 *   >watch_bri=<1-100>          panel brightness in percent, until the screen
 *                               next comes on; for picking levels by eye
 *   >watch_replay=night|quick|off   the modelled day, run by the watch once
 *                               it is off the cable (w_replay.c)
 *   >watch_perf                 frames drawn, their cost, and how long the
 *                               last fake press took to reach the glass;
 *                               reading it starts a new count
 *
 * The buttons go in where the board file's debounced edges do
 * (muse_watch_button), so the two-button rules, the wake and the swallowed
 * first press are the real ones. Touches come from a second LVGL pointer
 * device, so gestures and the screen timeout see them as a finger.
 *
 * The console lines run on the SDK's serial task and block it for as long as
 * the press or swipe lasts. */
#include "sdkconfig.h"

#if CONFIG_WATCH_DEV_TOOLS

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "mbedtls/base64.h"
#include "muse_console.h"
#include "muse_settings_ui.h"
#include "muse_ui.h"
#include "muse_watch.h"
#include "w_dev.h"
#include "w_plat.h"
#include "w_screens.h"

static atomic_int s_x, s_y;
static atomic_bool s_down;
static atomic_bool s_shot;

/* ---- timing: what the budgets ask for (30 fps, 100 ms to a touch, 300 ms
 * to open a screen), measured where LVGL finishes a frame and where the
 * panel driver has taken its last piece. Written on the LVGL task. ---------- */
static struct {
    _Atomic int64_t since_us;      /* start of the count */
    _Atomic int64_t mark_us;       /* a fake press: the next frame answers it */
    atomic_uint frames;
    atomic_uint render_us;         /* summed */
    atomic_uint render_max_us;
    atomic_int answer_render_ms;   /* press -> frame rendered */
    atomic_int answer_flush_ms;    /* press -> last piece sent to the panel */
    /* Runs of frames less than 100 ms apart: an animation. Their count and
     * length give the frame rate she sees; the longest gap is the worst stutter. */
    atomic_uint run_frames;
    atomic_uint run_us;
    atomic_uint run_gap_max_us;
    int64_t last_us;
    int64_t start_us;
    bool answering;
} s_perf;

static void perf_mark(void)
{
    atomic_store(&s_perf.answer_render_ms, -1);
    atomic_store(&s_perf.answer_flush_ms, -1);
    atomic_store(&s_perf.mark_us, esp_timer_get_time());
}

static void perf_cb(lv_event_t *e)
{
    int64_t now = esp_timer_get_time();
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RENDER_START) {
        s_perf.start_us = now;
        unsigned gap = (unsigned)(now - s_perf.last_us);
        s_perf.last_us = now;
        if (gap < 100000) {
            atomic_fetch_add(&s_perf.run_frames, 1);
            atomic_fetch_add(&s_perf.run_us, gap);
            if (gap > atomic_load(&s_perf.run_gap_max_us)) {
                atomic_store(&s_perf.run_gap_max_us, gap);
            }
        }
    } else if (code == LV_EVENT_RENDER_READY) {
        unsigned cost = (unsigned)(now - s_perf.start_us);
        atomic_fetch_add(&s_perf.frames, 1);
        atomic_fetch_add(&s_perf.render_us, cost);
        if (cost > atomic_load(&s_perf.render_max_us)) {
            atomic_store(&s_perf.render_max_us, cost);
        }
        int64_t mark = atomic_exchange(&s_perf.mark_us, 0);
        if (mark) {
            atomic_store(&s_perf.answer_render_ms, (int)((now - mark) / 1000));
            s_perf.answering = true;
            s_perf.start_us = mark;   /* reused below as the press time */
        }
    } else if (code == LV_EVENT_FLUSH_FINISH && s_perf.answering) {
        if (lv_display_flush_is_last(lv_event_get_target(e))) {
            atomic_store(&s_perf.answer_flush_ms, (int)((now - s_perf.start_us) / 1000));
            s_perf.answering = false;
        }
    }
}

static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point.x = atomic_load(&s_x);
    data->point.y = atomic_load(&s_y);
    data->state = atomic_load(&s_down) ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void w_dev_init(void)
{
    lv_indev_t *in = lv_indev_create();
    if (in) {
        lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(in, touch_cb);
    }
    lv_display_t *disp = lv_display_get_default();
    if (disp) {
        lv_display_add_event_cb(disp, perf_cb, LV_EVENT_RENDER_START, NULL);
        lv_display_add_event_cb(disp, perf_cb, LV_EVENT_RENDER_READY, NULL);
        lv_display_add_event_cb(disp, perf_cb, LV_EVENT_FLUSH_FINISH, NULL);
    }
    atomic_store(&s_perf.since_us, esp_timer_get_time());
}

void w_dev_request_shot(void)
{
    atomic_store(&s_shot, true);
}

/* The screen as base64 RGB565, in the SDK's framing (muse_ui.c). */
static void send_shot(void)
{
#if LV_USE_SNAPSHOT
    lv_draw_buf_t *buf = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    if (!buf) {
        muse_console_write("\nSNAP OFF\n", 10);
        return;
    }
    enum { RAW = 144 };   /* lines must fit the driver's 256-byte TX ring */
    char hdr[48];
    int n = snprintf(hdr, sizeof(hdr), "\nSNAP BEGIN %d %d %d\n", (int)buf->header.w, (int)buf->header.h, RAW);
    if (muse_console_write(hdr, (size_t)n)) {
        static unsigned char b64[4 * RAW / 3 + 4];
        bool ok = true;
        for (uint32_t y = 0; ok && y < buf->header.h; y++) {
            const unsigned char *p = buf->data + y * buf->header.stride;
            size_t left = buf->header.w * 2;
            while (ok && left) {
                size_t chunk = left > RAW ? RAW : left, olen = 0;
                mbedtls_base64_encode(b64, sizeof(b64), &olen, p, chunk);
                b64[olen++] = '\n';
                ok = muse_console_write(b64, olen);
                p += chunk;
                left -= chunk;
            }
        }
        if (ok) {
            muse_console_write("SNAP END\n", 9);
        }
    }
    lv_draw_buf_destroy(buf);
#else
    muse_console_write("\nSNAP OFF\n", 10);
#endif
}

void w_dev_service(void)
{
    if (atomic_exchange(&s_shot, false)) {
        send_shot();
    }
}

#if LV_USE_SNAPSHOT
/* With screenshots compiled in, the SDK's console also offers its bench
 * pages (">ui=..."), which belong to the stock screen. Here they do nothing. */
void muse_ui_bench_page(bool settings) { (void)settings; }
void muse_ui_bench_demo(bool enabled) { (void)enabled; }
bool muse_settings_ui_bench_open(const char *name) { (void)name; return false; }
#endif

static void answer(const char *what, const char *result)
{
    printf("@%s %s\n", what, result);
    fflush(stdout);
}

static void wait_ms(int ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms < 10 ? 10 : ms));
}

static void touch(int x, int y, bool down)
{
    atomic_store(&s_x, x);
    atomic_store(&s_y, y);
    atomic_store(&s_down, down);
}

static int screen_by_name(const char *name, size_t n)
{
    static const struct {
        const char *name;
        int id;
    } NAMES[] = {
        { "clock", W_SCR_CLOCK }, { "apps", W_SCR_APPS }, { "today", W_SCR_TODAY },
        { "timer", W_SCR_TIMER }, { "jay", W_SCR_JAY }, { "nest", W_SCR_NEST },
        { "week", W_SCR_WEEK }, { "tickets", W_SCR_TICKETS }, { "ticket", W_SCR_TICKET },
        { "math", W_SCR_MATH }, { "words", W_SCR_WORDS }, { "snake", W_SCR_SNAKE },
        { "steps", W_SCR_STEPS }, { "school", W_SCR_SCHOOL }, { "countdown", W_SCR_COUNTDOWN },
        { "messages", W_SCR_MESSAGES }, { "muse", W_SCR_MUSE }, { "card", W_SCR_CARD },
        { "settings", W_SCR_SETTINGS },
        { "torch", W_SCR_TORCH }, { "maze", W_SCR_MAZE },
        { "wifi", W_SCR_WIFI },
    };
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) {
        if (strlen(NAMES[i].name) == n && strncmp(NAMES[i].name, name, n) == 0) {
            return NAMES[i].id;
        }
    }
    return -1;
}

void w_dev_tap(int x, int y)
{
    touch(x, y, true);
    wait_ms(40);
    perf_mark();          /* a tap acts on the release */
    touch(x, y, false);
    wait_ms(110);
}

void w_dev_swipe(int x1, int y1, int x2, int y2, int ms)
{
    int steps = ms / 20;
    for (int i = 0; i <= steps; i++) {
        touch(x1 + (x2 - x1) * i / steps, y1 + (y2 - y1) * i / steps, true);
        wait_ms(20);
    }
    touch(x2, y2, false);
    wait_ms(60);
}

bool w_dev_console(const char *line)
{
    if (w_replay_console(line)) {
        return true;
    }
    if (strncmp(line, "watch_btn=", 10) == 0) {
        const char *a = line + 10;
        const char *comma = strchr(a, ',');
        int ms = comma ? atoi(comma + 1) : 80;
        size_t n = comma ? (size_t)(comma - a) : strlen(a);
        bool boot = (n == 4 && !strncmp(a, "boot", 4)) || (n == 4 && !strncmp(a, "both", 4));
        bool pwr = (n == 3 && !strncmp(a, "pwr", 3)) || (n == 4 && !strncmp(a, "both", 4));
        if ((!boot && !pwr) || ms < 10 || ms > 20000) {
            answer("watch_btn", "error invalid");
            return true;
        }
        perf_mark();
        if (boot) {
            muse_watch_button(W_KEY_BOOT, true);
        }
        if (pwr) {
            muse_watch_button(W_KEY_PWR, true);
        }
        wait_ms(ms);
        if (boot) {
            muse_watch_button(W_KEY_BOOT, false);
        }
        if (pwr) {
            muse_watch_button(W_KEY_PWR, false);
        }
        answer("watch_btn", "ok");
        return true;
    }
    if (strncmp(line, "watch_tap=", 10) == 0) {
        int x, y;
        if (sscanf(line + 10, "%d,%d", &x, &y) != 2) {
            answer("watch_tap", "error invalid");
            return true;
        }
        w_dev_tap(x, y);
        answer("watch_tap", "ok");
        return true;
    }
    if (strncmp(line, "watch_swipe=", 12) == 0) {
        int x1, y1, x2, y2, ms = 200;
        if (sscanf(line + 12, "%d,%d,%d,%d,%d", &x1, &y1, &x2, &y2, &ms) < 4 || ms < 40 || ms > 5000) {
            answer("watch_swipe", "error invalid");
            return true;
        }
        w_dev_swipe(x1, y1, x2, y2, ms);
        answer("watch_swipe", "ok");
        return true;
    }
    if (strncmp(line, "watch_open=", 11) == 0) {
        const char *a = line + 11;
        const char *comma = strchr(a, ',');
        int id = screen_by_name(a, comma ? (size_t)(comma - a) : strlen(a));
        if (id < 0) {
            answer("watch_open", "error unknown screen");
            return true;
        }
        w_screen_on(-1);
        if (w_plat_lock()) {
            perf_mark();
            w_ui_open(id, comma ? (int)strtol(comma + 1, NULL, 0) : 0);
            w_plat_unlock();
        }
        answer("watch_open", "ok");
        return true;
    }
    if (strncmp(line, "watch_bri=", 10) == 0) {
        if (w_plat_lock()) {
            w_screen_try_pct(atoi(line + 10));
            w_plat_unlock();
        }
        answer("watch_bri", "ok");
        return true;
    }
    if (strcmp(line, "watch_home") == 0) {
        if (w_plat_lock()) {
            w_ui_home();
            w_plat_unlock();
        }
        answer("watch_home", "ok");
        return true;
    }
    if (strcmp(line, "watch_perf") == 0) {
        int64_t now = esp_timer_get_time();
        int64_t since = atomic_exchange(&s_perf.since_us, now);
        unsigned frames = atomic_exchange(&s_perf.frames, 0);
        unsigned sum = atomic_exchange(&s_perf.render_us, 0);
        unsigned worst = atomic_exchange(&s_perf.render_max_us, 0);
        unsigned rf = atomic_exchange(&s_perf.run_frames, 0);
        unsigned ru = atomic_exchange(&s_perf.run_us, 0);
        unsigned rg = atomic_exchange(&s_perf.run_gap_max_us, 0);
        char out[240];
        snprintf(out, sizeof(out),
                 "{\"ms\":%d,\"frames\":%u,\"render_avg_us\":%u,\"render_max_us\":%u,\"answer_ms\":[%d,%d],"
                 "\"anim\":{\"frames\":%u,\"ms\":%u,\"fps10\":%u,\"gap_max_ms\":%u}}",
                 (int)((now - since) / 1000), frames, frames ? sum / frames : 0, worst,
                 atomic_load(&s_perf.answer_render_ms), atomic_load(&s_perf.answer_flush_ms),
                 rf, ru / 1000, ru ? (unsigned)((uint64_t)rf * 10000000u / ru) : 0, rg / 1000);
        answer("watch_perf", out);
        return true;
    }
    if (strcmp(line, "watch_wake") == 0) {
        w_screen_on(-1);
        answer("watch_wake", "ok");
        return true;
    }
    return false;
}

#endif /* CONFIG_WATCH_DEV_TOOLS */

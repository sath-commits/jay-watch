/* SPDX-License-Identifier: Apache-2.0 */
/* The modelled day, replayed by the watch itself.
 *
 * Battery current cannot be read while the watch is on the cable, and off the
 * cable there is no console. So the script runs on the watch: armed over USB
 * (">watch_replay=night"), it waits for the cable to be pulled, then plays
 * each row of the day back to back, with a dark rest before and after each.
 * The battery's voltage and percent at the start and end of every row go into
 * the event log as "rpl" events (docs/protocol.md) and reach the server with
 * the next sync, where GET /admin/events reads them.
 *
 * The rows, and what stands in for a person:
 *   1 screens   a new screen every 8 s, Jay petted, the screen kept on
 *   2 snake     the game, a swipe every 2 s, as long as today's minutes last
 *   3 muse      push-to-talk turns: 3 s of whatever the room sounds like
 *   4 syncs     syncs asked for back to back, screen off
 *   5 cards     a card (buzz and sound) for 10 s, then dark, again and again
 *   6 voice     6 s recordings to Dad that are dropped, not sent, and buzzes
 *   7 sleep     dark and still, marked every hour, until the cable returns
 *
 * It does not touch her lists: nothing is ticked, bought or sent. It does use
 * up today's Snake minutes and adds "rpl" events to the log.
 *
 * Only with CONFIG_WATCH_DEV_TOOLS. Never ran on a real battery when written. */
#include "sdkconfig.h"

#if CONFIG_WATCH_DEV_TOOLS

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "muse_input.h"
#include "muse_state.h"
#include "muse_watch.h"
#include "w_dev.h"
#include "w_plat.h"
#include "w_screens.h"

static const char *TAG = "w_replay";

enum { ROW_REST, ROW_SCREENS, ROW_SNAKE, ROW_MUSE, ROW_SYNCS, ROW_CARDS, ROW_VOICE, ROW_SLEEP, ROWS };

/* How much of each row: minutes for 1, 2 and 7; rounds for the others. */
typedef struct {
    uint16_t n[ROWS];
} plan_t;

/* One night: about 100 minutes awake, then sleep until the cable is back. */
static const plan_t NIGHT = { .n = { [ROW_SCREENS] = 30, [ROW_SNAKE] = 10, [ROW_MUSE] = 20, [ROW_SYNCS] = 60,
                                     [ROW_CARDS] = 60, [ROW_VOICE] = 20, [ROW_SLEEP] = 600 } };
/* Ten minutes, to see that every row runs. */
static const plan_t QUICK = { .n = { [ROW_SCREENS] = 1, [ROW_SNAKE] = 1, [ROW_MUSE] = 2, [ROW_SYNCS] = 2,
                                     [ROW_CARDS] = 3, [ROW_VOICE] = 2, [ROW_SLEEP] = 2 } };

#define REST_S 180          /* dark and still around each row: the gauge settles */
#define REST_QUICK_S 20
#define UNPLUG_WAIT_S 7200  /* armed for this long, then it gives up */

static plan_t s_plan;
static int s_rest_s;
static atomic_int s_row = -1;      /* -1 idle, 0 armed and waiting for the cable, 1-7 the row */
static atomic_bool s_stop;
static TaskHandle_t s_task;

static void sleep_s(int s)
{
    for (int i = 0; i < s && !atomic_load(&s_stop); i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static bool stopped(void)
{
    return atomic_load(&s_stop);
}

/* "rpl": a = row * 10 + phase (0 start, 1 end, 2 a count, 3 an hourly
 * reading, 4 seconds at work), b = millivolts or the number, c = percent. */
static void mark(int row, int phase, int count)
{
    int pct = 0, mv = 0;
    w_battery(&pct, &mv, NULL);
    w_plat_lock();
    bool number = phase == 2 || phase == 4;
    w_log("rpl", row * 10 + phase, number ? count : mv, number ? 0 : pct);
    w_plat_unlock();
    ESP_LOGI(TAG, "row %d phase %d: %d mV, %d %%, count %d", row, phase, mv, pct, count);
}

static void dark(void)
{
    if (w_screen_is_on()) {
        if (w_plat_lock()) {
            w_ui_home();
            w_plat_unlock();
        }
        w_screen_off();
    }
}

static void lit(void)
{
    if (!w_screen_is_on()) {
        w_screen_on(-1);
        vTaskDelay(pdMS_TO_TICKS(400));
    }
}

/* The screen stays on while a row needs it: a person would be touching it. */
static void keep_on(void)
{
    if (w_plat_lock()) {
        lv_display_trigger_activity(NULL);
        w_plat_unlock();
    }
}

static void open(int id, int arg)
{
    lit();
    if (w_plat_lock()) {
        w_ui_home();
        w_ui_open(id, arg);
        lv_display_trigger_activity(NULL);
        w_plat_unlock();
    }
}

static void rest(void)
{
    dark();
    sleep_s(s_rest_s);
}

static void row_screens(int minutes)
{
    static const uint8_t TOUR[] = { W_SCR_CLOCK, W_SCR_TODAY, W_SCR_APPS,  W_SCR_JAY,  W_SCR_STEPS,
                                    W_SCR_WEEK,  W_SCR_NEST,  W_SCR_WORDS, W_SCR_TICKETS };
    int shown = 0;
    for (int t = 0; t < minutes * 60 && !stopped(); t += 8) {
        int id = TOUR[shown % (int)sizeof(TOUR)];
        open(id, 0);
        shown++;
        for (int i = 0; i < 4 && !stopped(); i++) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            keep_on();
            if (id == W_SCR_JAY && i == 0) {
                w_dev_tap(205, 230);   /* pet him: a trick at 30 fps */
            } else if (id == W_SCR_TODAY && i == 1) {
                w_dev_swipe(200, 400, 200, 160, 300);   /* scroll the list */
            }
        }
    }
    mark(ROW_SCREENS, 2, shown);
}

static void row_snake(int minutes)
{
    /* Right, down, left, up, two seconds each: a square she could play for
     * ever. A new game every half minute, in case he ate his way into
     * himself. */
    static const int8_t DIR[4][2] = { { 1, 0 }, { 0, 1 }, { -1, 0 }, { 0, -1 } };
    int played = 0;
    for (int t = 0; t < minutes * 60 && !stopped(); t += 2) {
        w_plat_lock();
        int left = w_snake_left_s();
        w_plat_unlock();
        if (left <= 0) {
            break;   /* today's minutes are used up */
        }
        if (t % 30 == 0) {
            open(W_SCR_SNAKE, 0);
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        const int8_t *d = DIR[(t / 2) % 4];
        w_dev_swipe(205 - 50 * d[0], 250 - 50 * d[1], 205 + 50 * d[0], 250 + 50 * d[1], 120);
        keep_on();
        vTaskDelay(pdMS_TO_TICKS(1800));
        played += 2;
    }
    mark(ROW_SNAKE, 2, played);
}

static bool muse_idle(void)
{
    return muse_state_mode(NULL) == MUSE_MODE_IDLE;
}

static void row_muse(int turns)
{
    int answered = 0;
    for (int i = 0; i < turns && !stopped(); i++) {
        open(W_SCR_MUSE, 0);
        vTaskDelay(pdMS_TO_TICKS(600));
        muse_voice_watch_drop(false);
        muse_input_touch_talk(true);
        for (int k = 0; k < 3; k++) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            keep_on();
        }
        muse_input_touch_talk(false);
        /* Thinking, then speaking, then idle again: 45 s at most. */
        bool spoke = false;
        int quiet = 0;
        for (int k = 0; k < 90 && quiet < 4 && !stopped(); k++) {
            vTaskDelay(pdMS_TO_TICKS(500));
            keep_on();
            if (muse_state_mode(NULL) == MUSE_MODE_SPEAKING) {
                spoke = true;
            }
            quiet = muse_idle() ? quiet + 1 : 0;
        }
        answered += spoke;
    }
    mark(ROW_MUSE, 2, answered);
}

static void row_syncs(int rounds)
{
    int ok = 0;
    dark();
    for (int i = 0; i < rounds && !stopped(); i++) {
        w_net_sync_now();
        /* w_net.c starts an asked-for sync at most every 20 s. */
        int waited = 0;
        while (w_net_sync_state() != W_SYNC_BUSY && waited < 30 && !stopped()) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            waited++;
        }
        waited = 0;
        while (w_net_sync_state() == W_SYNC_BUSY && waited < 60 && !stopped()) {
            vTaskDelay(pdMS_TO_TICKS(500));
            waited++;
        }
        ok += w_net_sync_state() == W_SYNC_OK;
    }
    mark(ROW_SYNCS, 2, ok);
}

static void row_cards(int rounds)
{
    for (int i = 0; i < rounds && !stopped(); i++) {
        /* The treasure card: it buzzes and plays its sound as it opens, and
         * showing it changes nothing in the nest. */
        open(W_SCR_CARD, W_CARD_ARG(W_CARD_TREASURE, i % 12));
        for (int k = 0; k < 5 && !stopped(); k++) {
            vTaskDelay(pdMS_TO_TICKS(2000));
            keep_on();
        }
        dark();
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
    mark(ROW_CARDS, 2, rounds);
}

static void row_voice(int rounds)
{
    for (int i = 0; i < rounds && !stopped(); i++) {
        open(W_SCR_MESSAGES, 0);
        vTaskDelay(pdMS_TO_TICKS(500));
        if (w_vm_record(0, 1)) {
            for (int k = 0; k < 3; k++) {
                vTaskDelay(pdMS_TO_TICKS(2000));
                keep_on();
            }
            w_vm_record(0, -1);   /* dropped: nothing goes to Dad */
        }
        dark();
        for (int k = 0; k < 5 && !stopped(); k++) {
            w_buzz(W_BUZZ_REMIND);
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
    }
    mark(ROW_VOICE, 2, rounds);
}

static void row_sleep(int minutes)
{
    dark();
    for (int m = 0; m < minutes && !stopped(); m++) {
        sleep_s(60);
        if (w_battery_on_usb()) {
            break;   /* back on the cable: the night is over */
        }
        if (m % 60 == 59) {
            mark(ROW_SLEEP, 3, 0);
        }
    }
}

static void replay_task(void *arg)
{
    (void)arg;
    /* The cable has to go first. */
    for (int s = 0; w_battery_on_usb() && !stopped(); s++) {
        if (s >= UNPLUG_WAIT_S) {
            ESP_LOGW(TAG, "still on the cable after %d s: not running", UNPLUG_WAIT_S);
            goto out;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (stopped()) {
        goto out;
    }
    /* The console's stay-awake flag would keep the chip from sleeping. */
    w_power_set_awake(false);
    ESP_LOGI(TAG, "off the cable: the day starts");
    typedef void (*row_fn)(int);
    static const row_fn RUN[ROWS] = { NULL, row_screens, row_snake, row_muse, row_syncs, row_cards, row_voice, row_sleep };
    rest();
    for (int row = 1; row < ROWS && !stopped(); row++) {
        if (s_plan.n[row] == 0) {
            continue;
        }
        atomic_store(&s_row, row);
        mark(row, 0, 0);
        uint32_t t0 = w_plat_uptime_s();
        RUN[row](s_plan.n[row]);
        mark(row, 4, (int)(w_plat_uptime_s() - t0));   /* seconds at work, the rest left out */
        if (row != ROW_SLEEP) {
            rest();
        }
        mark(row, 1, 0);
    }
    dark();
    w_net_sync_now();   /* the marks go to the server */
out:
    atomic_store(&s_row, -1);
    atomic_store(&s_stop, false);
    s_task = NULL;
    vTaskDelete(NULL);
}

bool w_replay_console(const char *line)
{
    if (strncmp(line, "watch_replay", 12) != 0) {
        return false;
    }
    char out[96];
    if (line[12] == '\0') {
        int row = atomic_load(&s_row);
        snprintf(out, sizeof(out), "{\"row\":%d,\"state\":\"%s\"}", row,
                 row < 0 ? "idle" : row == 0 ? "armed: pull the cable" : "running");
        printf("@watch_replay %s\n", out);
        fflush(stdout);
        return true;
    }
    if (line[12] != '=') {
        return false;
    }
    const char *a = line + 13;
    const char *result = "ok";
    if (strcmp(a, "off") == 0) {
        if (s_task) {
            atomic_store(&s_stop, true);
        }
    } else if (s_task) {
        result = "error busy";
    } else {
        if (strcmp(a, "night") == 0) {
            s_plan = NIGHT;
            s_rest_s = REST_S;
        } else if (strcmp(a, "quick") == 0) {
            s_plan = QUICK;
            s_rest_s = REST_QUICK_S;
        } else {
            /* Seven numbers: screens min, snake min, muse turns, syncs, cards,
             * voice rounds, sleep min. */
            unsigned v[7];
            if (sscanf(a, "%u,%u,%u,%u,%u,%u,%u", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6]) != 7) {
                result = "error invalid";
            } else {
                memset(&s_plan, 0, sizeof(s_plan));
                for (int i = 0; i < 7; i++) {
                    s_plan.n[i + 1] = (uint16_t)(v[i] > 1440 ? 1440 : v[i]);
                }
                s_rest_s = REST_S;
            }
        }
        if (result[0] == 'o') {
            atomic_store(&s_stop, false);
            atomic_store(&s_row, 0);
            if (xTaskCreate(replay_task, "w_replay", 4096, NULL, 3, &s_task) != pdPASS) {
                atomic_store(&s_row, -1);
                result = "error memory";
            } else {
                result = "armed: pull the cable";
            }
        }
    }
    printf("@watch_replay %s\n", result);
    fflush(stdout);
    return true;
}

#endif /* CONFIG_WATCH_DEV_TOOLS */

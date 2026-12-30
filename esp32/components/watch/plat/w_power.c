/* SPDX-License-Identifier: Apache-2.0 */
/* The power manager's seam: one place that knows what is going on (screen,
 * game, sound, radio, USB) and says how deep the chip may sleep.
 *
 * w_power_service() also holds the chip awake when asked to (see "Stay
 * awake" below), which is how the USB console survives a dark screen.
 *
 * Stage 1 follows the stock SDK, which already does the light-sleep part
 * from the same facts: with the screen off on battery, the voice task rested
 * and no USB host on the console, muse_input.c pauses LVGL, drops the CPU
 * clock and lets FreeRTOS light-sleep between ticks; after two minutes Wi-Fi
 * naps. On USB power the SDK never sleeps the chip, which is what
 * CONFIG_WATCH_DEV_KEEP_USB asks for, so in stage 1 that switch only guards
 * the deep sleep below. w_power_level() is where a later stage takes the
 * decision over.
 *
 * Deep sleep (CONFIG_WATCH_DEEP_SLEEP, off by default): after a while dark
 * and idle, save everything and sleep until BOOT (ext0, GPIO0 low), PWR
 * (ext1, GPIO10 high) or the model's next deadline (timer). Waking is a full
 * restart: w_power_woke_quietly() tells start-up that nobody pressed anything.
 *
 * Also here: the AXP2101 rail switch, serialised, because the motor's ALDO3
 * and the display's ALDO2 share one register and are switched from
 * different tasks.
 *
 * Unverified: all of deep sleep (never run), including whether the PMU keeps
 * the rails the chip needs and what the board draws in it. */
#include <stdatomic.h>

#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "muse_input.h"
#include "muse_state.h"
#include "muse_voice.h"
#include "muse_watch.h"
#include "w_plat.h"

static const char *TAG = "w_power";

static SemaphoreHandle_t s_rail_lock;
static atomic_int s_holds;

/* "Stay awake": no light sleep and the full CPU clock, so the chip's USB port
 * (the console, flashing) keeps answering with the screen dark. Asked for by
 * the console (>watch_awake=1, kept in NVS: one watch on a developer's desk),
 * and with CONFIG_WATCH_DEV_KEEP_USB also whenever USB power is present and
 * for the first minutes after a start. */
#define AWAKE_BOOT_S 180
static esp_pm_lock_handle_t s_no_sleep, s_full_clock;
static bool s_awake_held;
static atomic_bool s_awake_flag;

enum { W_PWR_RUN, W_PWR_LIGHT, W_PWR_DEEP };

static void stay_awake(bool on)
{
    if (!s_no_sleep || !s_full_clock || on == s_awake_held) {
        return;
    }
    if (on) {
        esp_pm_lock_acquire(s_full_clock);
        esp_pm_lock_acquire(s_no_sleep);
    } else {
        esp_pm_lock_release(s_no_sleep);
        esp_pm_lock_release(s_full_clock);
    }
    s_awake_held = on;
    ESP_LOGI(TAG, "%s", on ? "staying awake (USB console kept)" : "may sleep");
}

static bool want_awake(void)
{
    if (atomic_load(&s_awake_flag)) {
        return true;
    }
#if CONFIG_WATCH_DEV_KEEP_USB
    return w_plat_uptime_s() < AWAKE_BOOT_S || w_battery_on_usb();
#else
    return false;
#endif
}

void w_power_init(void)
{
    s_rail_lock = xSemaphoreCreateMutex();
#if CONFIG_PM_ENABLE
    esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "w_awake", &s_no_sleep);
    esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "w_clock", &s_full_clock);
#endif
    stay_awake(want_awake());   /* before anything can sleep; the NVS flag follows in w_power_load() */
}

void w_power_load(void)
{
    uint8_t on = 0;
    if (w_store_get_blob("awake", &on, sizeof(on)) && on) {
        atomic_store(&s_awake_flag, true);
    }
    stay_awake(want_awake());
}

bool w_power_awake_flag(void)
{
    return atomic_load(&s_awake_flag);
}

void w_power_set_awake(bool on)
{
    uint8_t v = on;
    w_store_set_blob("awake", &v, sizeof(v));
    atomic_store(&s_awake_flag, on);
    w_plat_kick();   /* the plat task applies it */
}

void w_power_rail(int aldo, bool on)
{
    if (!s_rail_lock) {
        return;
    }
    xSemaphoreTake(s_rail_lock, portMAX_DELAY);
    esp_err_t err = muse_pmu_set_aldo(aldo, on);
    xSemaphoreGive(s_rail_lock);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ALDO%d %s failed", aldo, on ? "on" : "off");
    }
}

void w_power_hold(bool on)
{
    atomic_fetch_add(&s_holds, on ? 1 : -1);
}

bool w_power_woke_quietly(void)
{
    /* The timer alone: a button that woke the chip wants the screen. */
    return esp_sleep_get_wakeup_causes() == (1u << ESP_SLEEP_WAKEUP_TIMER);
}

/* How deep the chip may sleep right now. */
static int w_power_level(void)
{
    bool usb = w_battery_on_usb();
    bool busy = w_screen_is_on() || w_sound_busy() || w_buzz_busy() || w_vm_recording() ||
                w_net_sync_state() == W_SYNC_BUSY || atomic_load(&s_holds) > 0 ||
                muse_state_mode(NULL) != MUSE_MODE_IDLE || !muse_voice_resting();
    if (busy) {
        return W_PWR_RUN;
    }
#if CONFIG_WATCH_DEV_KEEP_USB
    if (usb) {
        return W_PWR_RUN;   /* the console is the chip's USB port: keep it alive on the desk */
    }
#else
    (void)usb;
#endif
#if CONFIG_WATCH_DEEP_SLEEP
    if (w_screen_dark_s() >= CONFIG_WATCH_DEEP_SLEEP_AFTER_S && w_pair_wifi_name()[0] != '\0') {
        return W_PWR_DEEP;
    }
#endif
    return W_PWR_LIGHT;   /* the SDK's input task does it */
}

#if CONFIG_WATCH_DEEP_SLEEP
static void deep_sleep(void)
{
    w_plat_lock();
    int wake_s = w_next_wake_s();
    w_plat_unlock();
    int sync_s = w_net_next_sync_s();
    if (sync_s < wake_s) {
        wake_s = sync_s;
    }
    if (wake_s < 5) {
        return;   /* something is due: not worth the restart */
    }
    w_store_save_now();
    ESP_LOGI(TAG, "deep sleep for up to %d s", wake_s);
    /* BOOT has the board's pull-up and PWR drives high when pressed; the RTC
     * pulls only make sure neither floats while the digital pads are off. */
    rtc_gpio_pullup_en(GPIO_NUM_0);
    rtc_gpio_pulldown_dis(GPIO_NUM_0);
    rtc_gpio_pulldown_en(GPIO_NUM_10);
    rtc_gpio_pullup_dis(GPIO_NUM_10);
    esp_sleep_enable_ext0_wakeup(GPIO_NUM_0, 0);
    esp_sleep_enable_ext1_wakeup_io(1ULL << GPIO_NUM_10, ESP_EXT1_WAKEUP_ANY_HIGH);
    esp_sleep_enable_timer_wakeup((uint64_t)wake_s * 1000000ULL);
    esp_deep_sleep_start();
}
#endif

void w_power_service(void)
{
    stay_awake(want_awake());
    int level = w_power_level();
#if CONFIG_WATCH_DEEP_SLEEP
    if (level == W_PWR_DEEP) {
        deep_sleep();
    }
#else
    (void)level;
#endif
}

void w_power_restart(const char *why)
{
    ESP_LOGI(TAG, "restarting: %s", why);
    w_store_save_now();
    muse_input_request_restart();   /* the SDK's own tidy restart */
}

/* SPDX-License-Identifier: Apache-2.0 */
/* The vibration motor: GPIO18, active high, supplied by the AXP2101's ALDO3.
 *
 * w_buzz() returns at once. It turns the rail on if it is off and hands the
 * pattern to a one-shot timer that steps through it; no pulse is longer than
 * 300 ms (PULSE_MAX_MS clamps every step, whatever the table says). When the
 * pattern ends the motor pin is low, and a moment later the plat task turns
 * the rail off again (w_buzz_service), so ALDO3 is only up around a buzz.
 *
 * Unverified: that ALDO3 is the motor's rail and that the PMU's stored
 * voltage for it suits the motor (it is left as found and logged once), the
 * polarity of GPIO18, and how each pattern feels on the wrist. Waveshare's
 * factory firmware drives GPIO18 high for at most 250 ms and never switches
 * the rail. */
#include <stdatomic.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "muse_watch.h"
#include "w_plat.h"

static const char *TAG = "w_buzz";

#define MOTOR_GPIO GPIO_NUM_18
#define MOTOR_ALDO 3
#define PULSE_MAX_MS 300
#define RAIL_SETTLE_US 5000
#define RAIL_OFF_AFTER_US 200000

/* On, off, on, ... in milliseconds; 0 ends a pattern. */
static const uint16_t PATTERNS[][8] = {
    [W_BUZZ_TAP] = { 30 },
    [W_BUZZ_DONE] = { 70, 70, 140 },
    [W_BUZZ_REMIND] = { 200, 160, 200 },
    [W_BUZZ_ALARM] = { 300, 150, 300, 150, 300 },
    [W_BUZZ_MESSAGE] = { 110, 90, 110, 90, 240 },
};

static esp_timer_handle_t s_timer;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static const uint16_t *s_pattern;   /* NULL when idle */
static int s_step;
static atomic_bool s_busy;
static atomic_bool s_rail_on;
static int64_t s_ended_us;

static void step(void *arg)
{
    (void)arg;
    uint32_t next_ms = 0;
    portENTER_CRITICAL(&s_mux);
    if (s_pattern && s_step < 8 && s_pattern[s_step]) {
        bool on = (s_step % 2) == 0;
        next_ms = s_pattern[s_step];
        if (on && next_ms > PULSE_MAX_MS) {
            next_ms = PULSE_MAX_MS;
        }
        gpio_set_level(MOTOR_GPIO, on);
        s_step++;
    } else {
        gpio_set_level(MOTOR_GPIO, 0);
        s_pattern = NULL;
        s_ended_us = esp_timer_get_time();
        atomic_store(&s_busy, false);
    }
    portEXIT_CRITICAL(&s_mux);
    if (next_ms) {
        esp_timer_start_once(s_timer, (uint64_t)next_ms * 1000);
    } else {
        w_plat_kick();   /* to take the rail down */
    }
}

void w_buzz_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << MOTOR_GPIO,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_set_level(MOTOR_GPIO, 0);
    gpio_config(&io);
    gpio_set_level(MOTOR_GPIO, 0);
    const esp_timer_create_args_t args = { .callback = step, .name = "w_buzz" };
    if (esp_timer_create(&args, &s_timer) != ESP_OK) {
        s_timer = NULL;
    }
    ESP_LOGI(TAG, "motor on GPIO%d, ALDO%d set to %d mV", MOTOR_GPIO, MOTOR_ALDO, muse_pmu_aldo_mv(MOTOR_ALDO));
    w_power_rail(MOTOR_ALDO, false);
}

void w_buzz(int pattern)
{
    if (!s_timer || pattern < 0 || pattern >= (int)(sizeof(PATTERNS) / sizeof(PATTERNS[0]))) {
        return;
    }
    if (!atomic_exchange(&s_rail_on, true)) {
        w_power_rail(MOTOR_ALDO, true);
    }
    esp_timer_stop(s_timer);
    portENTER_CRITICAL(&s_mux);
    gpio_set_level(MOTOR_GPIO, 0);
    s_pattern = PATTERNS[pattern];
    s_step = 0;
    atomic_store(&s_busy, true);
    portEXIT_CRITICAL(&s_mux);
    esp_timer_start_once(s_timer, RAIL_SETTLE_US);
}

bool w_buzz_busy(void)
{
    return atomic_load(&s_busy);
}

void w_buzz_service(void)
{
    if (!atomic_load(&s_rail_on) || atomic_load(&s_busy)) {
        return;
    }
    if (esp_timer_get_time() - s_ended_us < RAIL_OFF_AFTER_US) {
        return;
    }
    /* A buzz may start between the check and the switch: it turns the rail
     * back on itself only if the flag says off, so clear the flag first. */
    atomic_store(&s_rail_on, false);
    w_power_rail(MOTOR_ALDO, false);
    if (atomic_load(&s_busy) && !atomic_exchange(&s_rail_on, true)) {
        w_power_rail(MOTOR_ALDO, true);
    }
}

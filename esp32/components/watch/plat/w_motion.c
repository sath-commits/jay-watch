/* SPDX-License-Identifier: Apache-2.0 */
/* Steps and stillness from the QMI8658 (I2C 0x6B).
 *
 * Steps: the chip's own pedometer took its settings and never counted. The
 * datasheet of the QMI8658A (Rev D) lists its switch, CTRL8 bit 4, as
 * reserved; only the QMI8658C's describes one. So the chip collects
 * the acceleration in its FIFO (128 samples, 6 s, at its low-power 21 Hz,
 * 42 uA against 133 uA for the 62.5 Hz used before) while the ESP32 sleeps,
 * and the plat task fetches it every 5 s and counts (core/w_pedo.c). After a
 * minute without movement it looks every 15 s, and once a minute in the
 * bedtime quiet hours: then a walk's first seconds are missed,
 * and at night steps are not counted.
 *
 * If the FIFO stays empty at 21 Hz (the datasheet does not promise the two go
 * together) the chip is run at 31.25 Hz and read every 3 s. What worked is
 * sent once per start as "sys" 12.
 *
 * The tilt maze needs fresher readings than 21 a second: while it asks for
 * them the chip runs at 62.5 Hz and steps are not counted.
 *
 * Stillness, for the sleep log: at night the accelerometer is read once a
 * minute. A minute counts as "moved" when gravity's direction changed by more
 * than about 0.2 g since the minute before. Every 15 minutes the model is
 * told whether the wrist moved: steps, or three or more such minutes. One
 * turn in bed is not enough, or every night would be cut in two. On the
 * charger nobody is wearing it: that is not sleep.
 *
 * Unverified on the watch: the FIFO, the count on a child's wrist, and
 * whether the stillness rule matches real sleep. In deep sleep (off) no steps
 * are counted. INT1 (GPIO21) is not used. */
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "muse_watch.h"
#include "w_features.h"
#include "w_plat.h"

static const char *TAG = "w_motion";

#define IMU_ADDR 0x6b
#define REG_WHO_AM_I 0x00
#define REG_REVISION 0x01
#define REG_CTRL1 0x02
#define REG_CTRL2 0x03
#define REG_CTRL7 0x08
#define REG_CTRL8 0x09
#define REG_CTRL9 0x0a
#define REG_FIFO_CTRL 0x14
#define REG_FIFO_COUNT 0x15
#define REG_FIFO_DATA 0x17
#define REG_STATUS_INT 0x2d
#define REG_AX_L 0x35
#define REG_RESET 0x60

#define WHO_AM_I 0x05
#define CTRL1_AUTO_INC 0x40
#define CTRL2_4G_62HZ 0x17        /* +-4 g, 62.5 Hz */
#define CTRL2_4G_31HZ 0x18        /* +-4 g, 31.25 Hz */
#define CTRL2_4G_21HZ 0x1d        /* +-4 g, 21 Hz, low power */
#define CTRL7_ACCEL 0x01
#define CTRL8_HANDSHAKE 0x80      /* CTRL9 commands answer in STATUSINT bit 7 */
#define CMD_ACK 0x00
#define CMD_RESET_FIFO 0x04
#define CMD_REQ_FIFO 0x05
#define STATUS_CMD_DONE 0x80
#define FIFO_STREAM_128 0x0e      /* 128 samples, the oldest make room */
#define FIFO_OFF 0x00
#define FIFO_SAMPLES 128
#define SAMPLE_BYTES 6
#define CHUNK 192                 /* one bus transfer, 4 ms: touch shares the bus */

#define STILL_MG 60               /* every axis within this over a reading: not moving */
#define STILL_AFTER_MS 60000
#define STILL_EVERY_MS 15000
#define NIGHT_EVERY_MS 60000
#define SLACK_MS 500              /* the plat task counts whole seconds */
#define MAZE_MS 2000              /* the maze asked this recently: it is being played */
#define TRIES 2                   /* empty readings in a row before the next rate */

/* How the chip is run. Every reading must come before 128 samples are full. */
typedef struct {
    uint8_t ctrl2;
    uint8_t dt_ms;
    uint16_t every_ms;
} rate_t;
static const rate_t RATES[] = { { CTRL2_4G_21HZ, 48, 5000 }, { CTRL2_4G_31HZ, 32, 3000 } };
#define N_RATES ((int)(sizeof(RATES) / sizeof(RATES[0])))

#define MOVE_LSB 1600             /* about 0.2 g at 8192 counts per g, summed over the axes */
#define REPORT_EVERY_S 900
#define MOVED_MINUTES 3
#define MOVED_STEPS 20

static i2c_master_dev_handle_t s_dev;
static bool s_ok;
static uint8_t s_revision;
static int s_rate;                /* index in RATES; N_RATES: no FIFO, no steps */
static int s_empty;
static bool s_told;
static bool s_maze;               /* running at the maze's rate */
static atomic_bool s_switching;   /* the axes are not to be trusted just now */
static atomic_uint s_maze_at;     /* when the maze last asked, ms, 0 = never */
static int64_t s_read_at;         /* ms */
static int64_t s_moved_at;        /* ms */
static uint32_t s_total;          /* goes on from the model's steps_chip */
static uint32_t s_minute_total;
static uint8_t s_fifo[FIFO_SAMPLES * SAMPLE_BYTES];
static bool s_have_axes;
static int16_t s_axes[3];
static int64_t s_report_at;       /* UTC seconds of the last w_sleep_report() */
static int s_moved_minutes;
static uint32_t s_steps_since_report;

static esp_err_t rd(uint8_t reg, uint8_t *data, size_t n)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, data, n, 50);
}

static esp_err_t wr(uint8_t reg, uint8_t value)
{
    uint8_t d[2] = { reg, value };
    return i2c_master_transmit(s_dev, d, sizeof(d), 50);
}

/* A CTRL9 command: write it, wait for the done bit, acknowledge, wait for the
 * bit to clear. */
static bool command(uint8_t cmd)
{
    if (wr(REG_CTRL9, cmd) != ESP_OK) {
        return false;
    }
    uint8_t st = 0;
    for (int i = 0; i < 100; i++) {
        if (rd(REG_STATUS_INT, &st, 1) == ESP_OK && (st & STATUS_CMD_DONE)) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (!(st & STATUS_CMD_DONE)) {
        return false;
    }
    if (wr(REG_CTRL9, CMD_ACK) != ESP_OK) {
        return false;
    }
    for (int i = 0; i < 100; i++) {
        if (rd(REG_STATUS_INT, &st, 1) == ESP_OK && !(st & STATUS_CMD_DONE)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return false;
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* Changes the rate; the FIFO starts empty. */
static bool run_at(uint8_t ctrl2, uint8_t fifo)
{
    atomic_store(&s_switching, true);
    bool ok = wr(REG_CTRL7, 0) == ESP_OK && wr(REG_CTRL2, ctrl2) == ESP_OK &&
              wr(REG_FIFO_CTRL, fifo) == ESP_OK && command(CMD_RESET_FIFO) &&
              wr(REG_CTRL7, CTRL7_ACCEL) == ESP_OK;
    vTaskDelay(pdMS_TO_TICKS(100));   /* two samples at the slowest rate */
    atomic_store(&s_switching, false);
    w_pedo_reset();
    s_read_at = now_ms();
    return ok;
}

static bool run_counting(void)
{
    return s_rate < N_RATES ? run_at(RATES[s_rate].ctrl2, FIFO_STREAM_128) : run_at(CTRL2_4G_21HZ, FIFO_OFF);
}

static bool configure(void)
{
    if (wr(REG_RESET, 0xb0) != ESP_OK) {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(30));
    return wr(REG_CTRL1, CTRL1_AUTO_INC) == ESP_OK && wr(REG_CTRL8, CTRL8_HANDSHAKE) == ESP_OK && run_counting();
}

/* Empties the FIFO into s_fifo. The number of samples, -1 on an error. */
static int fetch(void)
{
    uint8_t d[2];
    if (rd(REG_FIFO_COUNT, d, sizeof(d)) != ESP_OK) {
        return -1;
    }
    int n = (d[0] | ((d[1] & 3) << 8)) * 2 / SAMPLE_BYTES;   /* counted in 16-bit words */
    if (n > FIFO_SAMPLES) {
        n = FIFO_SAMPLES;
    }
    if (n == 0) {
        return 0;
    }
    bool ok = command(CMD_REQ_FIFO);
    for (int at = 0; ok && at < n * SAMPLE_BYTES; at += CHUNK) {
        const int left = n * SAMPLE_BYTES - at;
        ok = rd(REG_FIFO_DATA, s_fifo + at, (size_t)(left < CHUNK ? left : CHUNK)) == ESP_OK;
    }
    /* Out of read mode whatever happened, or it would never fill again. */
    if (wr(REG_FIFO_CTRL, FIFO_STREAM_128) != ESP_OK) {
        ok = false;
    }
    return ok ? n : -1;
}

static int mg(const uint8_t *d)
{
    return (int16_t)((uint16_t)d[0] | ((uint16_t)d[1] << 8)) * 1000 / 8192;   /* +-4 g: 8192 counts per g */
}

static void tell(int samples)
{
    if (s_told) {
        return;
    }
    s_told = true;
    ESP_LOGI(TAG, "counting steps: chip revision 0x%02x, rate %d, %d samples", s_revision, s_rate, samples);
    w_plat_lock();
    w_log("sys", 12, s_revision, s_rate * 1000 + samples);
    w_plat_unlock();
}

void w_motion_init(void)
{
#if !defined(W_FEAT_STEPS) && !defined(W_FEAT_SLEEP_LOG)
    return;   /* neither feature is built: the chip stays in its reset state */
#endif
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = IMU_ADDR,
        .scl_speed_hz = 400000,
    };
    i2c_master_bus_handle_t bus = muse_watch_i2c();
    uint8_t id = 0;
    if (!bus || i2c_master_bus_add_device(bus, &cfg, &s_dev) != ESP_OK || rd(REG_WHO_AM_I, &id, 1) != ESP_OK ||
        id != WHO_AM_I) {
        ESP_LOGW(TAG, "no motion chip (id 0x%02x): no steps, no sleep log", id);
        return;
    }
    rd(REG_REVISION, &s_revision, 1);
#ifndef W_FEAT_STEPS
    s_rate = N_RATES;   /* CONFIG_WATCH_STEPS off: no FIFO and no extra wakes */
#endif
    s_ok = configure();
    if (!s_ok) {
        ESP_LOGW(TAG, "motion chip would not take its settings");
        return;
    }
    w_plat_lock();
    s_total = s_minute_total = w_state()->steps_chip;
    w_plat_unlock();
    s_moved_at = now_ms();
}

bool w_motion_ok(void)
{
    return s_ok;
}

static int every_ms(void)
{
    w_plat_lock();
    const bool night = w_night_now();
    w_plat_unlock();
    if (night) {
        return NIGHT_EVERY_MS;
    }
    return now_ms() - s_moved_at > STILL_AFTER_MS ? STILL_EVERY_MS : RATES[s_rate].every_ms;
}

int w_motion_next_s(void)
{
    if (!s_ok || s_rate >= N_RATES) {
        return 60;
    }
    const int64_t left = s_read_at + every_ms() - now_ms();
    return left <= SLACK_MS ? 1 : (int)((left + SLACK_MS) / 1000);
}

void w_motion_service(void)
{
    if (!s_ok) {
        return;
    }
    const uint32_t asked = atomic_load(&s_maze_at);
    const bool maze = asked != 0 && (uint32_t)now_ms() - asked < MAZE_MS;
    if (maze != s_maze) {
        s_maze = maze;
        if (maze ? !run_at(CTRL2_4G_62HZ, FIFO_OFF) : !run_counting()) {
            ESP_LOGW(TAG, "rate change failed");
        }
        return;
    }
    if (maze || s_rate >= N_RATES) {
        return;
    }
    const int64_t since = now_ms() - s_read_at;
    if (since < every_ms() - SLACK_MS) {
        return;
    }
    const int n = fetch();
    s_read_at = now_ms();
    if (n < 10) {
        /* At least 50 were due. */
        w_pedo_reset();
        if (++s_empty >= TRIES) {
            s_empty = 0;
            s_rate++;
            ESP_LOGW(TAG, "no samples: trying rate %d", s_rate);
            if (s_rate >= N_RATES) {
                tell(n < 0 ? 0 : n);
            }
            run_counting();
        }
        return;
    }
    s_empty = 0;
    tell(n);
    const int dt = RATES[s_rate].dt_ms;
    if (n >= FIFO_SAMPLES) {
        w_pedo_reset();   /* older samples were lost: a gap */
    }
    int lo[3] = { INT32_MAX, INT32_MAX, INT32_MAX }, hi[3] = { INT32_MIN, INT32_MIN, INT32_MIN };
    uint32_t steps = 0;
    for (int i = 0; i < n; i++) {
        int v[3];
        for (int a = 0; a < 3; a++) {
            v[a] = mg(&s_fifo[i * SAMPLE_BYTES + 2 * a]);
            lo[a] = v[a] < lo[a] ? v[a] : lo[a];
            hi[a] = v[a] > hi[a] ? v[a] : hi[a];
        }
        steps += (uint32_t)w_pedo_sample(v[0], v[1], v[2], dt);
    }
    if (hi[0] - lo[0] > STILL_MG || hi[1] - lo[1] > STILL_MG || hi[2] - lo[2] > STILL_MG) {
        s_moved_at = s_read_at;
    }
    s_total += steps;
#ifdef W_FEAT_STEPS
    if (steps > 0 && w_screen_is_on()) {
        /* She may be looking. In the dark the minute's report will do. */
        w_plat_lock();
        w_steps_report(s_total);
        w_plat_unlock();
    }
#endif
}

/* The three axes now, in thousandths of g, for the tilt maze (LVGL task, 30
 * times a second while it is played; the bus driver takes its own lock). One
 * read is six bytes at 400 kHz, a quarter of a millisecond. While the plat
 * task changes the rate the last good reading is given again. Which axis
 * points where is found by the game, not assumed here. */
bool w_motion_axes(int out[3])
{
    static int last[3];
    static bool have;
    uint8_t d[6];
    if (!s_ok) {
        return false;
    }
    const uint32_t now = (uint32_t)now_ms();
    atomic_store(&s_maze_at, now != 0 ? now : 1);
    if (!have || !atomic_load(&s_switching)) {
        if (rd(REG_AX_L, d, sizeof(d)) != ESP_OK) {
            return false;
        }
        if (!have || !atomic_load(&s_switching)) {
            for (int i = 0; i < 3; i++) {
                last[i] = mg(&d[2 * i]);
            }
            have = true;
        }
    }
    for (int i = 0; i < 3; i++) {
        out[i] = last[i];
    }
    return true;
}

void w_motion_minute(void)
{
    if (!s_ok) {
        return;
    }
    const uint32_t delta = s_total - s_minute_total;
    s_minute_total = s_total;

    /* Gravity's direction, to tell a still wrist from a moving one. */
    uint8_t d[6];
    bool moved_now = false;
    if (rd(REG_AX_L, d, sizeof(d)) == ESP_OK) {
        int16_t axes[3];
        int change = 0;
        for (int i = 0; i < 3; i++) {
            axes[i] = (int16_t)((uint16_t)d[2 * i] | ((uint16_t)d[2 * i + 1] << 8));
            change += abs(axes[i] - s_axes[i]);
            s_axes[i] = axes[i];
        }
        moved_now = s_have_axes && change > MOVE_LSB;
        s_have_axes = true;
    }

    w_plat_lock();
#ifdef W_FEAT_STEPS
    w_steps_report(s_total);
    w_steps_minute(delta);
#endif
#ifdef W_FEAT_SLEEP_LOG
    int64_t now = w_clock_valid() ? w_clock_utc() : 0;
    if (now > 0 && w_night_now() && !w_battery_on_usb()) {
        if (s_report_at == 0 || now < s_report_at) {
            /* The night's first reading: nothing to compare with yet. */
            s_report_at = now;
            s_moved_minutes = 0;
            s_steps_since_report = 0;
        } else {
            s_moved_minutes += moved_now ? 1 : 0;
            s_steps_since_report += delta;
            if (now - s_report_at >= REPORT_EVERY_S) {
                w_sleep_report(s_steps_since_report >= MOVED_STEPS || s_moved_minutes >= MOVED_MINUTES);
                s_report_at = now;
                s_moved_minutes = 0;
                s_steps_since_report = 0;
            }
        }
    } else {
        s_report_at = 0;
    }
#else
    (void)moved_now;
    (void)delta;
    (void)s_report_at;
    (void)s_moved_minutes;
    (void)s_steps_since_report;
#endif
    w_plat_unlock();
}

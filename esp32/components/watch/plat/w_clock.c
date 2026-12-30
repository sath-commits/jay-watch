/* SPDX-License-Identifier: Apache-2.0 */
/* Wall time. The PCF85063 RTC chip (I2C 0x51, the same bus as the PMU) keeps
 * UTC across restarts and deep sleep. It is read once at start-up; after
 * that the time is that reading plus the chip's own microsecond timer, which
 * keeps counting through light sleep. Every sync brings the server's time:
 * it replaces the reading and is written back to the RTC chip.
 *
 * The offset from UTC and the next daylight-saving change come from the sync
 * too. They are kept in NVS ("clk"), so local time is right after a restart
 * with no network. Until the first sync the offset is CONFIG_WATCH_TZ_OFFSET_MIN.
 *
 * If the RTC chip lost power (its oscillator-stop flag) or holds nonsense,
 * the time is 0, "never set", which is what the protocol and the model
 * expect: reminders wait and the first sync sets it.
 *
 * Unverified: the chip was never read on the board (register map from NXP's
 * data sheet), nor that a battery-backed supply keeps it running while the
 * watch is off. */
#include <string.h>

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "muse_watch.h"
#include "w_plat.h"

static const char *TAG = "w_clock";

#define RTC_ADDR 0x51
#define REG_CONTROL_1 0x00
#define REG_SECONDS 0x04
#define CTRL1_STOP 0x20
#define CTRL1_12H 0x02
#define SECONDS_OS 0x80       /* oscillator stopped: the time is not to be trusted */
#define UTC_MIN 1767225600LL  /* 2026-01-01: anything earlier is a chip that was never set */
#define UTC_MAX 4102444800LL  /* 2100-01-01: the chip's two-digit year ends there */

typedef struct {
    int32_t off_s;
    int32_t dst_off_s;
    int64_t dst_at;
} clk_blob_t;

static i2c_master_dev_handle_t s_dev;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t s_base_utc;    /* UTC seconds at s_base_us; 0 when never set */
static int64_t s_base_us;
static bool s_rtc_valid;
static clk_blob_t s_saved;
static bool s_have_saved;

static int bcd(uint8_t v)
{
    return (v >> 4) * 10 + (v & 0x0f);
}

static uint8_t to_bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static bool bcd_ok(uint8_t v)
{
    return (v >> 4) <= 9 && (v & 0x0f) <= 9;
}

static bool rtc_read(int64_t *utc)
{
    uint8_t reg = REG_SECONDS, d[7];
    if (!s_dev || i2c_master_transmit_receive(s_dev, &reg, 1, d, sizeof(d), 50) != ESP_OK) {
        ESP_LOGW(TAG, "RTC chip did not answer");
        return false;
    }
    if (d[0] & SECONDS_OS) {
        ESP_LOGW(TAG, "RTC chip lost power: time not set");
        return false;
    }
    uint8_t sec = d[0] & 0x7f, min = d[1] & 0x7f, hour = d[2] & 0x3f, day = d[3] & 0x3f, mon = d[5] & 0x1f;
    if (!bcd_ok(sec) || !bcd_ok(min) || !bcd_ok(hour) || !bcd_ok(day) || !bcd_ok(mon) || !bcd_ok(d[6])) {
        return false;
    }
    int s = bcd(sec), m = bcd(min), h = bcd(hour), dd = bcd(day), mm = bcd(mon), yy = 2000 + bcd(d[6]);
    if (s > 59 || m > 59 || h > 23 || dd < 1 || dd > 31 || mm < 1 || mm > 12) {
        return false;
    }
    uint32_t ymd = (uint32_t)(yy * 10000 + mm * 100 + dd);
    int64_t t = w_time_to_epoch(ymd, h * 60 + m, 0) + s;
    if (t < UTC_MIN || t >= UTC_MAX) {
        return false;
    }
    *utc = t;
    return true;
}

static void rtc_write(int64_t utc)
{
    if (!s_dev || utc < UTC_MIN || utc >= UTC_MAX) {
        return;
    }
    w_time_t t;
    w_time_from_epoch(utc, 0, &t);
    uint8_t d[8] = {
        REG_SECONDS,
        to_bcd(t.sec),            /* writing the seconds clears the oscillator-stop flag */
        to_bcd(t.min),
        to_bcd(t.hour),
        to_bcd(t.day),
        (uint8_t)((t.wday + 1) % 7),   /* the chip counts from Sunday */
        to_bcd(t.month),
        to_bcd(t.year % 100),
    };
    if (i2c_master_transmit(s_dev, d, sizeof(d), 50) != ESP_OK) {
        ESP_LOGW(TAG, "RTC chip write failed");
    }
}

void w_rtc_init(void)
{
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = RTC_ADDR,
        .scl_speed_hz = 400000,
    };
    i2c_master_bus_handle_t bus = muse_watch_i2c();
    if (!bus || i2c_master_bus_add_device(bus, &cfg, &s_dev) != ESP_OK) {
        s_dev = NULL;
        ESP_LOGW(TAG, "no RTC chip");
    }
    if (s_dev) {
        /* Running, 24-hour. The other bits (crystal load) stay as found. */
        uint8_t reg = REG_CONTROL_1, c1 = 0;
        if (i2c_master_transmit_receive(s_dev, &reg, 1, &c1, 1, 50) == ESP_OK && (c1 & (CTRL1_STOP | CTRL1_12H))) {
            uint8_t w[2] = { REG_CONTROL_1, (uint8_t)(c1 & ~(CTRL1_STOP | CTRL1_12H)) };
            i2c_master_transmit(s_dev, w, sizeof(w), 50);
        }
    }

    int32_t off = CONFIG_WATCH_TZ_OFFSET_MIN * 60;
    s_have_saved = w_store_get_blob("clk", &s_saved, sizeof(s_saved));
    if (s_have_saved) {
        off = s_saved.off_s;
    }

    int64_t utc = 0;
    s_rtc_valid = rtc_read(&utc);
    if (s_rtc_valid) {
        s_base_utc = utc;
        s_base_us = esp_timer_get_time();
    }
    /* Before any other task of ours runs: no lock needed. utc 0 leaves the
     * model's clock "not set", but with the right offset for when it is. */
    w_clock_set(utc, off);
    if (s_have_saved && s_saved.dst_at > 0) {
        w_clock_set_dst(s_saved.dst_at, s_saved.dst_off_s);
    }
    ESP_LOGI(TAG, "time %s, offset %d min%s", s_rtc_valid ? "from the RTC chip" : "not set",
             (int)(off / 60), s_have_saved ? "" : " (build default)");
}

int64_t w_rtc_utc(void)
{
    portENTER_CRITICAL(&s_mux);
    int64_t base = s_base_utc, at = s_base_us;
    portEXIT_CRITICAL(&s_mux);
    if (base == 0) {
        return 0;
    }
    return base + (esp_timer_get_time() - at) / 1000000;
}

bool w_rtc_valid(void)
{
    return s_rtc_valid;
}

void w_rtc_adopt(int64_t utc, int32_t off_s, int64_t dst_at, int32_t dst_off_s)
{
    if (utc < UTC_MIN) {
        return;
    }
    int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_mux);
    s_base_utc = utc;
    s_base_us = now_us;
    portEXIT_CRITICAL(&s_mux);
    rtc_write(utc);
    s_rtc_valid = s_dev != NULL;

    clk_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.off_s = off_s;
    blob.dst_at = dst_at > 0 ? dst_at : 0;
    blob.dst_off_s = dst_at > 0 ? dst_off_s : 0;
    if (!s_have_saved || memcmp(&blob, &s_saved, sizeof(blob)) != 0) {
        if (w_store_set_blob("clk", &blob, sizeof(blob))) {
            s_saved = blob;
            s_have_saved = true;
        }
    }
}

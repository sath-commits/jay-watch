/* SPDX-License-Identifier: Apache-2.0 */
/* Firmware updates from the family server. The SDK's own update path
 * (CONFIG_HOMEHUB_OTA_ENABLED, Muse's firmware for the stock gadget) is off in
 * the watch build, and main/app.c's "connected within 300 s" rule is skipped:
 * the watch's firmware comes only from GET /v1/fw/watch-206/<ver>.bin, and it
 * proves itself by the watch's own test.
 *
 * The rules:
 *   1. Ask once a day: one sync a day carries "ota":1, and the server's
 *      answer may offer a version. The offer is remembered (NVS). On the
 *      charger ask too, once, half a minute after it goes on, at night as
 *      well: that is when an update can go in.
 *   2. Install only on the charger with the battery above 50 %. The offer
 *      waits for that; w_ota_service() starts a session when it holds.
 *   3. Download into the other slot and check everything before switching:
 *      the image is for this watch (project name jay-watch), it is the
 *      version offered, its size and SHA-256 are what the server said, and
 *      ESP-IDF's own check passes (image checksum and the RSA signature every
 *      build of this SDK carries). Only then is it made the next to start.
 *   4. Restart at a quiet moment: screen off, no timer running, nothing
 *      sounding, no reminder or alarm about to.
 *   5. The new firmware is on trial. It must start the screen, read the touch
 *      controller, join Wi-Fi and finish one sync within
 *      CONFIG_WATCH_OTA_SELFTEST_MINUTES. If it does, it is kept ("sys" 2).
 *      If not, the watch restarts into the version before ("sys" 3 from
 *      there), and that version is not tried again for a week. A firmware
 *      that crashes before the verdict is rolled back by the bootloader.
 *
 * Seen on the watch: updates installed and kept (0.1.3, 0.1.4), and one
 * rolled back by a forced trial failure (0.1.6, see >watch_ota_fail). Not
 * seen: a trial failing by itself on a real fault, and a crash before the
 * verdict. */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "muse_state.h"
#include "muse_watch.h"
#include "psa/crypto.h"
#include "w_plat.h"

static const char *TAG = "w_ota";

#define PROJECT "jay-watch"
#define HEAD_BYTES (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))
#define TRIAL_S (CONFIG_WATCH_OTA_SELFTEST_MINUTES * 60)
#define TRIAL_SYNC_EVERY_S 60
#define INSTALL_RETRY_S 1800
#define BAD_FOR_S (7 * 24 * 3600)
#define QUIET_DARK_S 20
#define MIN_BATTERY 50
#define PLUGGED_ASK_S 30              /* on the charger this long: ask */
#define PLUGGED_RETRY_S 1800          /* no answer: again */
#define PLUGGED_GAP_S 600             /* on and off the charger: not each time */
#define QUIET_AHEAD_S 90              /* a restart takes some seconds */

typedef struct {
    char ver[16];
    char sha[65];
    uint32_t size;
} offer_t;

typedef struct {
    char ver[16];
    int64_t at;      /* UTC seconds it was rolled back, 1 if the clock was not set */
} bad_t;

static offer_t s_offer;            /* ver[0] == 0: none */
static bad_t s_bad;
static uint32_t s_check_day;       /* yyyymmdd of the last daily check */
static bool s_checked_boot;
static atomic_bool s_trial;
static atomic_bool s_restart;      /* a new firmware is installed: restart when quiet */
static uint32_t s_trial_sync_at;
static uint32_t s_install_try_at;
static atomic_bool s_installing;   /* the download is running */

const char *w_fw_version(void)
{
    return esp_app_get_description()->version;
}

/* "1.2.3" as 1020003; -1 if it is not plain dotted numbers. The last number
 * is the build's run number and keeps growing, so it gets four digits: with
 * two, build 100 would have been refused by every watch for good. */
static int ver_num(const char *v)
{
    int part[3] = { 0, 0, 0 }, i = 0;
    bool digit = false;
    for (; *v; v++) {
        if (*v >= '0' && *v <= '9') {
            part[i] = part[i] * 10 + (*v - '0');
            digit = true;
            if (part[i] > (i == 2 ? 9999 : 99)) {
                return -1;
            }
        } else if (*v == '.' && digit && i < 2) {
            i++;
            digit = false;
        } else {
            return -1;
        }
    }
    return digit && i == 2 ? part[0] * 1000000 + part[1] * 10000 + part[2] : -1;
}

static void offer_clear(void)
{
    if (s_offer.ver[0]) {
        memset(&s_offer, 0, sizeof(s_offer));
        w_store_set_blob("ota_offer", &s_offer, sizeof(s_offer));
    }
}

static bool charger_ok(void)
{
    int pct = 0;
    w_battery(&pct, NULL, NULL);
    return w_battery_on_usb() && pct > MIN_BATTERY;
}

/* ---- start-up ----------------------------------------------------------------- */

void w_ota_boot(void)
{
    if (!w_store_get_blob("ota_offer", &s_offer, sizeof(s_offer))) {
        memset(&s_offer, 0, sizeof(s_offer));
    }
    s_offer.ver[sizeof(s_offer.ver) - 1] = '\0';
    s_offer.sha[sizeof(s_offer.sha) - 1] = '\0';
    if (!w_store_get_blob("ota_bad", &s_bad, sizeof(s_bad))) {
        memset(&s_bad, 0, sizeof(s_bad));
    }
    s_bad.ver[sizeof(s_bad.ver) - 1] = '\0';
    w_store_get_blob("ota_day", &s_check_day, sizeof(s_check_day));

    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (running && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "firmware %s is on trial for %d minutes", w_fw_version(), TRIAL_S / 60);
        atomic_store(&s_trial, true);
        w_power_hold(true);   /* no deep sleep before the verdict */
    }

    /* A version that failed its trial sits in the other slot, marked invalid.
     * Say so once, and remember not to take it again for a while. */
    const esp_partition_t *invalid = esp_ota_get_last_invalid_partition();
    esp_app_desc_t desc;
    if (invalid && esp_ota_get_partition_description(invalid, &desc) == ESP_OK) {
        desc.version[sizeof(desc.version) - 1] = '\0';
        if (strncmp(desc.version, s_bad.ver, sizeof(s_bad.ver)) != 0) {
            int64_t utc = w_rtc_utc();
            memset(&s_bad, 0, sizeof(s_bad));
            strlcpy(s_bad.ver, desc.version, sizeof(s_bad.ver));
            s_bad.at = utc > 0 ? utc : 1;
            w_store_set_blob("ota_bad", &s_bad, sizeof(s_bad));
            ESP_LOGW(TAG, "firmware %s failed its trial and was rolled back", s_bad.ver);
            w_plat_lock();
            w_log("sys", 3, ver_num(s_bad.ver), 0);
            w_plat_unlock();
        }
        if (strcmp(s_offer.ver, s_bad.ver) == 0) {
            offer_clear();
        }
    }
    if (s_offer.ver[0] && ver_num(s_offer.ver) <= ver_num(w_fw_version())) {
        offer_clear();   /* already running it */
    }
}

bool w_ota_on_trial(void)
{
    return atomic_load(&s_trial);
}

/* ---- the daily ask -------------------------------------------------------------- */

static uint32_t today(void)
{
    w_time_t t;
    w_plat_lock();
    bool valid = w_clock_valid();
    w_clock_now(&t);
    w_plat_unlock();
    return valid ? t.ymd : 0;
}

bool w_ota_check_due(void)
{
    uint32_t day = today();
    return day == 0 ? !s_checked_boot : day != s_check_day;
}

void w_ota_check_now(void)
{
    s_checked_boot = false;
    s_check_day = 0;
    w_store_set_blob("ota_day", &s_check_day, sizeof(s_check_day));
}

void w_ota_checked(void)
{
    uint32_t day = today();
    s_checked_boot = true;
    if (day != 0 && day != s_check_day) {
        s_check_day = day;
        w_store_set_blob("ota_day", &s_check_day, sizeof(s_check_day));
    }
}

void w_ota_offer(const char *ver, uint32_t size, const char *sha_hex)
{
    int offered = ver_num(ver), mine = ver_num(w_fw_version());
    if (offered < 0 || offered <= mine || strlen(sha_hex) != 64 || size == 0) {
        return;
    }
    if (strcmp(ver, s_bad.ver) == 0) {
        int64_t utc = w_rtc_utc();
        if (utc <= 0 || s_bad.at <= 1 || utc - s_bad.at < BAD_FOR_S) {
            ESP_LOGI(TAG, "firmware %s failed here before: not taking it yet", ver);
            return;
        }
    }
    if (strcmp(ver, s_offer.ver) == 0 && strcmp(sha_hex, s_offer.sha) == 0 && size == s_offer.size) {
        return;
    }
    memset(&s_offer, 0, sizeof(s_offer));
    strlcpy(s_offer.ver, ver, sizeof(s_offer.ver));
    strlcpy(s_offer.sha, sha_hex, sizeof(s_offer.sha));
    s_offer.size = size;
    w_store_set_blob("ota_offer", &s_offer, sizeof(s_offer));
    ESP_LOGI(TAG, "firmware %s is offered (%u bytes): it installs on the charger", ver, (unsigned)size);
}

/* ---- download and install -------------------------------------------------------- */

typedef struct {
    const esp_partition_t *part;
    esp_ota_handle_t handle;
    bool begun, failed;
    psa_hash_operation_t hash;
    uint8_t head[HEAD_BYTES];
    size_t head_n;
    size_t got;
    const char *why;
} dl_t;

static bool head_ok(dl_t *d)
{
    const esp_image_header_t *image = (const esp_image_header_t *)d->head;
    esp_app_desc_t desc;
    memcpy(&desc, d->head + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof(desc));
    desc.version[sizeof(desc.version) - 1] = '\0';
    desc.project_name[sizeof(desc.project_name) - 1] = '\0';
    if (image->magic != ESP_IMAGE_HEADER_MAGIC || desc.magic_word != ESP_APP_DESC_MAGIC_WORD) {
        d->why = "not a firmware image";
        return false;
    }
    if (strcmp(desc.project_name, PROJECT) != 0) {
        d->why = "not this watch's firmware";
        return false;
    }
    if (strcmp(desc.version, s_offer.ver) != 0) {
        d->why = "not the version offered";
        return false;
    }
    return true;
}

static bool dl_write(dl_t *d, const uint8_t *data, size_t n)
{
    if (psa_hash_update(&d->hash, data, n) != PSA_SUCCESS || esp_ota_write(d->handle, data, n) != ESP_OK) {
        d->why = "flash write failed";
        return false;
    }
    return true;
}

static bool dl_sink(void *arg, const uint8_t *data, size_t n)
{
    dl_t *d = arg;
    if (d->failed) {
        return false;
    }
    d->got += n;
    if (d->got > s_offer.size || d->got > d->part->size) {
        d->why = "larger than offered";
        d->failed = true;
        return false;
    }
    if (!d->begun) {
        /* Nothing is erased until the first bytes say this is our firmware. */
        size_t take = HEAD_BYTES - d->head_n;
        take = take > n ? n : take;
        memcpy(d->head + d->head_n, data, take);
        d->head_n += take;
        data += take;
        n -= take;
        if (d->head_n < HEAD_BYTES) {
            return true;
        }
        if (!head_ok(d)) {
            d->failed = true;
            return false;
        }
        if (esp_ota_begin(d->part, OTA_WITH_SEQUENTIAL_WRITES, &d->handle) != ESP_OK) {
            d->why = "the update slot would not open";
            d->failed = true;
            return false;
        }
        d->begun = true;
        if (!dl_write(d, d->head, HEAD_BYTES)) {
            d->failed = true;
            return false;
        }
    }
    if (n > 0 && !dl_write(d, data, n)) {
        d->failed = true;
        return false;
    }
    return true;
}

static bool install(void)
{
    dl_t *d = w_big_alloc(sizeof(*d));
    if (!d) {
        return false;
    }
    memset(d, 0, sizeof(*d));
    d->hash = psa_hash_operation_init();
    d->part = esp_ota_get_next_update_partition(NULL);
    bool ok = false;
    if (!d->part || s_offer.size > d->part->size) {
        d->why = "no slot it fits";
    } else if (psa_hash_setup(&d->hash, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        d->why = "no hash";
    } else {
        char path[64];
        snprintf(path, sizeof(path), "/v1/fw/watch-206/%s.bin", s_offer.ver);
        ESP_LOGI(TAG, "downloading firmware %s", s_offer.ver);
        int status = w_net_request("GET", path, NULL, NULL, 0, dl_sink, d, NULL);
        uint8_t digest[32];
        char hex[65];
        size_t digest_n = 0;
        if (status != 200) {
            d->why = d->why ? d->why : "download failed";
        } else if (d->failed) {
            d->why = d->why ? d->why : "refused";
        } else if (!d->begun || d->got != s_offer.size) {
            d->why = "not the size offered";
        } else if (psa_hash_finish(&d->hash, digest, sizeof(digest), &digest_n) != PSA_SUCCESS || digest_n != 32) {
            d->why = "no hash";
        } else {
            for (int i = 0; i < 32; i++) {
                snprintf(hex + 2 * i, 3, "%02x", digest[i]);
            }
            if (strcasecmp(hex, s_offer.sha) != 0) {
                d->why = "SHA-256 does not match";
            } else {
                d->begun = false;   /* esp_ota_end() frees the handle either way */
                if (esp_ota_end(d->handle) != ESP_OK) {
                    d->why = "the image did not verify";
                } else if (esp_ota_set_boot_partition(d->part) != ESP_OK) {
                    d->why = "could not switch slots";
                } else {
                    ok = true;
                }
            }
        }
    }
    psa_hash_abort(&d->hash);
    if (d->begun) {
        esp_ota_abort(d->handle);
    }
    if (ok) {
        ESP_LOGI(TAG, "firmware %s is in place (%u bytes): restarting when quiet", s_offer.ver, (unsigned)d->got);
    } else {
        ESP_LOGW(TAG, "firmware %s not installed: %s", s_offer.ver, d->why ? d->why : "?");
    }
    w_big_free(d);
    return ok;
}

void w_ota_run(void)
{
    if (!s_offer.ver[0] || atomic_load(&s_restart) || atomic_load(&s_trial) || !charger_ok()) {
        return;
    }
    s_install_try_at = w_plat_uptime_s();
    atomic_store(&s_installing, true);
    if (install()) {
        atomic_store(&s_restart, true);
    }
    atomic_store(&s_installing, false);
}

/* For the settings screen (the LVGL task). The offer is written by the net
 * task; a version read while it changes is at worst a garbled line for one
 * second. */
void w_ota_status(char *msg, size_t n)
{
    char ver[sizeof(s_offer.ver)];
    memcpy(ver, s_offer.ver, sizeof(ver));
    ver[sizeof(ver) - 1] = 0;
    if (atomic_load(&s_trial)) {
        snprintf(msg, n, "Testing %s", w_fw_version());
    } else if (atomic_load(&s_restart)) {
        snprintf(msg, n, "Installed. Restarts with the screen off");
    } else if (atomic_load(&s_installing)) {
        snprintf(msg, n, "Downloading %s...", ver);
    } else if (ver[0]) {
        snprintf(msg, n, charger_ok() ? "%s found, installing soon" : "%s found: put it on the charger", ver);
    } else if (n) {
        msg[0] = 0;
    }
}

/* ---- the plat task's round -------------------------------------------------------- */

static bool quiet_now(void)
{
    w_plat_lock();
    bool timer = w_timer()->active == 1;
    int next = w_next_wake_s();
    w_plat_unlock();
    if (next > 0 && next < QUIET_AHEAD_S) {
        return false;   /* the wake-up alarm must not land in the restart */
    }
    return !w_screen_is_on() && w_screen_dark_s() >= QUIET_DARK_S && !timer && !w_sound_busy() && !w_buzz_busy() &&
           !w_vm_recording() && w_net_sync_state() != W_SYNC_BUSY && muse_state_mode(NULL) == MUSE_MODE_IDLE;
}

/* On the charger the watch asks by itself. Only asked while it is plugged in,
 * from a round that runs anyway, so it costs the battery nothing. */
static void ask_on_charger(uint32_t now)
{
    static bool plugged, asked;
    static uint32_t since, asked_at;
    if (w_battery_on_usb() != plugged) {
        plugged = !plugged;
        since = now;
    }
    if (!plugged || now - since < PLUGGED_ASK_S || w_net_sync_state() == W_SYNC_BUSY) {
        return;
    }
    if (asked) {
        const bool anew = since > asked_at;
        if (!anew && !w_ota_check_due()) {
            return;   /* answered: once each time it is plugged in */
        }
        if (now - asked_at < (anew ? PLUGGED_GAP_S : PLUGGED_RETRY_S)) {
            return;
        }
    }
    asked = true;
    asked_at = now;
    s_checked_boot = false;
    s_check_day = 0;
    w_net_sync_now();
}

void w_ota_service(void)
{
    uint32_t now = w_plat_uptime_s();
    if (atomic_load(&s_trial)) {
        bool screen = w_plat_ui_started();
        bool touch = muse_watch_touch_ok();
        bool wifi = w_net_wifi_seen();
        bool synced = w_net_synced_once();
        /* A developer asked this trial to fail (>watch_ota_fail=1), to see
         * the way back work. The flag is used once. */
        uint8_t fail = 0;
        bool forced = w_store_get_blob("ota_fail", &fail, sizeof(fail)) && fail;
        if (forced) {
            fail = 0;
            w_store_set_blob("ota_fail", &fail, sizeof(fail));
            ESP_LOGW(TAG, "this trial was asked to fail");
        }
        if (screen && touch && wifi && synced && !forced) {
            if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                ESP_LOGI(TAG, "firmware %s passed its trial: kept", w_fw_version());
                atomic_store(&s_trial, false);
                w_power_hold(false);
                offer_clear();
                w_plat_lock();
                w_log("sys", 2, ver_num(w_fw_version()), 0);
                w_plat_unlock();
            }
        } else if (forced || now >= TRIAL_S) {
            ESP_LOGE(TAG, "firmware %s failed its trial (screen %d, touch %d, Wi-Fi %d, sync %d): going back",
                     w_fw_version(), screen, touch, wifi, synced);
            w_store_save_now();
            esp_ota_mark_app_invalid_rollback_and_reboot();
            atomic_store(&s_trial, false);   /* only reached if there is nothing to go back to */
            w_power_hold(false);
        } else if (now >= s_trial_sync_at) {
            s_trial_sync_at = now + TRIAL_SYNC_EVERY_S;
            w_net_sync_now();
        }
        return;
    }
    if (atomic_load(&s_restart)) {
        if (quiet_now()) {
            atomic_store(&s_restart, false);   /* ask once */
            w_power_restart("firmware update");
        }
        return;
    }
    ask_on_charger(now);
    if (s_offer.ver[0] && charger_ok() && w_net_sync_state() != W_SYNC_BUSY &&
        (s_install_try_at == 0 || now - s_install_try_at >= INSTALL_RETRY_S) && now >= 60) {
        s_install_try_at = now;
        w_net_sync_now();   /* the session ends with w_ota_run() */
    }
}

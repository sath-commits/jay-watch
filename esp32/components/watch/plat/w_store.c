/* SPDX-License-Identifier: Apache-2.0 */
/* Flash. Two places:
 *
 *   NVS, namespace "watch": the few small things that must survive a
 *   file-system format: the server key and URL, the clock offset, the
 *   update bookkeeping. Rarely written, so the SDK's pairing data in the same
 *   48 KB partition is not worn by us.
 *
 *   LittleFS on the "files" partition (4 MB), mounted at /w: the model's
 *   state, the event log, the config and words as the server sent them, voice
 *   messages and word pictures. The watch takes the whole partition (the SDK
 *   uses it only for WebAssembly apps, which a watch build does not have) and
 *   formats it if it will not mount. Without it the watch still runs: state
 *   then goes to NVS and the rest is not kept.
 *
 * Files are written under a temporary name and renamed, so a reset mid-write
 * leaves the old one. State is saved when the model says it changed, at most
 * every STATE_EVERY_S; the log when it changed, at most every LOG_EVERY_S;
 * both at once before a restart or deep sleep.
 *
 * Flash is touched only from tasks whose stack is in internal RAM (boot,
 * plat, net, console): never the LVGL task, never the voice task.
 *
 * Unverified: nothing here ran on the board; the partition's use, the
 * format on a failed mount and the save timings are untested. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_littlefs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "w_plat.h"

static const char *TAG = "w_store";

#define NVS_SPACE "watch"
#define FS_LABEL "files"
#define STATE_FILE W_FS "/state.bin"
#define LOG_FILE W_FS "/log.bin"
#define CFG_FILE W_FS "/cfg.json"
#define WORDS_FILE W_FS "/words.json"
#define STATE_EVERY_S 20
#define LOG_EVERY_S 60
#define JSON_MAX (48 * 1024)

static nvs_handle_t s_nvs;
static bool s_nvs_ok;
static bool s_files_ok;
static SemaphoreHandle_t s_io;       /* one saver at a time */
static uint32_t s_state_at, s_log_at;
static uint32_t s_log_seq, s_log_count;   /* the log as last saved */
static bool s_log_known;

void w_store_init(void)
{
    s_io = xSemaphoreCreateMutex();
    s_nvs_ok = nvs_open(NVS_SPACE, NVS_READWRITE, &s_nvs) == ESP_OK;
    if (!s_nvs_ok) {
        ESP_LOGE(TAG, "NVS would not open: settings will not be kept");
    }
    const esp_vfs_littlefs_conf_t conf = {
        .base_path = W_FS,
        .partition_label = FS_LABEL,
        .format_if_mount_failed = true,
    };
    esp_err_t err = esp_vfs_littlefs_register(&conf);
    s_files_ok = err == ESP_OK;
    if (!s_files_ok) {
        ESP_LOGE(TAG, "the \"%s\" partition would not mount (%s): no voice messages, pictures or saved log",
                 FS_LABEL, esp_err_to_name(err));
        return;
    }
    mkdir(W_FS "/vm", 0775);
    mkdir(W_FS "/out", 0775);
    mkdir(W_FS "/pic", 0775);
    size_t total = 0, used = 0;
    esp_littlefs_info(FS_LABEL, &total, &used);
    ESP_LOGI(TAG, "files: %u of %u KB used", (unsigned)(used / 1024), (unsigned)(total / 1024));
}

bool w_store_files_ok(void)
{
    return s_files_ok;
}

/* ---- NVS ------------------------------------------------------------------ */

bool w_store_get_str(const char *key, char *out, size_t n)
{
    if (n) {
        out[0] = '\0';
    }
    size_t len = n;
    return s_nvs_ok && nvs_get_str(s_nvs, key, out, &len) == ESP_OK;
}

bool w_store_set_str(const char *key, const char *value)
{
    if (!s_nvs_ok) {
        return false;
    }
    esp_err_t err = value && value[0] ? nvs_set_str(s_nvs, key, value) : nvs_erase_key(s_nvs, key);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    return err == ESP_OK && nvs_commit(s_nvs) == ESP_OK;
}

bool w_store_get_blob(const char *key, void *out, size_t n)
{
    size_t len = n;
    return s_nvs_ok && nvs_get_blob(s_nvs, key, out, &len) == ESP_OK && len == n;
}

bool w_store_set_blob(const char *key, const void *data, size_t n)
{
    return s_nvs_ok && nvs_set_blob(s_nvs, key, data, n) == ESP_OK && nvs_commit(s_nvs) == ESP_OK;
}

/* ---- files ---------------------------------------------------------------- */

bool w_store_write_file(const char *path, const void *data, size_t n)
{
    if (!s_files_ok) {
        return false;
    }
    char tmp[80];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) {
        return false;
    }
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        ESP_LOGW(TAG, "can't write %s (%d)", path, errno);
        return false;
    }
    bool ok = n == 0 || fwrite(data, 1, n, f) == n;
    ok = fflush(f) == 0 && ok;
    ok = fsync(fileno(f)) == 0 && ok;
    ok = fclose(f) == 0 && ok;
    if (ok) {
        ok = rename(tmp, path) == 0;
    }
    if (!ok) {
        ESP_LOGW(TAG, "write of %s failed (%d)", path, errno);
        unlink(tmp);
    }
    return ok;
}

void *w_store_read_file(const char *path, size_t *n, size_t max)
{
    *n = 0;
    struct stat st;
    if (!s_files_ok || stat(path, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size > max) {
        return NULL;
    }
    size_t size = (size_t)st.st_size;
    uint8_t *buf = w_big_alloc(size + 1);
    if (!buf) {
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    size_t got = f ? fread(buf, 1, size, f) : 0;
    if (f) {
        fclose(f);
    }
    if (got != size) {
        w_big_free(buf);
        return NULL;
    }
    buf[size] = 0;
    *n = size;
    return buf;
}

/* ---- the model ------------------------------------------------------------- */

void w_store_restore(void)
{
    size_t n = 0;
    /* State: the file, else the NVS copy a watch without a file system keeps. */
    uint8_t *state = w_store_read_file(STATE_FILE, &n, W_STATE_BLOB_SIZE);
    bool have = state && w_state_load(state, n);
    w_big_free(state);
    if (!have) {
        state = w_big_alloc(W_STATE_BLOB_SIZE);
        if (state && w_store_get_blob("state", state, W_STATE_BLOB_SIZE)) {
            have = w_state_load(state, W_STATE_BLOB_SIZE);
        }
        w_big_free(state);
    }
    if (!have) {
        w_state_reset();
    }

    uint8_t *log = w_store_read_file(LOG_FILE, &n, W_LOG_BLOB_MAX);
    bool have_log = log && w_log_load(log, n);
    w_big_free(log);

    char *cfg = w_store_read_file(CFG_FILE, &n, JSON_MAX);
    bool have_cfg = cfg && w_cfg_set_json(cfg, n);
    w_big_free(cfg);

    char *words = w_store_read_file(WORDS_FILE, &n, JSON_MAX);
    bool have_words = words && w_words_parse(words, n);
    w_big_free(words);

    s_log_seq = w_log_first_seq();
    s_log_count = w_log_count();
    s_log_known = true;
    w_state_clear_dirty();
    ESP_LOGI(TAG, "restored: state %s, log %s (%u events), config %s, words %s", have ? "yes" : "new",
             have_log ? "yes" : "none", (unsigned)w_log_count(), have_cfg ? "yes" : "built in",
             have_words ? "yes" : "none");
}

static void save_state(void)
{
    uint8_t *buf = w_big_alloc(W_STATE_BLOB_SIZE);
    if (!buf) {
        return;
    }
    w_plat_lock();
    size_t n = w_state_save(buf, W_STATE_BLOB_SIZE);
    w_state_clear_dirty();
    w_plat_unlock();
    bool ok = n > 0 && (s_files_ok ? w_store_write_file(STATE_FILE, buf, n) : w_store_set_blob("state", buf, n));
    w_big_free(buf);
    if (!ok) {
        /* Try again at the next round rather than lose the change. */
        w_plat_lock();
        w_state_mark_dirty();
        w_plat_unlock();
    }
}

static void save_log(void)
{
    if (!s_files_ok) {
        return;
    }
    uint8_t *buf = w_big_alloc(W_LOG_BLOB_MAX);
    if (!buf) {
        return;
    }
    w_plat_lock();
    size_t n = w_log_save(buf, W_LOG_BLOB_MAX);
    uint32_t seq = w_log_first_seq(), count = w_log_count();
    w_plat_unlock();
    if (n > 0 && w_store_write_file(LOG_FILE, buf, n)) {
        s_log_seq = seq;
        s_log_count = count;
    }
    w_big_free(buf);
}

void w_store_service(bool force)
{
    if (!s_io) {
        return;
    }
    uint32_t now = w_plat_uptime_s();
    w_plat_lock();
    bool state_dirty = w_state_dirty();
    bool log_changed = s_log_known && (w_log_first_seq() != s_log_seq || w_log_count() != s_log_count);
    w_plat_unlock();
    bool do_state = state_dirty && (force || now - s_state_at >= STATE_EVERY_S);
    bool do_log = log_changed && (force || now - s_log_at >= LOG_EVERY_S);
    if (!do_state && !do_log) {
        return;
    }
    xSemaphoreTake(s_io, portMAX_DELAY);
    if (do_state) {
        s_state_at = now;
        save_state();
    }
    if (do_log) {
        s_log_at = now;
        save_log();
    }
    xSemaphoreGive(s_io);
}

void w_store_save_now(void)
{
    w_store_service(true);
}

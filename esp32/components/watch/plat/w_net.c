/* SPDX-License-Identifier: Apache-2.0 */
/* The radio and the sync with the family server (docs/protocol.md).
 *
 * One session does everything that needs the network, on a task that exists
 * only for that session (net_task):
 *   radio_up()            make sure Wi-Fi is joined (it is the SDK's)
 *   sync                  w_sync_build() -> POST /v1/sync -> w_sync_apply()
 *   pictures, messages    fetch the new words' pictures and voice messages
 *   upload                send recorded voice messages
 *   update                w_ota_run(): install an offered firmware
 * muse_watch_wants_wifi() is the one place that decides when Wi-Fi is on.
 *
 * When: every CONFIG_WATCH_SYNC_MINUTES while w_sync_allowed_now() (not at
 * night, not in school quiet hours); at once when the UI asks (Messages was
 * opened, a message was recorded) or when the log holds an urgent event (a
 * ticket, a missed deadline). A failed try waits 60 minutes, whatever asked,
 * except the UI's own ask.
 *
 * Wi-Fi itself is the SDK's: its input task asks muse_watch_wants_wifi() and
 * joins or leaves ("nap"). On USB power it stays joined.
 *
 * HTTPS only, checked against ESP-IDF's certificate bundle. The key goes in
 * the X-Watch-Key header. Neither the key nor any request or response body is
 * ever logged: only status codes and sizes.
 *
 * Unverified: no request was ever made from the board. Timeouts, the nap
 * hand-over with the SDK's input task and the stack size (TLS runs on this
 * task) are from reading, not from a run. */
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "muse_battery.h"
#include "muse_input.h"
#include "muse_link.h"
#include "muse_state.h"
#include "muse_watch.h"
#include "muse_wifi.h"
#include "w_plat.h"

static const char *TAG = "w_net";

#define TASK_STACK 9216
#define PERIOD_S (CONFIG_WATCH_SYNC_MINUTES * 60)
#define RETRY_S 3600             /* after a failed try */
#define ASK_GAP_S 20             /* the UI's asks, at most this often */
#define FIRST_S 25               /* after start-up: Wi-Fi needs a moment */
#define JOIN_WAIT_MS 20000
#define HTTP_TIMEOUT_MS 15000
#define REQ_MAX (32 * 1024)      /* the whole log fits: 600 events of about 30 bytes */
#define RESP_MAX (64 * 1024)
#define URL_MAX 128
#define KEY_MAX 96

/* When the last good sync was, kept through deep sleep so a wake does not
 * sync again before its time. */
static RTC_DATA_ATTR uint32_t s_last_sync_utc;

static SemaphoreHandle_t s_cfg_lock;
static char s_url[URL_MAX];
static char s_key[KEY_MAX];

static atomic_int s_state = W_SYNC_IDLE;
static atomic_bool s_asked;        /* the UI wants a sync */
static atomic_bool s_running;
static atomic_bool s_synced_once;
static atomic_bool s_wifi_seen;
static uint32_t s_due_at;          /* uptime seconds of the next scheduled sync */
static uint32_t s_urgent_at;       /* earliest next try for an urgent event */
static uint32_t s_asked_at;
static bool s_tried;
static int s_fails;                /* failed syncs since the last good one */
static uint32_t s_radio_ms;        /* session time since the last good one */
static uint32_t s_awake_mark;      /* w_screen_awake_s() at the last good one */

/* ---- server address and key ------------------------------------------------ */

void w_net_reload_server(void)
{
    char url[URL_MAX], key[KEY_MAX];
    if (!w_store_get_str("url", url, sizeof(url)) || url[0] == '\0') {
        strlcpy(url, CONFIG_WATCH_SERVER_URL, sizeof(url));
    }
    if (!w_store_get_str("key", key, sizeof(key))) {
        key[0] = '\0';
    }
    size_t n = strlen(url);
    while (n > 0 && url[n - 1] == '/') {
        url[--n] = '\0';
    }
    bool https = strncmp(url, "https://", 8) == 0;
#if CONFIG_WATCH_DEV_ALLOW_HTTP
    https = https || strncmp(url, "http://", 7) == 0;
#endif
    if (n > 0 && !https) {
        ESP_LOGW(TAG, "the server URL must start with https://");
        url[0] = '\0';
    }
    xSemaphoreTake(s_cfg_lock, portMAX_DELAY);
    strlcpy(s_url, url, sizeof(s_url));
    strlcpy(s_key, key, sizeof(s_key));
    xSemaphoreGive(s_cfg_lock);
    ESP_LOGI(TAG, "server %s, key %s (%u characters)", url[0] ? "set" : "not set", key[0] ? "set" : "not set",
             (unsigned)strlen(key));
    volatile char *wipe = key;
    for (size_t i = 0; i < sizeof(key); i++) {
        wipe[i] = 0;
    }
}

bool w_net_have_server(void)
{
    xSemaphoreTake(s_cfg_lock, portMAX_DELAY);
    bool have = s_url[0] != '\0' && s_key[0] != '\0';
    xSemaphoreGive(s_cfg_lock);
    return have;
}

/* ---- HTTP ------------------------------------------------------------------- */

static esp_http_client_handle_t s_client;   /* one connection for a session */
static bool s_client_used;
static struct {
    w_net_sink_t sink;
    void *arg;
    int64_t got;
    bool refused;   /* the sink said stop */
} s_rx;

static esp_err_t on_http(esp_http_client_event_t *evt)
{
    if (evt->event_id != HTTP_EVENT_ON_DATA || evt->data_len <= 0) {
        return ESP_OK;
    }
    if (esp_http_client_get_status_code(evt->client) != 200) {
        return ESP_OK;   /* an error page is of no use to anyone */
    }
    s_rx.got += evt->data_len;
    if (s_rx.sink && !s_rx.refused && !s_rx.sink(s_rx.arg, evt->data, (size_t)evt->data_len)) {
        s_rx.refused = true;
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void http_end(void)
{
    if (s_client) {
        esp_http_client_cleanup(s_client);
        s_client = NULL;
    }
    s_client_used = false;
}

static bool http_begin(const char *url)
{
    if (s_client) {
        return esp_http_client_set_url(s_client, url) == ESP_OK;
    }
    const esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = HTTP_TIMEOUT_MS,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = on_http,
        .buffer_size = 2048,
        .buffer_size_tx = 1024,
        .keep_alive_enable = true,
        .disable_auto_redirect = true,
    };
    s_client = esp_http_client_init(&cfg);
    s_client_used = false;
    if (!s_client) {
        return false;
    }
    char key[KEY_MAX];
    xSemaphoreTake(s_cfg_lock, portMAX_DELAY);
    strlcpy(key, s_key, sizeof(key));
    xSemaphoreGive(s_cfg_lock);
    esp_err_t err = esp_http_client_set_header(s_client, "X-Watch-Key", key);
    volatile char *wipe = key;
    for (size_t i = 0; i < sizeof(key); i++) {
        wipe[i] = 0;
    }
    return err == ESP_OK;
}

int w_net_request(const char *method, const char *path, const char *ctype, const void *body, size_t body_len,
                  w_net_sink_t sink, void *arg, int64_t *total)
{
    char url[URL_MAX + 96];
    xSemaphoreTake(s_cfg_lock, portMAX_DELAY);
    int n = snprintf(url, sizeof(url), "%s%s", s_url, path);
    bool have = s_url[0] != '\0' && s_key[0] != '\0';
    xSemaphoreGive(s_cfg_lock);
    if (!have || n >= (int)sizeof(url)) {
        return -1;
    }
    bool post = strcmp(method, "POST") == 0;
    /* A kept-alive connection the server has since closed fails at once: one
     * more try on a new connection, but only if nothing was received. */
    for (int attempt = 0; attempt < 2; attempt++) {
        bool reused = s_client_used;
        if (!http_begin(url)) {
            http_end();
            return -1;
        }
        esp_http_client_set_method(s_client, post ? HTTP_METHOD_POST : HTTP_METHOD_GET);
        if (ctype) {
            esp_http_client_set_header(s_client, "Content-Type", ctype);
        } else {
            esp_http_client_delete_header(s_client, "Content-Type");
        }
        esp_http_client_set_post_field(s_client, post ? (const char *)body : NULL, post ? (int)body_len : 0);
        s_rx.sink = sink;
        s_rx.arg = arg;
        s_rx.got = 0;
        s_rx.refused = false;
        esp_err_t err = esp_http_client_perform(s_client);
        int status = err == ESP_OK ? esp_http_client_get_status_code(s_client) : -1;
        if (total) {
            *total = s_rx.got;
        }
        if (err == ESP_OK) {
            s_client_used = true;
            if (status != 200) {
                ESP_LOGW(TAG, "%s %.24s: HTTP %d", method, path, status);
            }
            return status;
        }
        http_end();   /* the connection is in an unknown state */
        if (!reused || s_rx.got > 0 || s_rx.refused) {
            ESP_LOGW(TAG, "%s %.24s failed (%s)", method, path, esp_err_to_name(err));
            return -1;
        }
    }
    return -1;
}

/* ---- the radio -------------------------------------------------------------- */

/* Makes sure Wi-Fi is joined. *join_ms is how long that took, 0 if it was
 * already. False when there is no network to be had. */
static bool radio_up(int *join_ms)
{
    *join_ms = 0;
    if (muse_wifi_connected()) {
        atomic_store(&s_wifi_seen, true);
        return true;
    }
    muse_wifi_status_t st;
    muse_wifi_status(&st);
    if (st.state == MUSE_WIFI_OFF || st.state == MUSE_WIFI_NO_NETWORK) {
        return false;   /* Wi-Fi is switched off, or was never set up */
    }
    muse_input_kick();   /* s_running is set: the input task sees Wi-Fi is wanted (below) */
    int64_t t0 = esp_timer_get_time();
    for (int waited = 0; waited < JOIN_WAIT_MS; waited += 200) {
        if (muse_wifi_connected()) {
            *join_ms = (int)((esp_timer_get_time() - t0) / 1000);
            atomic_store(&s_wifi_seen, true);
            return true;
        }
        if (waited >= 4000) {
            muse_wifi_status(&st);
            if (st.state == MUSE_WIFI_NOT_NEARBY || st.state == MUSE_WIFI_FAILED) {
                break;   /* not at home: no use waiting the rest */
            }
        }
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    return false;
}

/* Wi-Fi on battery is on for a sync, for Muse and for the phone's setup, and
 * otherwise off. Muse: from a press of BOOT, so it joins while she talks, and
 * for two minutes after a turn, since a late answer lights the screen. */
#define PRESS_S 20
#define TURN_S 120
#define START_S 180

static atomic_uint s_muse_until;   /* uptime seconds */

void w_net_muse_soon(void)
{
    w_net_want_wifi(PRESS_S);
}

void w_net_want_wifi(int seconds)
{
    unsigned until = w_plat_uptime_s() + (unsigned)seconds;
    if (until > atomic_load(&s_muse_until)) {
        atomic_store(&s_muse_until, until);
    }
}

bool muse_watch_wants_wifi(void)
{
    uint32_t now = w_plat_uptime_s();
    int mode = muse_state_mode(NULL);
    if (mode == MUSE_MODE_LISTENING || mode == MUSE_MODE_THINKING || mode == MUSE_MODE_SPEAKING) {
        atomic_store(&s_muse_until, now + TURN_S);
    }
    return now < START_S || atomic_load(&s_running) || now < atomic_load(&s_muse_until) ||
           muse_link_state() == MUSE_LINK_CONFIRM;
}

/* ---- one session ------------------------------------------------------------ */

typedef struct {
    char *buf;
    size_t len;
    bool overflow;
} resp_t;

static bool resp_sink(void *arg, const uint8_t *data, size_t n)
{
    resp_t *r = arg;
    if (n > RESP_MAX - r->len) {
        r->overflow = true;
        return false;
    }
    memcpy(r->buf + r->len, data, n);
    r->len += n;
    return true;
}

static void keep_json(const char *json, size_t len, const char *key, const char *path)
{
    w_json_t doc = { json, json + len }, val;
    if (w_json_find(&doc, key, &val) && val.end > val.p) {
        w_store_write_file(path, val.p, (size_t)(val.end - val.p));
    }
}

/* What the light sleeps were like, to find what cuts them short: how many ended
 * on something other than the clock (a pin, the console), and how many of the
 * rest were under 0.1 s, under 0.9 s, under 1.1 s, and longer. */
enum { SL_EVENT, SL_BLINK, SL_SHORT, SL_SECOND, SL_LONG, SL_KINDS };
static uint32_t s_sleep_kind[SL_KINDS];

/* The idle task, on every wake, in a critical section. */
static esp_err_t IRAM_ATTR on_wake(int64_t slept_us, void *arg)
{
    (void)arg;
    if (slept_us > 0) {
        s_sleep_kind[esp_sleep_get_wakeup_causes() & ~(uint32_t)BIT(ESP_SLEEP_WAKEUP_TIMER) ? SL_EVENT
                     : slept_us < 100000                                                    ? SL_BLINK
                     : slept_us < 900000                                                    ? SL_SHORT
                     : slept_us < 1100000                                                   ? SL_SECOND
                                                                                            : SL_LONG]++;
    }
    return ESP_OK;
}

/* What the watch did on battery since it left the charger, from the SDK's
 * meter (muse_battery.h), for the server's log: how long, the gauge, how much
 * of it the screen was off and the chip really slept, and what held it awake.
 * Then the time since the last note by itself, which a day's average hides,
 * the kinds of sleep in that time (above), whether the CPU powers down in it,
 * and the free internal RAM in KB: now, its largest block, the lowest ever. */
static void power_note(char *out, size_t n)
{
    static muse_battery_t b;
    muse_battery_read(&b);
    if (!b.started || b.secs < 600) {
        out[0] = '\0';
        return;
    }
    snprintf(out, n, "%d min %d-%d%% dark %d idle %d slept %d busy %d wakes/h %d by %s", (int)(b.secs / 60),
             b.pct_start, b.pct_now, b.screen_off_pm / 10, b.resting_pm / 10, b.slept_pm / 10, b.busy_pm / 10,
             (int)((int64_t)b.sleeps * 3600 / b.secs), b.awake);

    static int64_t was_secs, was_sleeps;
    const int64_t secs = b.secs - was_secs, sleeps = (int64_t)b.sleeps - was_sleeps;
    size_t at = strlen(out);
    if (was_secs > 0 && secs >= 60 && sleeps >= 0) {
        at += (size_t)snprintf(out + at, n - at, "; last %d min %d/h", (int)(secs / 60), (int)(sleeps * 3600 / secs));
        at = at < n ? at : n - 1;
    }
    was_secs = b.secs;
    was_sleeps = b.sleeps;
    static uint32_t was_kind[SL_KINDS];
    uint32_t k[SL_KINDS];
    for (int i = 0; i < SL_KINDS; i++) {
        uint32_t now = s_sleep_kind[i];
        k[i] = now - was_kind[i];
        was_kind[i] = now;
    }
    at += (size_t)snprintf(out + at, n - at, " %u/%u/%u/%u/%u pd%d", (unsigned)k[0], (unsigned)k[1], (unsigned)k[2],
                           (unsigned)k[3], (unsigned)k[4], muse_input_cpu_pd());
    at = at < n ? at : n - 1;
    snprintf(out + at, n - at, "; ram %u %u %u", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

static bool sync_once(int join_ms)
{
    char *req = w_big_alloc(REQ_MAX);
    resp_t resp = { .buf = w_big_alloc(RESP_MAX + 1) };
    bool ok = false;
    if (!req || !resp.buf) {
        goto out;
    }
    int pct = 0, mv = 0, bat = 0;
    w_battery(&pct, &mv, &bat);
    bool ota_check = w_ota_check_due();
    w_sync_req_t r = { .fw = w_fw_version(), .bat_mv = mv, .bat_pct = pct, .bat_state = bat, .ota_check = ota_check };

    uint32_t awake = w_screen_awake_s();
    char power[200];
    power_note(power, sizeof(power));   /* a few ms: before the lock */
    r.power = power;
    w_plat_lock();
    /* What the server draws the battery picture from ("sys", docs/protocol.md). */
    if (s_fails > 0) {
        w_log("sys", 4, s_fails, 0);
    }
    if (join_ms > 0) {
        w_log("sys", 5, join_ms, 0);
    }
    w_log("sys", 6, (int32_t)(awake - s_awake_mark), 0);
    w_log("sys", 7, (int32_t)(s_radio_ms / 1000), 0);
    size_t len = w_sync_build(&r, req, REQ_MAX);
    w_plat_unlock();
    if (len == 0) {
        goto out;
    }

    int status = w_net_request("POST", "/v1/sync", "application/json", req, len, resp_sink, &resp, NULL);
    if (status != 200 || resp.overflow) {
        if (status == 401) {
            ESP_LOGW(TAG, "the server did not accept the key");
        }
        goto out;
    }
    resp.buf[resp.len] = '\0';

    w_sync_result_t res;
    int64_t utc, dst_at = 0;
    int32_t off, dst_off = 0;
    w_plat_lock();
    w_sync_apply(resp.buf, resp.len, &res);
    utc = w_clock_utc();
    off = w_clock_off();
    w_clock_get_dst(&dst_at, &dst_off);
    w_plat_unlock();
    if (!res.ok) {
        ESP_LOGW(TAG, "the server's answer was not a sync response (%u bytes)", (unsigned)resp.len);
        goto out;
    }
    ok = true;
    w_rtc_adopt(utc, off, dst_at, dst_off);
    if (res.cfg_changed) {
        keep_json(resp.buf, resp.len, "cfg", W_FS "/cfg.json");
    }
    if (res.words_changed) {
        keep_json(resp.buf, resp.len, "words", W_FS "/words.json");
    }
    ESP_LOGI(TAG, "synced: %u bytes up, %u down%s%s, %d new message%s", (unsigned)len, (unsigned)resp.len,
             res.cfg_changed ? ", new config" : "", res.words_changed ? ", new words" : "", res.n_msgs,
             res.n_msgs == 1 ? "" : "s");
    w_plat_ui_refresh();
    if (ota_check) {
        w_ota_checked();
    }
    if (res.ota) {
        w_ota_offer(res.ota_ver, res.ota_size, res.ota_sha);
    }
    /* The buffers go back before the fetches, which take their own. */
    w_big_free(req);
    w_big_free(resp.buf);
    req = NULL;
    resp.buf = NULL;

    w_pics_load(true);
    for (int i = 0; i < res.n_msgs; i++) {
        if (!w_vm_fetch(res.msgs[i].id, res.msgs[i].from, res.msgs[i].t, res.msgs[i].s, res.msgs[i].n)) {
            break;   /* in order, or the ones after would hide this one for good */
        }
    }
out:
    w_big_free(req);
    w_big_free(resp.buf);
    return ok;
}

static void net_task(void *arg)
{
    (void)arg;
    atomic_store(&s_state, W_SYNC_BUSY);
    w_plat_ui_refresh();
    w_power_hold(true);
    int64_t t0 = esp_timer_get_time();
    int join_ms = 0;
    bool ok = false;
    if (radio_up(&join_ms)) {
        ok = sync_once(join_ms);
        if (ok) {
            w_vm_upload_pending();
            w_ota_run();
        }
    } else {
        ESP_LOGI(TAG, "no Wi-Fi here: next try in %d minutes", RETRY_S / 60);
    }
    http_end();
    s_radio_ms += (uint32_t)((esp_timer_get_time() - t0) / 1000);

    uint32_t now = w_plat_uptime_s();
    if (ok) {
        s_fails = 0;
        s_radio_ms = 0;
        s_awake_mark = w_screen_awake_s();
        s_due_at = now + PERIOD_S;
        s_urgent_at = now;
        int64_t utc = w_rtc_utc();
        s_last_sync_utc = utc > 0 ? (uint32_t)utc : 0;
        atomic_store(&s_synced_once, true);
    } else {
        s_fails++;
        s_due_at = now + RETRY_S;
        s_urgent_at = now + RETRY_S;
    }
    atomic_store(&s_state, ok ? W_SYNC_OK : W_SYNC_FAIL);
    w_plat_ui_refresh();
    w_power_hold(false);
    atomic_store(&s_running, false);
    muse_input_kick();   /* the radio may go */
    w_plat_kick();
    vTaskDelete(NULL);
}

/* ---- when ------------------------------------------------------------------- */

void w_net_init(void)
{
    s_cfg_lock = xSemaphoreCreateMutex();
    w_net_reload_server();
    s_due_at = FIRST_S;
    s_urgent_at = FIRST_S;
    /* After a deep sleep: the sync is due when it would have been. */
    int64_t utc = w_rtc_utc();
    if (s_last_sync_utc != 0 && utc > (int64_t)s_last_sync_utc) {
        int64_t since = utc - (int64_t)s_last_sync_utc;
        if (since < PERIOD_S) {
            s_due_at = (uint32_t)(PERIOD_S - since) + FIRST_S;
        }
    }
}

void w_net_sync_now(void)
{
    atomic_store(&s_asked, true);
    w_plat_kick();
}

int w_net_sync_state(void)
{
    return atomic_load(&s_state);
}

uint32_t w_net_last_sync(void)
{
    return s_last_sync_utc;
}

bool w_net_synced_once(void)
{
    return atomic_load(&s_synced_once);
}

bool w_net_wifi_seen(void)
{
    if (muse_wifi_connected()) {
        atomic_store(&s_wifi_seen, true);
    }
    return atomic_load(&s_wifi_seen);
}

int w_net_next_sync_s(void)
{
    uint32_t now = w_plat_uptime_s();
    if (!s_cfg_lock || !w_net_have_server()) {
        return 3600;
    }
    return s_due_at > now ? (int)(s_due_at - now) : 0;
}

void w_net_service(void)
{
    if (!s_cfg_lock || atomic_load(&s_running) || !w_net_have_server()) {
        return;
    }
    uint32_t now = w_plat_uptime_s();
    bool start = false;
    if (atomic_load(&s_asked)) {
        /* The UI's own ask: now, but not in a tight loop. */
        if (!s_tried || now - s_asked_at >= ASK_GAP_S) {
            atomic_store(&s_asked, false);
            s_asked_at = now;
            start = true;
        }
    }
    if (!start) {
        w_plat_lock();
        bool urgent = w_log_urgent();
        bool allowed = w_sync_allowed_now();
        w_plat_unlock();
        start = (urgent && now >= s_urgent_at) || (allowed && now >= s_due_at);
    }
    if (!start) {
        return;
    }
    if (!s_tried) {
        esp_pm_sleep_cbs_register_config_t cbs = { .exit_cb = on_wake };
        esp_pm_light_sleep_register_cbs(&cbs);
    }
    s_tried = true;
    atomic_store(&s_running, true);
    if (xTaskCreate(net_task, "w_net", TASK_STACK, NULL, 4, NULL) != pdPASS) {
        ESP_LOGW(TAG, "no memory for a sync");
        atomic_store(&s_running, false);
        atomic_store(&s_state, W_SYNC_FAIL);
        s_due_at = now + 300;
        s_urgent_at = now + 300;
    }
}

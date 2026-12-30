/* SPDX-License-Identifier: Apache-2.0 */
/* Adding a Wi-Fi network from the watch (ui/scr_wifi.c). The SDK's keeper
 * task (main/muse_glue.c) scans, saves and joins; this asks it and reads how
 * it went. LVGL task only.
 *
 * Wi-Fi is wanted only while the list is open or a join runs, so none of this
 * costs anything the rest of the day. No Bluetooth. Passwords are never
 * logged.
 *
 * Unverified: written from reading the SDK, not run on the board. */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "muse_link.h"
#include "muse_settings.h"
#include "muse_wifi.h"
#include "w_plat.h"

static const char *TAG = "w_wifi";

#define LIST_HOLD_S 10          /* asked again each second while the list shows */
#define JOIN_MAX_S 70           /* one join is 20 s, and it may wait out a scan first */
#define SCAN_GIVE_UP_US (25LL * 1000 * 1000)
#define APS 20

static bool s_want_scan;        /* a scan was asked for and its results are not in */
static uint32_t s_gen_was;
static int64_t s_scan_us;

static int s_state = W_WIFI_IDLE;
static char s_ssid[MUSE_SSID_MAX + 1];
static bool s_was_saved;
static int64_t s_join_us;
static char s_why[48];

static bool is_saved(const char *ssid, int *count)
{
    static muse_wifi_saved_t saved[MUSE_WIFI_SAVED_MAX];
    int n = muse_wifi_saved(saved, MUSE_WIFI_SAVED_MAX);
    bool hit = false;
    for (int i = 0; i < n; i++) {
        hit = hit || strcmp(saved[i].ssid, ssid) == 0;
    }
    if (count) {
        *count = n;
    }
    return hit;
}

static int add(w_wifi_t *out, int n, int max, const char *ssid, int rssi, bool saved, bool on)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(out[i].ssid, ssid) == 0) {
            return n;
        }
    }
    if (n >= max || !ssid[0]) {
        return n;
    }
    snprintf(out[n].ssid, sizeof(out[n].ssid), "%s", ssid);
    out[n].rssi = (int8_t)rssi;
    out[n].saved = saved;
    out[n].on = on;
    return n + 1;
}

int w_wifi_list(w_wifi_t *out, int max, bool fresh, bool *busy)
{
    static muse_wifi_ap_t aps[APS];
    static muse_wifi_saved_t saved[MUSE_WIFI_SAVED_MAX];
    muse_wifi_status_t st;
    uint32_t gen = 0;

    w_net_want_wifi(LIST_HOLD_S);
    int n_ap = muse_wifi_scan_results(aps, APS, &gen);
    if (fresh) {
        s_want_scan = true;
        s_gen_was = gen;
        s_scan_us = esp_timer_get_time();
    }
    if (s_want_scan) {
        if (gen != s_gen_was || esp_timer_get_time() - s_scan_us > SCAN_GIVE_UP_US) {
            s_want_scan = false;
        } else if (!muse_wifi_scanning()) {
            muse_wifi_scan();   /* refused while it joins, so asked until it runs */
        }
    }
    *busy = s_want_scan;

    int n = 0;
    muse_wifi_status(&st);
    if (st.state == MUSE_WIFI_CONNECTED) {
        n = add(out, n, max, st.ssid, st.rssi ? st.rssi : -1, true, true);
    }
    if (s_want_scan) {
        return n;   /* the last scan may be from another house */
    }
    int n_saved = muse_wifi_saved(saved, MUSE_WIFI_SAVED_MAX);
    /* Room is kept for every saved one, so each can be forgotten. */
    for (int i = 0; i < n_ap && n < max - n_saved; i++) {
        /* No open networks: they mostly want a login page, and the watch
         * would go on joining every one with that name. */
        if (aps[i].secure) {
            n = add(out, n, max, aps[i].ssid, aps[i].rssi ? aps[i].rssi : -1, is_saved(aps[i].ssid, NULL), false);
        }
    }
    for (int i = 0; i < n_saved; i++) {
        n = add(out, n, max, saved[i].ssid, 0, true, false);
    }
    return n;
}

bool w_wifi_join(const char *ssid, const char *pass)
{
    int count = 0;
    s_was_saved = is_saved(ssid, &count);
    /* The SDK would push out the oldest, which could be home. */
    if (!s_was_saved && count >= MUSE_WIFI_SAVED_MAX) {
        return false;
    }
    snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
    s_why[0] = '\0';
    s_join_us = esp_timer_get_time();
    s_want_scan = false;
    w_net_want_wifi(JOIN_MAX_S);
    if (!muse_settings_wifi_on()) {
        muse_settings_set_wifi_on(true);
    }
    s_state = muse_link_wifi_set(ssid, pass) ? W_WIFI_BUSY : W_WIFI_FAIL;
    return true;
}

/* From the UI's service loop too, so a join she walked away from still ends. */
void w_wifi_service(void)
{
    if (s_state != W_WIFI_BUSY) {
        return;
    }
    muse_wifi_status_t st;
    muse_wifi_status(&st);
    if (st.state == MUSE_WIFI_CONNECTED && strcmp(st.ssid, s_ssid) == 0) {
        ESP_LOGI(TAG, "joined the new network");
        s_state = W_WIFI_OK;
        return;
    }
    if (st.state == MUSE_WIFI_FAILED || st.state == MUSE_WIFI_NOT_NEARBY) {
        snprintf(s_why, sizeof(s_why), "%s", st.detail);
        ESP_LOGW(TAG, "couldn't join the new network: %s", s_why);
        s_state = W_WIFI_FAIL;
        /* Or a mistyped password would be tried first at every sync here. */
        if (!s_was_saved) {
            muse_wifi_forget(s_ssid);
        }
    } else if (esp_timer_get_time() - s_join_us > JOIN_MAX_S * 1000000LL) {
        /* It never said no, so it stays saved. */
        snprintf(s_why, sizeof(s_why), "It took too long");
        s_state = W_WIFI_FAIL;
    }
}

int w_wifi_join_state(char *why, size_t n)
{
    w_wifi_service();
    snprintf(why, n, "%s", s_why);
    return s_state;
}

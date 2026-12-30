/* SPDX-License-Identifier: Apache-2.0 */
/* The watch's lines on the serial console, beside the SDK's own (the SDK
 * token is set the same way). A line starts with '>':
 *
 *   >watch_key=<key>     the family server's key (X-Watch-Key), kept in NVS
 *   >watch_key=          forget it
 *   >watch_url=<url>     the server's base URL, https://..., kept in NVS;
 *                        it wins over CONFIG_WATCH_SERVER_URL
 *   >watch_url=          back to the built-in one
 *   >watch               one line of status (memory, screen, sync, clock)
 *   >watch_sync          sync now
 *   >watch_buzz=<0-4>    a vibration pattern, for bring-up
 *   >watch_sound=<1-4>   a sound, for bring-up
 *   >watch_awake=1|0     keep the chip awake so this console survives a dark
 *                        screen (kept in NVS; 0 before measuring the battery)
 *   >watch_ota           ask the server for an update now, not once a day
 *   >watch_ota_fail=1    the next new firmware fails its trial on purpose,
 *                        once, to show the rollback
 *   >watch_tts=<url>     Muse's voice: the TTS server's address, kept in NVS
 *   >watch_tts_key=<key> and its key; either one empty forgets it
 *
 * Answers start with "@watch", as the SDK's do. The key is never echoed or
 * logged, only its length; the SDK wipes the line's buffer after we return.
 *
 * Runs on the SDK's serial console task (muse_serial: a 3.5 KB stack in
 * internal RAM, so NVS is safe here and nothing large goes on the stack).
 *
 * Unverified: never typed at a real console. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "muse_watch.h"
#include "w_dev.h"
#include "w_plat.h"

static const char *TAG = "w_console";

#define KEY_MIN 8
#define KEY_MAX 95
#define URL_MAX 127

static bool printable(const char *s)
{
    for (; *s; s++) {
        if (*s <= ' ' || *s > '~') {
            return false;
        }
    }
    return true;
}

static void answer(const char *what, const char *result)
{
    printf("@%s %s\n", what, result);
    fflush(stdout);
}

bool muse_watch_console(const char *line)
{
    if (strncmp(line, "watch", 5) != 0) {
        return false;
    }
    if (w_dev_console(line)) {
        return true;
    }
    if (line[5] == '\0') {
        enum { STATUS_MAX = 320 };
        char *status = w_big_alloc(STATUS_MAX);
        if (status) {
            w_plat_status(status, STATUS_MAX);
            answer("watch", status);
            w_big_free(status);
        }
        return true;
    }
    if (strncmp(line, "watch_key=", 10) == 0) {
        const char *key = line + 10;
        size_t n = strlen(key);
        if (n != 0 && (n < KEY_MIN || n > KEY_MAX || !printable(key))) {
            answer("watch_key", "error invalid");
            return true;
        }
        if (!w_store_set_str("key", key)) {
            answer("watch_key", "error storage");
            return true;
        }
        ESP_LOGI(TAG, "server key %s (%u characters)", n ? "stored" : "forgotten", (unsigned)n);
        w_net_reload_server();
        answer("watch_key", "ok");
        if (n) {
            w_net_sync_now();
        }
        return true;
    }
    if (strncmp(line, "watch_url=", 10) == 0) {
        const char *url = line + 10;
        size_t n = strlen(url);
        bool scheme = strncmp(url, "https://", 8) == 0;
#if CONFIG_WATCH_DEV_ALLOW_HTTP
        scheme = scheme || strncmp(url, "http://", 7) == 0;
#endif
        if (n != 0 && (n > URL_MAX || !printable(url) || !scheme)) {
            answer("watch_url", "error invalid");
            return true;
        }
        if (!w_store_set_str("url", url)) {
            answer("watch_url", "error storage");
            return true;
        }
        w_net_reload_server();
        answer("watch_url", "ok");
        if (n) {
            w_net_sync_now();
        }
        return true;
    }
    if (strcmp(line, "watch_sync") == 0) {
        w_net_sync_now();
        answer("watch_sync", w_net_have_server() ? "ok" : "error no server or key");
        return true;
    }
    if (strncmp(line, "watch_awake=", 12) == 0) {
        w_power_set_awake(line[12] == '1');
        answer("watch_awake", line[12] == '1' ? "on" : "off");
        return true;
    }
    if (strncmp(line, "watch_ota_fail=", 15) == 0) {
        uint8_t on = line[15] == '1';
        answer("watch_ota_fail", w_store_set_blob("ota_fail", &on, sizeof(on)) ? (on ? "armed" : "off") : "error storage");
        return true;
    }
    if (strcmp(line, "watch_ota") == 0) {
        w_ota_check_now();
        w_net_sync_now();
        answer("watch_ota", w_net_have_server() ? "ok" : "error no server or key");
        return true;
    }
    if (strncmp(line, "watch_tts=", 10) == 0 || strncmp(line, "watch_tts_key=", 14) == 0) {
        bool is_key = line[9] == '_';
        const char *value = line + (is_key ? 14 : 10);
        size_t n = strlen(value);
        bool fine = n == 0 || (printable(value) && (is_key ? n <= KEY_MAX : n <= URL_MAX && strncmp(value, "https://", 8) == 0));
        if (!fine) {
            answer(is_key ? "watch_tts_key" : "watch_tts", "error invalid");
            return true;
        }
        if (!w_tts_set(is_key, value)) {
            answer(is_key ? "watch_tts_key" : "watch_tts", "error storage");
            return true;
        }
        ESP_LOGI(TAG, "TTS %s %s (%u characters)", is_key ? "key" : "address", n ? "stored" : "forgotten", (unsigned)n);
        answer(is_key ? "watch_tts_key" : "watch_tts", "ok");
        return true;
    }
    if (strncmp(line, "watch_buzz=", 11) == 0) {
        w_buzz(atoi(line + 11));
        answer("watch_buzz", "ok");
        return true;
    }
    if (strncmp(line, "watch_sound=", 12) == 0) {
        w_sound(atoi(line + 12));
        answer("watch_sound", "ok");
        return true;
    }
    return false;
}

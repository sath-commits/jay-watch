/* SPDX-License-Identifier: Apache-2.0 */
/* Muse's voice: where the SDK sends a reply's text to be spoken
 * (CONFIG_MUSE_LOCAL_TTS, muse_chat_session.cpp).
 *
 * The address and key of the family's TTS server can be built in
 * (devices/sdkconfig.local-tts, untracked) or sent over the console and kept
 * in NVS (>watch_tts=, >watch_tts_key=). NVS wins. The second way is what
 * lets a firmware built by GitHub, which has no secrets, still speak after an
 * update over the air. Neither value is ever logged. */
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "muse_watch.h"
#include "sdkconfig.h"
#include "w_plat.h"

#define TTS_URL_MAX 128
#define TTS_KEY_MAX 96

#ifndef CONFIG_MUSE_LOCAL_TTS_URL
#define CONFIG_MUSE_LOCAL_TTS_URL ""
#endif
#ifndef CONFIG_MUSE_LOCAL_TTS_KEY
#define CONFIG_MUSE_LOCAL_TTS_KEY ""
#endif

/* Read once; the SDK keeps the pointers for a request's lifetime, so a change
 * over the console takes effect at the next start. */
static char s_url[TTS_URL_MAX];
static char s_key[TTS_KEY_MAX];
static bool s_loaded;

static void load(void)
{
    if (s_loaded) {
        return;
    }
    if (!w_store_get_str("tts_url", s_url, sizeof(s_url)) || s_url[0] == '\0') {
        strlcpy(s_url, CONFIG_MUSE_LOCAL_TTS_URL, sizeof(s_url));
    }
    if (!w_store_get_str("tts_key", s_key, sizeof(s_key)) || s_key[0] == '\0') {
        strlcpy(s_key, CONFIG_MUSE_LOCAL_TTS_KEY, sizeof(s_key));
    }
    s_loaded = true;
}

void w_tts_init(void)
{
    load();
}

const char *muse_watch_tts_url(void)
{
    return s_loaded ? s_url : "";
}

const char *muse_watch_tts_key(void)
{
    return s_loaded ? s_key : "";
}

bool w_tts_set(bool key, const char *value)
{
    return w_store_set_str(key ? "tts_key" : "tts_url", value);
}

bool w_tts_ready(void)
{
    return s_loaded && s_url[0] != '\0';
}

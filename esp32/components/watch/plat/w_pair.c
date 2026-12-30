/* SPDX-License-Identifier: Apache-2.0 */
/* Pairing with the Muse app, which is also how the watch learns its Wi-Fi.
 *
 * The SDK does the pairing (BLE, the confirmation press, storing the
 * network); its own screen showed the prompts. The watch UI has no such
 * screen, so this draws them on LVGL's top layer over whatever is showing:
 *   - the 6-digit code while a phone pairs over BLE,
 *   - "Press BOOT" while the Muse app waits for the confirmation press,
 *   - the gadget's BLE name after a parent taps Wi-Fi in parent settings
 *     (w_port_t.wifi_setup), which turns the SDK's phone setup on.
 * A tap on the prompt hides it. The SDK wakes the screen for the first two.
 *
 * Once paired the watch build does not start BLE at boot (main/app.c), which
 * leaves its 40 KB of internal RAM free; opening phone setup here starts it.
 *
 * Unverified: the whole flow. It was written from muse_input.c's and
 * muse_ui.c's handling of the same states. */
#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "muse_ble.h"
#include "muse_link.h"
#include "muse_settings.h"
#include "muse_wifi.h"
#include "w_plat.h"
#include "w_theme.h"

#define SETUP_SHOW_MS (3 * 60 * 1000)
#define POLL_MS 250

static lv_obj_t *s_panel, *s_label;
static char s_text[96];
static int64_t s_setup_until_us;
static bool s_hidden_by_tap;

void w_pair_setup(void)
{
    /* LVGL task. The setter saves on the SDK's own task and applies itself. */
    muse_settings_set_ble_on(true);
    s_setup_until_us = esp_timer_get_time() + SETUP_SHOW_MS * 1000LL;
    w_net_want_wifi(600);   /* the phone hands over a network and tries it */
    s_hidden_by_tap = false;
}

bool w_pair_wants_boot(void)
{
    return muse_link_state() == MUSE_LINK_CONFIRM;
}

const char *w_pair_wifi_name(void)
{
    static muse_wifi_status_t st;
    muse_wifi_status(&st);
    return st.ssid;
}

static void on_tap(lv_event_t *e)
{
    (void)e;
    s_hidden_by_tap = true;
    s_setup_until_us = 0;
}

static void show(const char *text)
{
    if (!s_panel) {
        s_panel = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(s_panel);
        lv_obj_set_size(s_panel, W_W, W_H);
        lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
        lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_panel, on_tap, LV_EVENT_CLICKED, NULL);
        s_label = lv_label_create(s_panel);
        lv_obj_set_width(s_label, W_CW);
        lv_obj_set_style_text_font(s_label, &w_font_28, 0);
        lv_obj_set_style_text_color(s_label, lv_color_white(), 0);
        lv_obj_set_style_text_align(s_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(s_label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_center(s_label);
        s_text[0] = '\0';
    }
    if (strcmp(s_text, text) != 0) {
        snprintf(s_text, sizeof(s_text), "%s", text);
        lv_label_set_text(s_label, s_text);
        lv_obj_center(s_label);
    }
    lv_display_trigger_activity(NULL);   /* the prompt keeps the screen on */
}

static void hide(void)
{
    if (s_panel) {
        lv_obj_delete(s_panel);
        s_panel = s_label = NULL;
    }
}

void w_pair_service(void)
{
    static int64_t polled_us;
    static int last_kind;
    int64_t now = esp_timer_get_time();
    if (now - polled_us < POLL_MS * 1000LL) {
        return;
    }
    polled_us = now;

    muse_ble_status_t ble;
    muse_ble_status(&ble);
    char text[96];
    int kind = 0;
    if (ble.passkey) {
        kind = 1;
        snprintf(text, sizeof(text), "Phone code\n%06u", (unsigned)ble.passkey);
    } else if (muse_link_state() == MUSE_LINK_CONFIRM) {
        kind = 2;
        snprintf(text, sizeof(text), "Press BOOT\nto pair");
    } else if (s_setup_until_us && now < s_setup_until_us) {
        kind = 3;
        if (ble.name[0]) {
            snprintf(text, sizeof(text), "Open the Muse app\n%s", ble.name);
        } else {
            snprintf(text, sizeof(text), "Open the Muse app");
        }
    }
    if (kind != last_kind) {
        s_hidden_by_tap = false;   /* a new prompt shows even after a tap */
        last_kind = kind;
    }
    if (kind && !s_hidden_by_tap) {
        show(text);
    } else {
        hide();
    }
}

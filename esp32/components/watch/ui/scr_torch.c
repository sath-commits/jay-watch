/* SPDX-License-Identifier: Apache-2.0 */
/* The flashlight: a white screen with the panel at full brightness. It is the
 * hungriest thing the watch can show (every pixel lit, about 150 to 200 mA by
 * a factory test), so it turns itself off after 30 seconds. A tap, a
 * swipe right or either button turns it off sooner. */
#include "w_screens.h"
#include "w_theme.h"

#ifdef W_FEAT_TORCH

#define ON_MS 30000

static lv_timer_t *s_off;

static void leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

static void off_cb(lv_timer_t *t)
{
    lv_timer_pause(t);
    w_ui_back();
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    lv_obj_t *lamp = w_card(root, 0, 0, W_W, W_H, 0);
    lv_obj_set_style_bg_color(lamp, lv_color_white(), 0);
    lv_obj_add_flag(lamp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(lamp, leave, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = w_text(lamp, &w_font_18, 0x8A919C, "Tap to turn off");
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, -W_MY - 14);
    if (w_port() && w_port()->torch)
        w_port()->torch(true);
    s_off = lv_timer_create(off_cb, ON_MS, NULL);
}

static void close(void)
{
    if (s_off) {
        lv_timer_delete(s_off);
        s_off = NULL;
    }
    if (w_port() && w_port()->torch)
        w_port()->torch(false);
}

const w_screen_t w_scr_torch = {.name = "torch", .open = open, .close = close, .flags = W_SCRF_STAY};

#endif

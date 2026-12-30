/* SPDX-License-Identifier: Apache-2.0 */
/* Settings: brightness, volume,
 * quiet mode, Wi-Fi, battery, sync now, check for an update, restart. A tile
 * in Apps opens it, and so does holding both buttons for three seconds (arg
 * 1): only that way does it show "Start fresh", the parents' row that wipes
 * her progress. The lists are still edited in the Sheet. */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

static lv_obj_t *s_seg[3], *s_seg_lbl[3], *s_vol[3], *s_vol_lbl[3], *s_sw, *s_knob, *s_bat, *s_bat_sub, *s_wifi,
    *s_sync, *s_upd, *s_foot;
static lv_timer_t *s_tick;
static lv_obj_t *s_root;
static bool s_asked;   /* she tapped Update: say "up to date" when nothing comes of it */

/* Low, Mid, High. The SDK's own menu goes from 10 to 100. */
static const uint8_t VOL[3] = {40, 70, 100};

static int vol_level(void)
{
    int v = w_port() && w_port()->volume ? w_port()->volume(-1) : VOL[1];
    return v < (VOL[0] + VOL[1]) / 2 ? 0 : v < (VOL[1] + VOL[2]) / 2 ? 1 : 2;
}

static int level(void)
{
    const w_state_t *s = w_state();
    int v = s->brightness == 255 ? w_cfg()->set.brightness : s->brightness;
    return v < 0 ? 0 : v > 2 ? 2 : v;
}

static void paint(void)
{
    int lv = level();
    for (int i = 0; i < 3; i++) {
        lv_obj_set_style_bg_color(s_seg[i], lv_color_hex(i == lv ? W_BLUE : W_CARD2), 0);
        lv_obj_set_style_text_color(s_seg_lbl[i], lv_color_hex(i == lv ? W_INK : W_WHITE), 0);
    }
    int vl = vol_level();
    for (int i = 0; i < 3; i++) {
        lv_obj_set_style_bg_color(s_vol[i], lv_color_hex(i == vl ? W_BLUE : W_CARD2), 0);
        lv_obj_set_style_text_color(s_vol_lbl[i], lv_color_hex(i == vl ? W_INK : W_WHITE), 0);
    }
    bool q = w_state()->quiet_toggle;
    lv_obj_set_style_bg_color(s_sw, lv_color_hex(q ? W_GREEN : W_DIM), 0);
    lv_obj_set_x(s_knob, q ? 30 : 4);
    lv_obj_set_style_bg_color(s_knob, lv_color_hex(q ? 0x0B1220 : W_TEXT2), 0);
}

static void fill(void)
{
    char buf[32];
    int pct = -1, mv = 0, st = W_BAT_USING;
    if (w_port() && w_port()->battery)
        w_port()->battery(&pct, &mv, &st);
    if (pct >= 0)
        snprintf(buf, sizeof(buf), "%d%%", pct);
    else
        snprintf(buf, sizeof(buf), "?");
    lv_label_set_text(s_bat, buf);
    if (st == W_BAT_CHARGING)
        snprintf(buf, sizeof(buf), "Charging");
    else if (st == W_BAT_FULL)
        snprintf(buf, sizeof(buf), "Full");
    else
        snprintf(buf, sizeof(buf), "%d.%02d V", mv / 1000, (mv % 1000) / 10);
    lv_label_set_text(s_bat_sub, buf);
    const char *name = w_port() && w_port()->wifi_name ? w_port()->wifi_name() : "";
    lv_label_set_text(s_wifi, name && name[0] ? name : "Set up");

    /* the last sync, in words */
    int sy = w_port() && w_port()->sync_state ? w_port()->sync_state() : W_SYNC_IDLE;
    uint32_t last = w_port() && w_port()->last_sync ? w_port()->last_sync() : 0;
    int64_t now = w_port() && w_port()->utc ? w_port()->utc() : 0;
    if (sy == W_SYNC_BUSY) {
        snprintf(buf, sizeof(buf), "Syncing...");
    } else if (sy == W_SYNC_FAIL) {
        snprintf(buf, sizeof(buf), "No Wi-Fi or no server");
    } else if (last == 0 || now < (int64_t)last) {
        snprintf(buf, sizeof(buf), "Not yet since it started");
    } else {
        int mins = (int)((now - (int64_t)last) / 60);
        if (mins < 1)
            snprintf(buf, sizeof(buf), "Just now");
        else if (mins < 60)
            snprintf(buf, sizeof(buf), "%d min ago", mins);
        else
            snprintf(buf, sizeof(buf), "%d h %d min ago", mins / 60, mins % 60);
    }
    lv_label_set_text(s_sync, buf);

    char msg[56] = "";
    if (w_port() && w_port()->update)
        w_port()->update(false, msg, sizeof(msg));
    const char *ver = w_port() && w_port()->version ? w_port()->version() : "?";
    if (msg[0])
        lv_label_set_text(s_upd, msg);
    else if (s_asked && sy == W_SYNC_BUSY)
        lv_label_set_text(s_upd, "Checking...");
    else if (s_asked)
        lv_label_set_text_fmt(s_upd, "%s is the newest", ver);
    else
        lv_label_set_text_fmt(s_upd, "This is %s", ver);
}

static void tick(lv_timer_t *t)
{
    (void)t;
    fill();
}

static void bright(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    w_state()->brightness = (uint8_t)v;
    w_state_mark_dirty();
    if (w_port() && w_port()->brightness)
        w_port()->brightness(w_brightness());
    paint();
}

static void quiet(lv_event_t *e)
{
    (void)e;
    w_state_t *s = w_state();
    s->quiet_toggle = !s->quiet_toggle;
    w_state_mark_dirty();
    paint();
}

static void volume(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (w_port() && w_port()->volume)
        w_port()->volume(VOL[i]);
    paint();
    w_ui_sound(W_SND_DONE);   /* so the new level is heard (not in quiet mode) */
}

static void sync(lv_event_t *e)
{
    (void)e;
    if (w_port() && w_port()->sync_now)
        w_port()->sync_now();
    lv_label_set_text(s_sync, "Syncing...");
}

static void update(lv_event_t *e)
{
    (void)e;
    char msg[56];
    s_asked = true;
    if (w_port() && w_port()->update)
        w_port()->update(true, msg, sizeof(msg));
    lv_label_set_text(s_upd, "Checking...");
}

static void restart(lv_event_t *e)
{
    (void)e;
    w_ui_buzz(W_BUZZ_TAP);
    if (w_port() && w_port()->restart)
        w_port()->restart();
}

/* Start fresh: a held row, then a held button. Two holds, so no pocket and no
 * curious finger wipes a month of peanuts. */
static lv_obj_t *s_ask;

static void fresh_cancel(lv_event_t *e)
{
    (void)e;
    if (s_ask) {
        lv_obj_delete(s_ask);
        s_ask = NULL;
    }
}

static void fresh_do(lv_event_t *e)
{
    (void)e;
    w_state_fresh();
    if (w_port() && w_port()->pref)
        w_port()->pref(W_PREF_MAZE, 0);
    w_ui_buzz(W_BUZZ_DONE);
    w_ui_home();
}

static void fresh_ask(lv_event_t *e)
{
    (void)e;
    if (s_ask)
        return;
    w_ui_buzz(W_BUZZ_TAP);
    s_ask = w_card(s_root, 0, 0, W_W, W_H, 0);
    lv_obj_set_style_bg_color(s_ask, lv_color_black(), 0);
    w_click(s_ask, NULL, NULL); /* nothing under it can be touched */
    lv_obj_t *t = w_text(s_ask, &w_font_28, W_WHITE, "Start fresh?");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 70);
    w_text_box(s_ask, &w_font_18, W_TEXT2,
               "Peanuts, ticks, prizes, treasures, eggs and game levels go back to zero.\n\n"
               "The lists, Wi-Fi and messages stay.",
               W_MX + 6, 130, W_CW - 12, true);
    int half = (W_CW - 12) / 2;
    w_pill(s_ask, W_MX, 384, half, 56, W_CARD, W_WHITE, "Cancel", fresh_cancel, NULL);
    lv_obj_t *go = w_pill(s_ask, W_MX + half + 12, 384, half, 56, W_CORAL, W_INK, "Hold to erase", NULL, NULL);
    lv_obj_add_event_cb(go, fresh_do, LV_EVENT_LONG_PRESSED, NULL);
}

static void wifi(lv_event_t *e)
{
    (void)e;
    w_ui_open(W_SCR_WIFI, 0);
}

/* A full-width row: a title and a line under it that says where things stand. */
static lv_obj_t *row(lv_obj_t *list, int y, const char *icon, uint32_t tint, const char *title, lv_event_cb_t cb,
                     lv_event_code_t on)
{
    lv_obj_t *c = w_card(list, W_MX, y, W_CW, 72, 22);
    if (on == LV_EVENT_CLICKED) {
        w_click(c, cb, NULL);
    } else {
        w_click(c, NULL, NULL);
        lv_obj_add_event_cb(c, cb, on, NULL);
    }
    lv_obj_t *d = w_icon_disc(c, 44, w_tint(tint, 24), &w_icon_20, icon, tint);
    lv_obj_set_pos(d, 14, 14);
    lv_obj_t *l = w_text(c, &w_font_18, W_WHITE, title);
    lv_obj_set_pos(l, 72, 12);
    lv_obj_t *sub = w_text(c, &w_font_15, W_TEXT2, "");
    w_dots(sub);
    lv_obj_set_width(sub, W_CW - 72 - 14);
    lv_obj_set_pos(sub, 72, 38);
    return sub;
}

static void open(lv_obj_t *root, int arg)
{
    static const char *const NAME[3] = {"Low", "Mid", "High"};
    s_asked = false;
    s_root = root;
    s_ask = NULL;
    lv_obj_t *list = w_box(root, 0, 72, W_W, W_H - 72);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    int y = 4;

    int sw = (W_CW - 32 - 12) / 3;
    lv_obj_t *c = w_card(list, W_MX, y, W_CW, 114, 24);
    lv_obj_t *l = w_text(c, &w_font_18, W_WHITE, "Brightness");
    lv_obj_set_pos(l, 16, 12);
    for (int i = 0; i < 3; i++) {
        s_seg[i] = w_card(c, 16 + i * (sw + 6), 46, sw, 52, 16);
        w_click(s_seg[i], bright, (void *)(intptr_t)i);
        s_seg_lbl[i] = w_text(s_seg[i], &w_font_18, W_WHITE, NAME[i]);
        lv_obj_center(s_seg_lbl[i]);
    }
    y += 122;

    c = w_card(list, W_MX, y, W_CW, 114, 24);
    l = w_text(c, &w_font_18, W_WHITE, "Volume");
    lv_obj_set_pos(l, 16, 12);
    for (int i = 0; i < 3; i++) {
        s_vol[i] = w_card(c, 16 + i * (sw + 6), 46, sw, 52, 16);
        w_click(s_vol[i], volume, (void *)(intptr_t)i);
        s_vol_lbl[i] = w_text(s_vol[i], &w_font_18, W_WHITE, NAME[i]);
        lv_obj_center(s_vol_lbl[i]);
    }
    y += 122;

    c = w_card(list, W_MX, y, W_CW, 80, 24);
    w_click(c, quiet, NULL);
    l = w_text(c, &w_font_18, W_WHITE, "Quiet mode");
    lv_obj_set_pos(l, 16, 16);
    l = w_text(c, &w_font_15, W_TEXT2, "Buzz only, at school and bedtime");
    lv_obj_set_pos(l, 16, 42);
    s_sw = w_card(c, W_CW - 76, 22, 60, 34, 17);
    s_knob = w_card(s_sw, 4, 4, 26, 26, 13);
    y += 88;

    int half = (W_CW - 12) / 2;
    c = w_card(list, W_MX, y, half, 84, 24);
    w_click(c, wifi, NULL);
    l = w_text(c, &w_font_15, W_TEXT2, "Wi-Fi");
    lv_obj_set_pos(l, 16, 14);
    s_wifi = w_text(c, &w_font_18, W_WHITE, "");
    w_dots(s_wifi);
    lv_obj_set_width(s_wifi, half - 28);
    lv_obj_set_pos(s_wifi, 16, 40);

    c = w_card(list, W_MX + half + 12, y, half, 84, 24);
    l = w_text(c, &w_font_15, W_TEXT2, "Battery");
    lv_obj_set_pos(l, 16, 14);
    s_bat = w_text(c, &w_font_18, W_WHITE, "");
    lv_obj_set_pos(s_bat, 16, 40);
    s_bat_sub = w_text(c, &w_font_15, W_TEXT2, "");
    lv_obj_align(s_bat_sub, LV_ALIGN_TOP_RIGHT, -16, 43);
    y += 92;

    s_sync = row(list, y, W_I_SYNC, W_BLUE, "Sync now", sync, LV_EVENT_CLICKED);
    y += 80;
    s_upd = row(list, y, W_I_DOWNLOAD, W_GREEN, "Check for an update", update, LV_EVENT_CLICKED);
    y += 80;
    lv_obj_t *sub = row(list, y, W_I_POWER, W_CORAL, "Restart", restart, LV_EVENT_LONG_PRESSED);
    lv_label_set_text(sub, "Hold to restart the watch");
    y += 80;
    if (arg == 1) {
        sub = row(list, y, W_I_CLOSE, W_CORAL, "Start fresh", fresh_ask, LV_EVENT_LONG_PRESSED);
        lv_label_set_text(sub, "Parents: hold to wipe all progress");
        y += 80;
    }

    s_foot = w_text_box(list, &w_font_15, W_TEXT2,
                        arg == 1 ? "Lists live in the Sheet."
                                 : "Holding both buttons for 3 seconds opens this too. Lists live in the Sheet.",
                        W_MX + 10, y + 8,
                        W_CW - 20, true);
    w_box(list, 0, y + 60, 10, W_MY);

    /* the header sits on top of the list, on black */
    lv_obj_t *bar = w_card(root, 0, 0, W_W, 72, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    w_ui_header(root, "Settings");
    paint();
    fill();
    s_tick = lv_timer_create(tick, 1000, NULL);
}

static void close(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
}

/* Dark with this screen kept: nothing to keep current. */
static void dark(bool on)
{
    if (!s_tick)
        return;
    if (on) {
        lv_timer_pause(s_tick);
    } else {
        fill();
        lv_timer_resume(s_tick);
    }
}

const w_screen_t w_scr_settings = {.name = "settings", .open = open, .close = close, .refresh = fill, .dark = dark};

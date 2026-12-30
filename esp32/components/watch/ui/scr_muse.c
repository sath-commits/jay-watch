/* SPDX-License-Identifier: Apache-2.0 */
/* Talking to Muse. Holding BOOT anywhere opens this
 * with the recording already running; Jay is the listening face. The screen
 * only shows what the voice service reports through the port, so the backend
 * can change without touching it. */
#include <stdio.h>
#include <string.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"

#define JAY_PX 82
#define BARS 13
#define BAR_W 8
#define BAR_GAP 6
#define WAVE_W (BARS * BAR_W + (BARS - 1) * BAR_GAP)
#define WAVE_H 56

static lv_obj_t *s_jay, *s_tag, *s_tag_lbl, *s_wave, *s_title, *s_sub, *s_ring[2];
static lv_timer_t *s_poll;
static uint8_t s_bar[BARS];
static int s_state, s_frame, s_idle_ms;
static bool s_from_hold, s_was_active;
static char s_caption[160];

static void wave_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.radius = LV_RADIUS_CIRCLE;
    r.bg_color = lv_color_hex(W_PURPLE);
    for (int i = 0; i < BARS; i++) {
        /* taller in the middle, like a spoken word: the loudness history times a window */
        static const uint8_t WINDOW[BARS] = {30, 45, 62, 78, 90, 97, 100, 97, 90, 78, 62, 45, 30};
        int h = BAR_W + (WAVE_H - BAR_W) * s_bar[i] * WINDOW[i] / 10000;
        int x = a.x1 + i * (BAR_W + BAR_GAP);
        int y = a.y1 + (WAVE_H - h) / 2;
        lv_area_t b = {x, y, x + BAR_W - 1, y + h - 1};
        lv_draw_rect(layer, &r, &b);
    }
}

static void apply(int st)
{
    static const char *const TAG[] = {"Ready", "Listening", "Thinking", "Speaking", "Oops"};
    static const uint8_t MODE[] = {W_JAY_IDLE, W_JAY_LISTEN, W_JAY_THINK, W_JAY_SPEAK, W_JAY_IDLE};
    s_state = st;
    lv_label_set_text(s_tag_lbl, TAG[st]);
    w_jay_mode(s_jay, MODE[st]);
    uint32_t ring = st == W_MUSE_ERROR ? W_CORAL : st == W_MUSE_IDLE ? 0x2A3140 : 0x7C5CE6;
    lv_obj_set_style_border_color(s_ring[0], lv_color_hex(w_tint(ring, 45)), 0);
    lv_obj_set_style_border_color(s_ring[1], lv_color_hex(ring), 0);
    bool wave = st == W_MUSE_LISTEN || st == W_MUSE_SPEAK;
    if (wave)
        lv_obj_remove_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_wave, LV_OBJ_FLAG_HIDDEN);
    switch (st) {
    case W_MUSE_LISTEN:
        lv_label_set_text(s_title, "I am listening");
        lv_label_set_text(s_sub, "Let go of the button to send");
        break;
    case W_MUSE_THINK:
        lv_label_set_text(s_title, "Let me think...");
        lv_label_set_text(s_sub, "");
        break;
    case W_MUSE_SPEAK:
        lv_label_set_text(s_title, "");
        lv_label_set_text(s_sub, s_caption);
        break;
    case W_MUSE_ERROR:
        lv_label_set_text(s_title, "That did not work");
        lv_label_set_text(s_sub, s_caption[0] ? s_caption : "Hold the top button and try again");
        break;
    default:
        lv_label_set_text(s_title, "Ask me anything");
        lv_label_set_text(s_sub, "Hold the top button and talk");
        break;
    }
    /* Text sits under the wave when there is one, else higher. */
    lv_obj_align(s_title, LV_ALIGN_TOP_MID, 0, wave ? 372 : 330);
    lv_obj_align(s_sub, LV_ALIGN_TOP_MID, 0, st == W_MUSE_SPEAK ? 370 : wave ? 404 : 364);
}

static void poll(lv_timer_t *t)
{
    (void)t;
    char cap[sizeof(s_caption)];
    int level = 0;
    cap[0] = 0;
    int st = w_port() && w_port()->muse ? w_port()->muse(cap, sizeof(cap), &level) : W_MUSE_IDLE;
    if (st < W_MUSE_IDLE || st > W_MUSE_ERROR)
        st = W_MUSE_IDLE;
    bool text_changed = strcmp(cap, s_caption) != 0;
    if (text_changed)
        snprintf(s_caption, sizeof(s_caption), "%s", cap);
    if (st != s_state || (text_changed && (st == W_MUSE_SPEAK || st == W_MUSE_ERROR)))
        apply(st);
    if (st == W_MUSE_LISTEN || st == W_MUSE_SPEAK) {
        /* the wave runs right to left: newest loudness on the right */
        if ((s_frame++ & 1) == 0) {
            memmove(&s_bar[0], &s_bar[1], BARS - 1);
            int v = level < 0 ? 0 : level > 100 ? 100 : level;
            s_bar[BARS - 1] = (uint8_t)v;
            lv_obj_invalidate(s_wave);
        }
        w_jay_level(s_jay, level);
    }
    if (st != W_MUSE_IDLE) {
        s_was_active = true;
        s_idle_ms = 0;
        lv_timer_set_period(s_poll, 33);
    } else {
        lv_timer_set_period(s_poll, 200);
        s_idle_ms += 200;
        /* Opened by the button: once the answer is over, go back where she was. */
        if (s_from_hold && s_was_active && s_idle_ms >= 1200) {
            w_ui_back();
            lv_timer_pause(s_poll);
        } else if (s_from_hold && !s_was_active && s_idle_ms >= 3000) {
            w_ui_back();
            lv_timer_pause(s_poll);
        }
    }
}

static void open(lv_obj_t *root, int arg)
{
    s_from_hold = arg == 1;
    s_was_active = false;
    s_idle_ms = 0;
    s_frame = 0;
    s_caption[0] = 0;
    memset(s_bar, 0, sizeof(s_bar));
    w_header(root, "Muse", NULL);
    s_tag = w_tag(root, "Listening", w_tint(W_PURPLE, 22), W_PURPLE);
    lv_obj_align(s_tag, LV_ALIGN_TOP_RIGHT, -W_MX - 6, W_MY + 1);
    s_tag_lbl = lv_obj_get_child(s_tag, 0);

    static const int16_t D[2] = {220, 184};
    for (int i = 0; i < 2; i++) {
        lv_obj_t *r = lv_obj_create(root);
        lv_obj_remove_style_all(r);
        lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(r, D[i], D[i]);
        lv_obj_set_pos(r, (W_W - D[i]) / 2, 182 - D[i] / 2);
        lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(r, i ? 4 : 2, 0);
        lv_obj_set_style_border_opa(r, LV_OPA_COVER, 0);
        s_ring[i] = r;
    }
    /* He fills the inner ring; his middle (a little above the middle of his body) is the ring's. */
    s_jay = w_jay_create(root, JAY_PX);
    lv_obj_set_pos(s_jay, 205 - (JAY_PX * 96) / 100, 182 - (JAY_PX * 106) / 100);
    w_jay_hat(s_jay, w_ui_jay_hat());

    s_wave = lv_obj_create(root);
    lv_obj_remove_style_all(s_wave);
    lv_obj_remove_flag(s_wave, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(s_wave, WAVE_W, WAVE_H);
    lv_obj_set_pos(s_wave, (W_W - WAVE_W) / 2, 304);
    lv_obj_add_event_cb(s_wave, wave_draw, LV_EVENT_DRAW_MAIN, NULL);

    s_title = w_text(root, &w_font_22, W_WHITE, "");
    s_sub = w_text(root, &w_font_18, W_TEXT2, "");
    lv_obj_set_width(s_sub, W_CW);
    lv_obj_set_style_max_height(s_sub, 96, 0);
    lv_label_set_long_mode(s_sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(s_sub, LV_TEXT_ALIGN_CENTER, 0);
    s_state = -1;
    apply(s_from_hold ? W_MUSE_LISTEN : W_MUSE_IDLE);
    s_poll = lv_timer_create(poll, s_from_hold ? 33 : 200, NULL);
}

static void close(void)
{
    if (s_poll) {
        lv_timer_delete(s_poll);
        s_poll = NULL;
    }
}

static bool busy(void)
{
    return s_state != W_MUSE_IDLE;
}

/* Dark with this screen kept (it only goes dark when Muse is idle). */
static void dark(bool on)
{
    if (!s_poll)
        return;
    if (on)
        lv_timer_pause(s_poll);
    else
        lv_timer_resume(s_poll);
}

const w_screen_t w_scr_muse = {.name = "muse", .open = open, .close = close, .busy = busy, .dark = dark};

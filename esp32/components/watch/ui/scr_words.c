/* SPDX-License-Identifier: Apache-2.0 */
/* Word of the day: a word, then pick what it means.
 * LVGL has no text shaping, so Tamil would come out with its vowel signs in
 * the wrong place. The server draws each Tamil word as a small coverage
 * picture instead and the watch tints it pink; English is plain text. */
#include <stdio.h>
#include <string.h>

#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"

static lv_obj_t *s_root, *s_btn[3], *s_lbl[3];
static lv_timer_t *s_next;
static lv_image_dsc_t s_pic;
static int s_i;
static bool s_locked;

static void show(void);

static void leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

static void finished(void)
{
    lv_obj_clean(s_root);
    w_header(s_root, "Word of the day", NULL);
    lv_obj_t *jay = w_jay_create(s_root, 110);
    lv_obj_set_pos(jay, 102, 78);
    w_jay_hat(jay, w_ui_jay_hat());
    w_jay_mode(jay, W_JAY_IDLE);
    w_jay_trick(jay, W_JAY_HAPPY);
    lv_obj_t *t = w_text(s_root, &w_font_28, W_WHITE, "New words tomorrow");
    lv_obj_align(t, LV_ALIGN_TOP_MID, 0, 318);
    w_pill(s_root, W_MX, 384, W_CW, 56, W_CARD, W_WHITE, "Done", leave, NULL);
}

static void next_cb(lv_timer_t *t)
{
    (void)t;
    s_next = NULL;
    s_i++;
    if (s_i >= w_words_count())
        finished();
    else
        show();
}

static void answer(lv_event_t *e)
{
    int pick = (int)(intptr_t)lv_event_get_user_data(e);
    const w_word_t *w = w_word(s_i);
    if (s_locked || !w)
        return;
    s_locked = true;
    bool right = pick == w->answer;
    w_word_answered(s_i, right);
    lv_obj_set_style_bg_color(s_btn[w->answer], lv_color_hex(W_GREEN), 0);
    lv_obj_set_style_text_color(s_lbl[w->answer], lv_color_hex(W_INK), 0);
    if (!right)
        lv_obj_set_style_bg_color(s_btn[pick], lv_color_hex(w_tint(W_CORAL, 45)), 0);
    w_ui_buzz(right ? W_BUZZ_DONE : W_BUZZ_TAP);
    s_next = lv_timer_create(next_cb, right ? 900 : 1600, NULL);
    lv_timer_set_repeat_count(s_next, 1);
}

static void show(void)
{
    const w_word_t *w = w_word(s_i);
    lv_obj_clean(s_root);
    s_locked = false;
    w_header(s_root, "Word of the day", NULL);
    bool tamil = !strcmp(w->lang, "ta");
    uint32_t c = tamil ? W_PINK : W_BLUE;
    lv_obj_t *tag = w_tag(s_root, tamil ? "Tamil" : "English", w_tint(c, 22), c);
    lv_obj_align(tag, LV_ALIGN_TOP_RIGHT, -W_MX - 6, W_MY + 1);

    int pw = 0, ph = 0;
    const uint8_t *pic = NULL;
    if (w->img[0] && w_port() && w_port()->word_picture)
        pic = w_port()->word_picture(s_i, &pw, &ph);
    if (pic && pw > 0 && ph > 0 && pw <= W_CW && ph <= 120) {
        memset(&s_pic, 0, sizeof(s_pic));
        s_pic.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_pic.header.cf = LV_COLOR_FORMAT_A8;
        s_pic.header.w = (uint32_t)pw;
        s_pic.header.h = (uint32_t)ph;
        s_pic.header.stride = (uint32_t)pw;
        s_pic.data = pic;
        s_pic.data_size = (uint32_t)(pw * ph);
        lv_obj_t *im = lv_image_create(s_root);
        lv_image_set_src(im, &s_pic);
        lv_obj_set_style_image_recolor(im, lv_color_hex(c), 0);
        lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, 0);
        lv_obj_set_pos(im, (W_W - pw) / 2, 82 + (84 - ph) / 2);
        lv_obj_t *r = w_text(s_root, &w_font_18, W_TEXT2, w->roman);
        lv_obj_align(r, LV_ALIGN_TOP_MID, 0, 182);
    } else {
        /* English, or a Tamil word whose picture has not arrived: its sound in Latin letters. */
        const char *txt = tamil ? w->roman : w->word;
        lv_obj_t *t = w_text_box(s_root, &w_font_28, c, txt, W_MX, 104, W_CW, true);
        (void)t;
        if (tamil) {
            lv_obj_t *r = w_text(s_root, &w_font_15, W_TEXT2, "The Tamil letters come at the next sync");
            lv_obj_align(r, LV_ALIGN_TOP_MID, 0, 182);
        }
    }
    lv_obj_t *q = w_text(s_root, &w_font_18, W_WHITE, "What does it mean?");
    lv_obj_align(q, LV_ALIGN_TOP_MID, 0, 228);
    for (int i = 0; i < 3; i++) {
        s_btn[i] = w_card(s_root, W_MX, 264 + i * 60, W_CW, 52, 26);
        w_click(s_btn[i], answer, (void *)(intptr_t)i);
        s_lbl[i] = w_text(s_btn[i], &w_font_22, W_WHITE, w->opt[i]);
        w_dots(s_lbl[i]);
        lv_obj_set_style_max_width(s_lbl[i], W_CW - 32, 0);
        lv_obj_center(s_lbl[i]);
    }
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_root = root;
    s_i = 0;
    s_next = NULL;
    if (w_words_count() == 0) {
        w_ui_header(root, "Word of the day");
        w_text_box(root, &w_font_22, W_WHITE, "No word yet", W_MX, 190, W_CW, true);
        w_text_box(root, &w_font_15, W_TEXT2, "Today's words come when the watch next talks to home.", W_MX + 20, 228,
                   W_CW - 40, true);
        return;
    }
    show();
}

static void close(void)
{
    if (s_next) {
        lv_timer_delete(s_next);
        s_next = NULL;
    }
}

const w_screen_t w_scr_words = {.name = "words", .open = open, .close = close};

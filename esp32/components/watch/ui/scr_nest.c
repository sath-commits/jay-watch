/* SPDX-License-Identifier: Apache-2.0 */
/* Jay's nest: the album of 12 treasures. A feed has a
 * chance of bringing one back; 12 fill the album and a new set starts. */
#include <stdio.h>

#include "w_screens.h"
#include "w_theme.h"

typedef struct {
    const char *name;
    const char *icon;
    uint32_t colour;
} treasure_t;

const char *w_treasure_name(int i);
uint32_t w_treasure_colour(int i);
const char *w_treasure_icon(int i);

static const treasure_t T[W_TREASURES] = {
    {"a blue feather", W_I_FEATHER, W_BLUE},   {"an acorn", W_I_NUT, W_AMBER},
    {"a pink button", W_I_BUTTON, W_PINK},     {"a gold star", W_I_STAR, 0xFFD84D},
    {"a little heart", W_I_HEART, W_CORAL},    {"a raindrop", W_I_DROP, 0x5ED6D0},
    {"a purple gem", W_I_GEM, W_PURPLE},       {"a sea shell", W_I_SHELL, 0xFFC9A8},
    {"a tiny key", W_I_KEY, 0xFFD84D},         {"a four-leaf clover", W_I_CLOVER, W_GREEN},
    {"a snowflake", W_I_SNOW, 0xBFE3FF},       {"a crown", W_I_CROWN, W_AMBER},
};

const char *w_treasure_name(int i)
{
    return i >= 0 && i < W_TREASURES ? T[i].name : "";
}
uint32_t w_treasure_colour(int i)
{
    return i >= 0 && i < W_TREASURES ? T[i].colour : W_WHITE;
}
const char *w_treasure_icon(int i)
{
    return i >= 0 && i < W_TREASURES ? T[i].icon : "";
}

static void feed(lv_event_t *e)
{
    (void)e;
    w_ui_open(W_SCR_JAY, 1);
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    char buf[40];
    snprintf(buf, sizeof(buf), "%d of %d", w_nest_count(), W_TREASURES);
    w_header(root, "Jay's nest", buf);
    for (int i = 0; i < W_TREASURES; i++) {
        int col = i % 4, row = i / 4;
        int x = W_MX + col * 91, y = 76 + row * 91;
        lv_obj_t *c = w_card(root, x, y, 81, 81, 41);
        if (w_nest_has(i)) {
            lv_obj_t *ic = w_icon(c, &w_icon_30, T[i].icon, T[i].colour);
            lv_obj_center(ic);
        } else {
            lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(c, 2, 0);
            lv_obj_set_style_border_color(c, lv_color_hex(0x3A4252), 0);
        }
    }
    int albums = w_state()->albums;
    if (albums > 0)
        snprintf(buf, sizeof(buf), "Album %d. Feed Jay to find more", albums + 1);
    else
        snprintf(buf, sizeof(buf), "Feed Jay to find the next treasure");
    lv_obj_t *hint = w_text(root, &w_font_15, W_TEXT2, buf);
    lv_obj_align(hint, LV_ALIGN_TOP_MID, 0, 356);
    lv_obj_t *b = w_pill(root, W_MX, 384, W_CW, 56, W_AMBER, W_INK, NULL, feed, NULL);
    if (w_peanuts() > 0)
        snprintf(buf, sizeof(buf), "Feed Jay, %d left", w_peanuts());
    else
        snprintf(buf, sizeof(buf), "No peanuts yet");
    lv_obj_t *l = w_text(b, &w_font_22, W_INK, buf);
    lv_obj_align(l, LV_ALIGN_CENTER, 14, 0);
    lv_obj_t *nut = w_peanut(b, 11, W_INK);
    lv_obj_align_to(nut, l, LV_ALIGN_OUT_LEFT_MID, -10, 0);
}

const w_screen_t w_scr_nest = {.name = "nest", .open = open};

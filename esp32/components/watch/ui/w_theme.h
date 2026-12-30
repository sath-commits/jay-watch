/* SPDX-License-Identifier: Apache-2.0 */
/* The look every screen shares: black
 * background, #14181F cards, Fredoka, full-pill buttons, 28 px side margins
 * and 34 px top and bottom. Screens place things by pixel, on the 410x502
 * grid of the reference designs. */
#pragma once

#include "lvgl.h"
#include "w_icons.h"

#ifdef __cplusplus
extern "C" {
#endif

#define W_W 410
#define W_H 502
#define W_MX 28              /* side margin */
#define W_MY 34              /* top and bottom margin */
#define W_CW (W_W - 2 * W_MX) /* content width, 354 */

#define W_BLACK 0x000000
#define W_CARD 0x101821    /* #14181F, nudged so the panel's 16-bit colour keeps its blue tint */
#define W_CARD2 0x232A36   /* a control sitting on a card */
#define W_DIM 0x2A3140     /* an empty progress segment */
#define W_WHITE 0xFFFFFF
#define W_TEXT2 0xB8C0CC
#define W_BLUE 0x4DA3FF
#define W_BLUE2 0x2F7BE8
#define W_AMBER 0xFFB84D
#define W_GREEN 0x5EDC8A
#define W_PINK 0xFF9CCB
#define W_CORAL 0xFF9C8A
#define W_PURPLE 0xC9BBFF
#define W_INK 0x1A1205     /* dark text on amber and green */

LV_FONT_DECLARE(w_font_15)
LV_FONT_DECLARE(w_font_18)
LV_FONT_DECLARE(w_font_22)
LV_FONT_DECLARE(w_font_28)
LV_FONT_DECLARE(w_font_52)   /* numerals and signs only */
LV_FONT_DECLARE(w_font_136)  /* digits for the clock and the math question */
LV_FONT_DECLARE(w_icon_20)
LV_FONT_DECLARE(w_icon_30)
LV_FONT_DECLARE(w_icon_56)   /* the badge glyphs only: see fonts/gen.sh */

void w_theme_init(void);

/* A bare container: no background, no padding, no scrolling. */
lv_obj_t *w_box(lv_obj_t *parent, int x, int y, int w, int h);
lv_obj_t *w_card(lv_obj_t *parent, int x, int y, int w, int h, int radius);
/* A label. Position it with lv_obj_set_pos or lv_obj_align. */
lv_obj_t *w_text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, const char *txt);
/* One line, cut with dots where it runs out of width. LVGL only cuts a label
 * whose height is fixed; without that a long name wraps into the row below. */
void w_dots(lv_obj_t *label);
/* A label that wraps inside width w, centred or left aligned. */
lv_obj_t *w_text_box(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, const char *txt, int x, int y,
                     int w, bool centre);
/* The header every app screen has: title on the left, time or a count on the
 * right. Returns the right-hand label (NULL when right is NULL). */
lv_obj_t *w_header(lv_obj_t *root, const char *title, const char *right);
/* A full-pill button. */
lv_obj_t *w_pill(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg, uint32_t fg, const char *txt,
                 lv_event_cb_t cb, void *user);
/* A small rounded tag ("Now", "New", "Listening"). */
lv_obj_t *w_tag(lv_obj_t *parent, const char *txt, uint32_t bg, uint32_t fg);
/* The peanut: two overlapping circles of diameter d. */
lv_obj_t *w_peanut(lv_obj_t *parent, int d, uint32_t colour);
lv_obj_t *w_icon(lv_obj_t *parent, const lv_font_t *font, const char *glyph, uint32_t colour);
/* A filled circle of diameter d with an icon in the middle. */
lv_obj_t *w_icon_disc(lv_obj_t *parent, int d, uint32_t bg, const lv_font_t *font, const char *glyph, uint32_t fg);
/* Makes obj tappable, with a visible press. */
void w_click(lv_obj_t *obj, lv_event_cb_t cb, void *user);
/* A row of n segments, `have` of them filled (the quest bars). */
lv_obj_t *w_segments(lv_obj_t *parent, int x, int y, int w, int h, int n, int have, uint32_t colour);
/* A darker version of a colour, for tinted tag backgrounds. */
uint32_t w_tint(uint32_t colour, int percent);

#ifdef __cplusplus
}
#endif

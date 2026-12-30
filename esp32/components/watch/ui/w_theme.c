/* SPDX-License-Identifier: Apache-2.0 */
#include "w_theme.h"

static lv_style_t s_box, s_card, s_pressed, s_pill;
static lv_color_filter_dsc_t s_lighten;
static bool s_ready;

/* Pressed things get a little lighter: on black, darker would not show. */
static lv_color_t lighten(const lv_color_filter_dsc_t *dsc, lv_color_t c, lv_opa_t opa)
{
    (void)dsc;
    return lv_color_mix(lv_color_white(), c, opa);
}

void w_theme_init(void)
{
    if (s_ready)
        return;
    s_ready = true;
    lv_style_init(&s_box);
    lv_style_set_bg_opa(&s_box, LV_OPA_TRANSP);
    lv_style_set_border_width(&s_box, 0);
    lv_style_set_pad_all(&s_box, 0);
    lv_style_set_radius(&s_box, 0);

    lv_style_init(&s_card);
    lv_style_set_bg_opa(&s_card, LV_OPA_COVER);
    lv_style_set_bg_color(&s_card, lv_color_hex(W_CARD));
    lv_style_set_border_width(&s_card, 0);
    lv_style_set_pad_all(&s_card, 0);

    lv_color_filter_dsc_init(&s_lighten, lighten);
    lv_style_init(&s_pressed);
    lv_style_set_color_filter_dsc(&s_pressed, &s_lighten);
    lv_style_set_color_filter_opa(&s_pressed, LV_OPA_20);

    lv_style_init(&s_pill);
    lv_style_set_bg_opa(&s_pill, LV_OPA_COVER);
    lv_style_set_radius(&s_pill, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&s_pill, 0);
    lv_style_set_pad_all(&s_pill, 0);
}

uint32_t w_tint(uint32_t colour, int percent)
{
    uint32_t r = ((colour >> 16) & 0xFF) * (uint32_t)percent / 100;
    uint32_t g = ((colour >> 8) & 0xFF) * (uint32_t)percent / 100;
    uint32_t b = (colour & 0xFF) * (uint32_t)percent / 100;
    return (r << 16) | (g << 8) | b;
}

lv_obj_t *w_box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_add_style(o, &s_box, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

lv_obj_t *w_card(lv_obj_t *parent, int x, int y, int w, int h, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_add_style(o, &s_card, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

lv_obj_t *w_text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
    lv_label_set_text(l, txt ? txt : "");
    return l;
}

void w_dots(lv_obj_t *label)
{
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(label, lv_font_get_line_height(lv_obj_get_style_text_font(label, 0)));
}

lv_obj_t *w_text_box(lv_obj_t *parent, const lv_font_t *font, uint32_t colour, const char *txt, int x, int y,
                     int w, bool centre)
{
    lv_obj_t *l = w_text(parent, font, colour, txt);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, w);
    lv_obj_set_pos(l, x, y);
    if (centre)
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

lv_obj_t *w_header(lv_obj_t *root, const char *title, const char *right)
{
    lv_obj_t *t = w_text(root, &w_font_22, W_WHITE, title);
    lv_obj_set_pos(t, W_MX + 6, W_MY);
    if (!right)
        return NULL;
    lv_obj_t *r = w_text(root, &w_font_18, W_TEXT2, right);
    lv_obj_align(r, LV_ALIGN_TOP_RIGHT, -(W_MX + 6), W_MY + 2);
    return r;
}

void w_click(lv_obj_t *obj, lv_event_cb_t cb, void *user)
{
    lv_obj_add_flag(obj, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_style(obj, &s_pressed, LV_STATE_PRESSED);
    if (cb)
        lv_obj_add_event_cb(obj, cb, LV_EVENT_CLICKED, user);
}

lv_obj_t *w_pill(lv_obj_t *parent, int x, int y, int w, int h, uint32_t bg, uint32_t fg, const char *txt,
                 lv_event_cb_t cb, void *user)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_add_style(o, &s_pill, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    w_click(o, cb, user);
    if (txt) {
        lv_obj_t *l = w_text(o, &w_font_22, fg, txt);
        lv_obj_center(l);
    }
    return o;
}

lv_obj_t *w_tag(lv_obj_t *parent, const char *txt, uint32_t bg, uint32_t fg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_add_style(o, &s_pill, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(o, LV_SIZE_CONTENT, 26);
    lv_obj_set_style_pad_hor(o, 12, 0);
    lv_obj_t *l = w_text(o, &w_font_15, fg, txt);
    lv_obj_center(l);
    return o;
}

static void peanut_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = lv_obj_get_style_text_color(o, 0);
    r.radius = LV_RADIUS_CIRCLE;
    int step = d * 6 / 10;
    lv_area_t c = {a.x1, a.y1, a.x1 + d - 1, a.y1 + d - 1};
    lv_draw_rect(layer, &r, &c);
    lv_area_t c2 = {a.x1 + step, a.y1 + step, a.x1 + step + d - 1, a.y1 + step + d - 1};
    lv_draw_rect(layer, &r, &c2);
}

lv_obj_t *w_peanut(lv_obj_t *parent, int d, uint32_t colour)
{
    int side = d + d * 6 / 10;
    lv_obj_t *o = w_box(parent, 0, 0, side, side);
    lv_obj_set_style_text_color(o, lv_color_hex(colour), 0);
    lv_obj_add_event_cb(o, peanut_draw, LV_EVENT_DRAW_MAIN, (void *)(intptr_t)d);
    return o;
}

lv_obj_t *w_icon(lv_obj_t *parent, const lv_font_t *font, const char *glyph, uint32_t colour)
{
    return w_text(parent, font, colour, glyph);
}

lv_obj_t *w_icon_disc(lv_obj_t *parent, int d, uint32_t bg, const lv_font_t *font, const char *glyph, uint32_t fg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_add_style(o, &s_pill, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(o, d, d);
    if (glyph) {
        lv_obj_t *l = w_text(o, font, fg, glyph);
        lv_obj_center(l);
    }
    return o;
}

lv_obj_t *w_segments(lv_obj_t *parent, int x, int y, int w, int h, int n, int have, uint32_t colour)
{
    lv_obj_t *row = w_box(parent, x, y, w, h);
    if (n < 1)
        n = 1;
    int gap = 6;
    int seg = (w - gap * (n - 1)) / n;
    for (int i = 0; i < n; i++) {
        lv_obj_t *s = lv_obj_create(row);
        lv_obj_add_style(s, &s_pill, 0);
        lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(s, lv_color_hex(i < have ? colour : W_DIM), 0);
        lv_obj_set_pos(s, i * (seg + gap), 0);
        lv_obj_set_size(s, i == n - 1 ? w - i * (seg + gap) : seg, h);
    }
    return row;
}

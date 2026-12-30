/* SPDX-License-Identifier: Apache-2.0 */
#include "w_shape.h"

#include <math.h>
#include <string.h>

#include "w_ui.h"

void w_mask_init(w_mask_t *m, int cap_w, int cap_h)
{
    memset(m, 0, sizeof(*m));
    m->cap_w = cap_w;
    m->cap_h = cap_h;
    m->buf = w_ui_big_alloc((size_t)(cap_w * cap_h));
    LV_ASSERT_MALLOC(m->buf);
    m->img.header.magic = LV_IMAGE_HEADER_MAGIC;
    m->img.header.cf = LV_COLOR_FORMAT_A8;
    m->img.data = m->buf;
}

void w_mask_free(w_mask_t *m)
{
    w_ui_big_free(m->buf);
    m->buf = NULL;
}

/* Fills m with the coverage of an ellipse (centre cx, cy in object pixels,
 * radii a and b, turned by ang), anti-aliased with four sub-rows. */
void w_mask_ellipse(w_mask_t *m, float cx, float cy, float a, float b, float ang)
{
    float cs = cosf(ang), sn = sinf(ang);
    float ia = 1.0f / (a * a), ib = 1.0f / (b * b);
    float A = cs * cs * ia + sn * sn * ib;
    float B = 2 * cs * sn * (ia - ib);
    float C = sn * sn * ia + cs * cs * ib;
    /* half extents of the turned ellipse */
    float ex = sqrtf(a * a * cs * cs + b * b * sn * sn);
    float ey = sqrtf(a * a * sn * sn + b * b * cs * cs);
    int x0 = (int)floorf(cx - ex) - 1, y0 = (int)floorf(cy - ey) - 1;
    int w = (int)ceilf(cx + ex) + 1 - x0, h = (int)ceilf(cy + ey) + 1 - y0;
    if (w > m->cap_w)
        w = m->cap_w;
    if (h > m->cap_h)
        h = m->cap_h;
    m->x = x0;
    m->y = y0;
    m->img.header.w = (uint32_t)w;
    m->img.header.h = (uint32_t)h;
    m->img.header.stride = (uint32_t)w;
    m->img.data_size = (uint32_t)(w * h);
    memset(m->buf, 0, (size_t)(w * h));
    for (int row = 0; row < h; row++) {
        uint8_t *line = m->buf + row * w;
        for (int sub = 0; sub < 4; sub++) {
            float dy = (float)(y0 + row) + 0.125f + 0.25f * (float)sub - cy;
            float bq = B * dy;
            float disc = bq * bq - 4 * A * (C * dy * dy - 1);
            if (disc <= 0)
                continue;
            float r = sqrtf(disc);
            float xa = (-bq - r) / (2 * A) + cx - (float)x0;
            float xb = (-bq + r) / (2 * A) + cx - (float)x0;
            if (xa < 0)
                xa = 0;
            if (xb > (float)w)
                xb = (float)w;
            if (xb <= xa)
                continue;
            int ia0 = (int)xa, ib0 = (int)xb;
            if (ia0 == ib0) {
                line[ia0] = (uint8_t)LV_MIN(255, line[ia0] + (int)((xb - xa) * 64));
                continue;
            }
            line[ia0] = (uint8_t)LV_MIN(255, line[ia0] + (int)(((float)(ia0 + 1) - xa) * 64));
            for (int i = ia0 + 1; i < ib0; i++)
                line[i] = (uint8_t)(line[i] >= 192 ? 255 : line[i] + 64);
            if (ib0 < w)
                line[ib0] = (uint8_t)LV_MIN(255, line[ib0] + (int)((xb - (float)ib0) * 64));
        }
    }
}


void w_mask_draw(lv_layer_t *layer, const w_mask_t *m, int ox, int oy, uint32_t colour)
{
    lv_draw_image_dsc_t d;
    lv_draw_image_dsc_init(&d);
    d.src = &m->img;
    d.recolor = lv_color_hex(colour);
    d.recolor_opa = LV_OPA_COVER;
    lv_area_t a = {ox + m->x, oy + m->y, ox + m->x + (int)m->img.header.w - 1, oy + m->y + (int)m->img.header.h - 1};
    lv_draw_image(layer, &d, &a);
}

/* ---- a plain oval object ---------------------------------------------------- */

typedef struct {
    w_mask_t mask;
    uint32_t colour;
} oval_t;

static void oval_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    oval_t *v = lv_obj_get_user_data(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    w_mask_draw(lv_event_get_layer(e), &v->mask, a.x1, a.y1, v->colour);
}

static void oval_delete(lv_event_t *e)
{
    oval_t *v = lv_obj_get_user_data(lv_event_get_target(e));
    w_mask_free(&v->mask);
    lv_free(v);
}

lv_obj_t *w_oval(lv_obj_t *parent, int x, int y, int w, int h, uint32_t colour)
{
    oval_t *v = lv_malloc_zeroed(sizeof(*v));
    LV_ASSERT_MALLOC(v);
    v->colour = colour;
    w_mask_init(&v->mask, w + 4, h + 4);
    w_mask_ellipse(&v->mask, (float)w / 2, (float)h / 2, (float)w / 2, (float)h / 2, 0);
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_user_data(o, v);
    lv_obj_add_event_cb(o, oval_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, oval_delete, LV_EVENT_DELETE, NULL);
    return o;
}

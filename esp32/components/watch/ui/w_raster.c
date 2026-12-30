/* SPDX-License-Identifier: Apache-2.0 */
#include "w_raster.h"

#include <math.h>
#include <string.h>

#include "w_ui.h"

/* Where the outline crosses each quarter row, in 1/16 pixel. Kept between
 * calls; LVGL's task is the only one here. */
#define SUB 4
#define CROSS 10
static int16_t *s_x;
static uint8_t *s_n;
static uint16_t *s_cov;
static int s_rows, s_cols;

static void room(int rows, int cols)
{
    if (rows <= s_rows && cols <= s_cols)
        return;
    if (s_x) {
        w_ui_big_free(s_x);
        w_ui_big_free(s_n);
        w_ui_big_free(s_cov);
    }
    s_rows = LV_MAX(rows, s_rows);
    s_cols = LV_MAX(cols, s_cols);
    s_x = w_ui_big_alloc((size_t)(s_rows * SUB * CROSS) * sizeof(*s_x));
    s_n = w_ui_big_alloc((size_t)(s_rows * SUB));
    s_cov = w_ui_big_alloc((size_t)(s_cols + 2) * sizeof(*s_cov));
    LV_ASSERT_MALLOC(s_x);
    LV_ASSERT_MALLOC(s_n);
    LV_ASSERT_MALLOC(s_cov);
    memset(s_cov, 0, (size_t)(s_cols + 2) * sizeof(*s_cov));
}

void w_raster_init(w_raster_t *r, int w, int h)
{
    memset(r, 0, sizeof(*r));
    r->w = w;
    r->h = h;
    r->rgb = w_ui_big_alloc((size_t)(w * h * 3));
    LV_ASSERT_MALLOC(r->rgb);
    r->a = (uint8_t *)(r->rgb + w * h);
    memset(r->a, 0, (size_t)(w * h));
    lv_area_set(&r->used, w, h, -1, -1);
    room(h, w);
    r->img.header.magic = LV_IMAGE_HEADER_MAGIC;
    r->img.header.cf = LV_COLOR_FORMAT_RGB565A8;
    r->img.header.w = (uint32_t)w;
    r->img.header.h = (uint32_t)h;
    r->img.header.stride = (uint32_t)w * 2;
    r->img.data = (const uint8_t *)r->rgb;
    r->img.data_size = (uint32_t)(w * h * 3);
    w_raster_begin(r, 0, 0, w, h);
}

void w_raster_on_black(w_raster_t *r)
{
    r->solid = true;
    memset(r->rgb, 0, (size_t)(r->w * r->h * 2));
    r->img.header.cf = LV_COLOR_FORMAT_RGB565;
    r->img.data_size = (uint32_t)(r->w * r->h * 2);
}

void w_raster_free(w_raster_t *r)
{
    w_ui_big_free(r->rgb);
    r->rgb = NULL;
}

void w_raster_begin(w_raster_t *r, int x0, int y0, int x1, int y1)
{
    r->x0 = LV_CLAMP(0, x0, r->w);
    r->y0 = LV_CLAMP(0, y0, r->h);
    r->x1 = LV_CLAMP(r->x0, x1, r->w);
    r->y1 = LV_CLAMP(r->y0, y1, r->h);
    /* Only what was drawn on is emptied. Where nothing is drawn the colour
     * does not matter. */
    const lv_area_t *u = &r->used;
    int xa = LV_MAX(r->x0, u->x1), xb = LV_MIN(r->x1 - 1, u->x2);
    for (int y = LV_MAX(r->y0, u->y1); xa <= xb && y < r->y1 && y <= u->y2; y++)
        if (r->solid)
            memset(r->rgb + y * r->w + xa, 0, (size_t)(xb - xa + 1) * 2);
        else
            memset(r->a + y * r->w + xa, 0, (size_t)(xb - xa + 1));
    if (r->x0 == 0 && r->y0 == 0 && r->x1 == r->w && r->y1 == r->h)
        lv_area_set(&r->used, r->w, r->h, -1, -1);
}

static uint16_t mix565(uint16_t under, uint16_t over, uint32_t k) /* k 0-32 */
{
    uint32_t u = ((uint32_t)under | ((uint32_t)under << 16)) & 0x07E0F81Fu;
    uint32_t o = ((uint32_t)over | ((uint32_t)over << 16)) & 0x07E0F81Fu;
    uint32_t m = ((u * (32 - k) + o * k) >> 5) & 0x07E0F81Fu;
    return (uint16_t)(m | (m >> 16));
}

static void put(w_raster_t *r, int at, uint16_t c, uint32_t cov) /* cov 1-255 */
{
    if (r->solid) {
        r->rgb[at] = cov >= 252 ? c : mix565(r->rgb[at], c, (cov + 4) / 8);
        return;
    }
    uint32_t under = r->a[at];
    if (cov >= 252 || under == 0) {
        r->rgb[at] = c;
        r->a[at] = (uint8_t)(cov >= 252 ? 255 : cov);
        return;
    }
    uint32_t all = cov + under * (255 - cov) / 255;
    r->rgb[at] = mix565(r->rgb[at], c, (cov * 32 + all / 2) / all);
    r->a[at] = (uint8_t)all;
}

static void cover(int xa, int xb) /* 1/16 pixel from the clip's left edge */
{
    if (xb <= xa)
        return;
    int ia = xa >> 4, ib = xb >> 4;
    if (ia == ib) {
        s_cov[ia] = (uint16_t)(s_cov[ia] + (xb - xa) * 4);
        return;
    }
    s_cov[ia] = (uint16_t)(s_cov[ia] + (16 - (xa & 15)) * 4);
    for (int i = ia + 1; i < ib; i++)
        s_cov[i] = (uint16_t)(s_cov[i] + 64);
    s_cov[ib] = (uint16_t)(s_cov[ib] + (xb & 15) * 4);
}

void w_raster_fill(w_raster_t *r, const float *xy, int n, uint32_t colour)
{
    float lo = xy[1], hi = xy[1], le = xy[0], ri = xy[0];
    for (int i = 1; i < n; i++) {
        le = LV_MIN(le, xy[2 * i]);
        ri = LV_MAX(ri, xy[2 * i]);
        lo = LV_MIN(lo, xy[2 * i + 1]);
        hi = LV_MAX(hi, xy[2 * i + 1]);
    }
    int y0 = LV_MAX(r->y0, (int)floorf(lo)), y1 = LV_MIN(r->y1, (int)ceilf(hi));
    int width = (r->x1 - r->x0) * 16;
    if (y0 >= y1 || width <= 0)
        return;
    int xl = LV_MAX(r->x0, (int)floorf(le)), xr = LV_MIN(r->x1, (int)ceilf(ri) + 1);
    if (xl >= xr)
        return;
    r->used.x1 = LV_MIN(r->used.x1, xl);
    r->used.x2 = LV_MAX(r->used.x2, xr - 1);
    r->used.y1 = LV_MIN(r->used.y1, y0);
    r->used.y2 = LV_MAX(r->used.y2, y1 - 1);
    memset(s_n, 0, (size_t)((y1 - y0) * SUB));
    for (int i = 0; i < n; i++) {
        const float *p = &xy[2 * i], *q = &xy[2 * ((i + 1) % n)];
        if (p[1] > q[1]) {
            const float *t = p;
            p = q;
            q = t;
        }
        int from = LV_MAX((int)ceilf((p[1] - (float)y0) * SUB - 0.5f), 0);
        int to = LV_MIN((int)ceilf((q[1] - (float)y0) * SUB - 0.5f), (y1 - y0) * SUB);
        if (from >= to)
            continue;
        float slope = (q[0] - p[0]) / (q[1] - p[1]);
        float x = (p[0] + slope * ((float)y0 + ((float)from + 0.5f) / SUB - p[1]) - (float)r->x0) * 16;
        slope *= 16.0f / SUB;
        for (int k = from; k < to; k++, x += slope) {
            int v = x <= 0 ? 0 : x >= (float)width ? width : (int)x;
            int16_t *row = &s_x[k * CROSS];
            int m = s_n[k];
            if (m == CROSS)
                continue;
            for (; m > 0 && row[m - 1] > v; m--) /* kept in order */
                row[m] = row[m - 1];
            row[m] = (int16_t)v;
            s_n[k]++;
        }
    }
    uint16_t c = lv_color_to_u16(lv_color_hex(colour));
    for (int y = y0; y < y1; y++) {
        int base = (y - y0) * SUB;
        int left = width, right = 0, in0 = 0, in1 = width;
        bool plain = true;
        for (int k = base; k < base + SUB; k++) {
            const int16_t *row = &s_x[k * CROSS];
            if (s_n[k] != 2)
                plain = false;
            if (s_n[k] < 2)
                continue;
            left = LV_MIN(left, row[0]);
            right = LV_MAX(right, row[s_n[k] - 1]);
            in0 = LV_MAX(in0, row[0]);
            in1 = LV_MIN(in1, row[1]);
        }
        if (left >= right)
            continue;
        int line = y * r->w + r->x0;
        int a = (in0 + 15) >> 4, b = in1 >> 4; /* whole pixels inside every quarter row */
        if (plain && b > a) {
            for (int k = base; k < base + SUB; k++) {
                cover(s_x[k * CROSS], a * 16);
                cover(b * 16, s_x[k * CROSS + 1]);
            }
            uint16_t *d = &r->rgb[line + a];
            for (int i = a; i < b; i++)
                *d++ = c;
            if (!r->solid)
                memset(&r->a[line + a], 255, (size_t)(b - a));
        } else {
            a = b = right >> 4;
            for (int k = base; k < base + SUB; k++)
                for (int i = 0; i + 1 < s_n[k]; i += 2)
                    cover(s_x[k * CROSS + i], s_x[k * CROSS + i + 1]);
        }
        int end = LV_MIN(right >> 4, r->x1 - r->x0 - 1);
        for (int i = left >> 4; i <= (right >> 4); i++) {
            if (i == a && b > a)
                i = b;
            uint32_t v = s_cov[i];
            s_cov[i] = 0;
            if (v > 0 && i <= end)
                put(r, line + i, c, v > 255 ? 255 : v);
        }
    }
}

#define ROUND 20

void w_raster_ellipse(w_raster_t *r, float cx, float cy, float rx, float ry, float turn, uint32_t colour)
{
    float xy[2 * ROUND], cs = cosf(turn), sn = sinf(turn);
    for (int i = 0; i < ROUND; i++) {
        float t = 6.2831853f * (float)i / ROUND, x = rx * cosf(t), y = ry * sinf(t);
        xy[2 * i] = cx + x * cs - y * sn;
        xy[2 * i + 1] = cy + x * sn + y * cs;
    }
    w_raster_fill(r, xy, ROUND, colour);
}

void w_raster_stroke(w_raster_t *r, const float *xy, int n, float width, uint32_t colour)
{
    float h = LV_MAX(width, 1.0f) / 2;
    for (int i = 0; i + 1 < n; i++) {
        const float *p = &xy[2 * i], *q = p + 2;
        float a = atan2f(q[1] - p[1], q[0] - p[0]) + 1.5707963f;
        float c[2 * 16];
        for (int k = 0; k < 16; k++) { /* a half circle about each end */
            const float *m = k < 8 ? p : q;
            float t = a + 3.1415927f * (k < 8 ? (float)k / 7 : 1 + (float)(k - 8) / 7);
            c[2 * k] = m[0] + h * cosf(t);
            c[2 * k + 1] = m[1] + h * sinf(t);
        }
        w_raster_fill(r, c, 16, colour);
    }
}

void w_raster_draw(lv_layer_t *layer, const w_raster_t *r, int x, int y)
{
    /* Blend what is there and not the empty edges. */
    lv_area_t part = r->used, clip = layer->_clip_area;
    lv_area_move(&part, x, y);
    part.x1 = LV_MAX(part.x1, clip.x1);
    part.y1 = LV_MAX(part.y1, clip.y1);
    part.x2 = LV_MIN(part.x2, clip.x2);
    part.y2 = LV_MIN(part.y2, clip.y2);
    if (part.x1 > part.x2 || part.y1 > part.y2)
        return;
    layer->_clip_area = part;
    lv_draw_image_dsc_t d;
    lv_draw_image_dsc_init(&d);
    d.src = &r->img;
    lv_area_t a = {x, y, x + r->w - 1, y + r->h - 1};
    lv_draw_image(layer, &d, &a);
    layer->_clip_area = clip;
}

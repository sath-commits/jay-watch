/* SPDX-License-Identifier: Apache-2.0 */
/* Fills polygons, anti-aliased, into a picture of its own (colour and
 * coverage) that LVGL then draws in one go. Jay is drawn this way: some twenty
 * shapes cost one blend, and nothing at all while he keeps still. */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int w, h;
    uint16_t *rgb;
    uint8_t *a;
    bool solid;           /* on black: no coverage kept, and drawing it is a plain copy */
    int x0, y0, x1, y1;   /* only this part is cleared and drawn to; x1, y1 are one past */
    lv_area_t used;       /* what has been drawn on; empty when x2 < x1 */
    lv_image_dsc_t img;
} w_raster_t;

void w_raster_init(w_raster_t *r, int w, int h);
/* For a picture with nothing but black behind it. Before the first drawing. */
void w_raster_on_black(w_raster_t *r);
void w_raster_free(w_raster_t *r);
/* Limits what follows to a part of the picture (cut to its edges), and empties it. */
void w_raster_begin(w_raster_t *r, int x0, int y0, int x1, int y1);
/* n points, x and y in turn, in pixels. */
void w_raster_fill(w_raster_t *r, const float *xy, int n, uint32_t colour);
void w_raster_ellipse(w_raster_t *r, float cx, float cy, float rx, float ry, float turn, uint32_t colour);
/* A line through n points with round ends and corners. */
void w_raster_stroke(w_raster_t *r, const float *xy, int n, float width, uint32_t colour);
void w_raster_draw(lv_layer_t *layer, const w_raster_t *r, int x, int y);

#ifdef __cplusplus
}
#endif

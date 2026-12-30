/* SPDX-License-Identifier: Apache-2.0 */
/* True ovals. LVGL's rounded rectangle gives a pill, not an oval, so an oval
 * is drawn here as an 8-bit coverage mask (anti-aliased, turned to any angle)
 * that LVGL then blends in one colour. Jay's body parts and the quest egg use
 * it. */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *buf;
    int cap_w, cap_h;      /* buffer size */
    lv_image_dsc_t img;    /* what LVGL draws; w and h change per frame */
    int x, y;              /* top left of the mask on its object, pixels */
} w_mask_t;

void w_mask_init(w_mask_t *m, int cap_w, int cap_h);
void w_mask_free(w_mask_t *m);
/* Fills m with an ellipse: centre cx, cy in object pixels, radii a and b,
 * turned by ang radians. Sets m->x, m->y and the image size. */
void w_mask_ellipse(w_mask_t *m, float cx, float cy, float a, float b, float ang);
/* Draws m in one colour; ox, oy is the object's top left on the screen. */
void w_mask_draw(lv_layer_t *layer, const w_mask_t *m, int ox, int oy, uint32_t colour);
/* A still oval that fills its w x h box. */
lv_obj_t *w_oval(lv_obj_t *parent, int x, int y, int w, int h, uint32_t colour);

#ifdef __cplusplus
}
#endif

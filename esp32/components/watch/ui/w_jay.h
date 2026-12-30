/* SPDX-License-Identifier: Apache-2.0 */
/* Jay the blue jay, after a hand drawing, made from shapes at any size.
 *
 * What carries over from the round watch (avatar/muse_pixel.c on waveshare-jay)
 * is how he behaves: the feed sequence, the tricks and their lengths, the touch
 * zones and the idle quirks. The renderer is new. The old one redrew a 64x64
 * dithered picture, scaled up, on every frame. This one:
 *  - draws only inside its own box, and for a blink only the eyes;
 *  - keeps the finished picture, so a screen around a still Jay redraws fast;
 *  - runs a 30 fps timer only during a burst (a trick, a blink) and has no
 *    timer at all while Jay rests, so the chip can nap between bursts.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    W_JAY_NONE,
    W_JAY_BOING,  /* crest or crown tapped */
    W_JAY_GIGGLE, /* belly */
    W_JAY_LAUGH,  /* four giggles in 2.5 s: a tickle fit */
    W_JAY_TWIRL,  /* wings */
    W_JAY_DANCE,  /* feet */
    W_JAY_FEED,   /* a peanut drops, he eats it, he is happy */
    W_JAY_HAPPY,  /* face petted */
    W_JAY_FLIP,   /* egg unlocks */
    W_JAY_SPIN,
    W_JAY_WAVE,
    W_JAY_BLINK,  /* idle quirks */
    W_JAY_TILT,
    W_JAY_CREST,
    W_JAY_YAWN,
    W_JAY_TRICKS
};

enum {
    W_JAY_STILL,  /* never moves on his own (cards) */
    W_JAY_IDLE,   /* rests, with a quirk every several seconds */
    W_JAY_LISTEN, /* Muse: head cocked, watching */
    W_JAY_THINK,  /* Muse: looking up */
    W_JAY_SPEAK,  /* Muse: beak moves with w_jay_level() */
    W_JAY_SLEEP,  /* eyes shut, his colours darker */
    W_JAY_CALM,   /* the clock: only blinks, so its big Jay costs next to nothing */
    W_JAY_GLAD,   /* wings up and laughing, held still */
};

enum { W_JAY_EV_START, W_JAY_EV_CATCH, W_JAY_EV_END, W_JAY_EV_NAP, W_JAY_EV_WOKE };
typedef void (*w_jay_cb_t)(int ev, int trick);

/* body_px is the width of his round body in pixels (125 on the Jay screen, as
 * in the design). The object is 2 x body_px wide and 2.1 x tall, with
 * room for a hop. */
lv_obj_t *w_jay_create(lv_obj_t *parent, int body_px);
void w_jay_mode(lv_obj_t *jay, int mode);
/* He has only black behind him (what is before him may be anything): cheaper
 * to draw. Right after w_jay_create(). */
void w_jay_on_black(lv_obj_t *jay);
/* The screen went dark, or came back: every Jay stops moving, or starts again. */
void w_jay_dark(bool dark);
/* Starts a trick now, replacing one in flight. */
void w_jay_trick(lv_obj_t *jay, int trick);
int w_jay_current(lv_obj_t *jay);
void w_jay_on_event(lv_obj_t *jay, w_jay_cb_t cb);
/* Taps and holds on Jay do tricks (the Jay screen). */
void w_jay_touchable(lv_obj_t *jay, bool on);
void w_jay_hat(lv_obj_t *jay, int hat); /* 0 none, 1 party hat, 2 crown, 3 beanie, 4 the wizard: hat, glasses, scarf */
/* His feathers, for every Jay on the watch: 0 blue, then W_JAY_COLOURS - 1
 * others. Only the fill colours change, so a frame costs the same. */
#define W_JAY_COLOURS 5
void w_jay_colour(int colour);
void w_jay_level(lv_obj_t *jay, int level); /* 0-100, how loud Muse is speaking */
/* The clock's walker and peanut, px square. */
enum { W_PIC_WALKER, W_PIC_NUT };
lv_obj_t *w_jay_picture(lv_obj_t *parent, int which, int px);
/* Trick lengths in milliseconds (same as the round watch's TRICK_LEN). */
int w_jay_trick_ms(int trick);
/* For the efficiency numbers: frames drawn and pixels invalidated so far. */
void w_jay_stats(uint32_t *frames, uint32_t *pixels);

#ifdef __cplusplus
}
#endif

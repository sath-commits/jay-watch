/* SPDX-License-Identifier: Apache-2.0 */
/* BOOT (GPIO0, low = pressed) and PWR (GPIO10, high = pressed).
 *
 * The board file debounces both on the SDK's input task and calls
 * muse_watch_button() with each edge; the input task itself gets no button
 * events under CONFIG_WATCH_APP (board_waveshare_s3_206.c). The edges wait in
 * a small ring until the LVGL task hands them to w_ui_key(), where the
 * two-button rules live. Muse's talk comes back out of those rules as
 * w_port_t.talk and reaches the SDK through muse_input_touch_talk().
 *
 * A press with the screen off wakes it and is delivered after w_ui_wake(key),
 * which swallows that press, so the UI sees a matching down and up.
 *
 * The one press that bypasses the UI: while the Muse app waits for a pairing
 * confirmation, BOOT confirms it (the SDK's fresh-press rule applies).
 *
 * Unverified: that GPIO10 really reads high while PWR is held, and that it
 * wakes the chip from light sleep. */
#include <stdatomic.h>

#include "muse_input.h"
#include "muse_watch.h"
#include "w_plat.h"

#define RING 16   /* power of two */

static atomic_uint s_head, s_tail;   /* written by the input task / the LVGL task */
static uint8_t s_ring[RING];         /* bit0 key, bit1 down */
static atomic_bool s_listening = true;
static atomic_uint s_presses;

void muse_watch_button(int key, bool down)
{
    static bool pairing_press;
    if (down) {
        atomic_fetch_add(&s_presses, 1);
    }
    if (!w_plat_ui_started()) {
        return;
    }
    if (key == W_KEY_BOOT) {
        if (down) {
            w_net_muse_soon();   /* she may be about to talk to Muse */
        }
        if (down && w_pair_wants_boot()) {
            pairing_press = true;
            muse_input_touch_talk(true);
            return;
        }
        if (!down && pairing_press) {
            pairing_press = false;
            muse_input_touch_talk(false);
            return;
        }
    }
    if (!atomic_load(&s_listening)) {
        if (!down) {
            return;   /* the release of a press from before the screen went off */
        }
        atomic_store(&s_listening, true);
        w_screen_on(key);
    }
    unsigned head = atomic_load(&s_head);
    if (head - atomic_load(&s_tail) >= RING) {
        return;   /* the UI is not draining: drop rather than block the input task */
    }
    s_ring[head % RING] = (uint8_t)((key & 1) | (down ? 2 : 0));
    atomic_store(&s_head, head + 1);
}

void w_buttons_drain(void)
{
    unsigned tail = atomic_load(&s_tail);
    while (tail != atomic_load(&s_head)) {
        uint8_t e = s_ring[tail % RING];
        atomic_store(&s_tail, ++tail);
        w_ui_key(e & 1, e & 2);
    }
}

void w_buttons_forget(void)
{
    atomic_store(&s_listening, false);
    atomic_store(&s_tail, atomic_load(&s_head));
}

void w_buttons_listen(void)
{
    atomic_store(&s_listening, true);
}

uint32_t w_buttons_presses(void)
{
    return atomic_load(&s_presses);
}

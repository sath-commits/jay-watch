/* SPDX-License-Identifier: Apache-2.0 */
/* The screens, one file each (scr_*.c). */
#pragma once

#include "w_ui.h"

extern const w_screen_t w_scr_clock, w_scr_apps, w_scr_today, w_scr_timer, w_scr_jay, w_scr_nest, w_scr_week,
    w_scr_tickets, w_scr_ticket, w_scr_math, w_scr_words, w_scr_snake, w_scr_steps, w_scr_school, w_scr_countdown,
    w_scr_messages, w_scr_muse, w_scr_card, w_scr_settings, w_scr_torch, w_scr_maze,
    w_scr_wifi, w_scr_wifi_key;

/* Is this screen in the build (its feature switch is on)? */
bool w_ui_has(int id);

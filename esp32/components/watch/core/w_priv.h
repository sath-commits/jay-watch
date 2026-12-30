/* SPDX-License-Identifier: Apache-2.0 */
/* Shared internals of the watch core. Not for ui/ or plat/. */
#pragma once

/* Big, rarely touched tables go to external RAM on the watch, so the chip's
 * small internal RAM stays free for the radio and TLS. Nothing marked this
 * way is touched from an interrupt. On the host it means nothing. */
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define W_BIG_BSS EXT_RAM_BSS_ATTR
#else
#define W_BIG_BSS
#endif

#include <stdio.h>
#include <string.h>

#include "w_core.h"

#define W__LEN(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* Reminder slots of the two alarms (after the activities). */
#define W__SLOT_WAKE W_MAX_ACT
#define W__SLOT_BED (W_MAX_ACT + 1)
#define W__SLOTS (W_MAX_ACT + 2)

/* ---- w_state.c ---- */
void w__dirty(void);
uint32_t w__crc32(const uint8_t *p, size_t n);
/* Rolls the day, week and hour over if the clock moved past them. What became
 * due is kept for the next w_tick(). Mutators call it first, so a change just
 * after midnight never lands in yesterday. */
void w__roll(void);

/* ---- w_time.c ---- */
/* Today's weekday, -1 while the clock is not valid. */
int w__wday(void);
/* Is minute m inside [start, end), where the range may wrap midnight? */
bool w__in_range(int m, int start, int end);

/* ---- w_rand.c ---- */
/* Uniform in 0 .. n-1 (0 when n is 0). */
uint32_t w__rand_n(uint32_t n);

/* ---- w_json.c ---- */
/* Checks that json[0..len) is one complete value (an object when want_obj)
 * and nothing else, and points *out at it. */
bool w__json_doc(const char *json, size_t len, bool want_obj, w_json_t *out);
bool w__json_starts(const w_json_t *v, char c);

/* ---- w_log.c ---- */
/* Called after the state was loaded or reset: lines the held events' numbers
 * up with state log_next_seq. */
void w__log_state_loaded(void);

/* ---- w_today.c ---- */
bool w__act_on(const w_act_t *a, int wday);
int w__done_index(uint16_t id);
/* Marks a Must do / Practice activity finished now. False if it already is. */
bool w__finish_activity(const w_act_t *a, bool by_timer, int minutes);
void w__chore_recheck(void);
/* Today's must-dos still open: fills up to max ids, returns how many are open. */
int w__open_musts(uint16_t *ids, int max);

/* ---- w_remind.c ---- */
unsigned w__remind_tick(const w_time_t *now);
/* Carries the reminder stages over to a new activity list (by id). old_id and
 * old_at are the ids and reminder times of the list it replaces. */
void w__remind_remap(const uint16_t *old_id, const int16_t *old_at, int n_old, const w_cfg_t *neu);
void w__remind_drop_current(void);

/* ---- w_steps.c ---- */
void w__steps_flush(void);
void w__sleep_tick(const w_time_t *now);

/* Bonus number seq from a sync: added once, whatever is sent twice. */
void w__bonus_add(uint16_t seq, int n, const char *why, int game_min);
void w__game_time_add(int minutes); /* today's Snake and maze time */

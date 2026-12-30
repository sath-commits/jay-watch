/* SPDX-License-Identifier: Apache-2.0 */
/* Steps, active minutes and movement-based sleep. */
#include "w_priv.h"

/* A brisk walk is about this many steps a minute: used to turn the steps of a
 * stretch asleep into active minutes. */
#define W__STEPS_PER_ACTIVE_MIN 100u
#define W__ACTIVE_STEPS 60u
/* With no bedtime quiet hours set, last night's sleep is logged from this minute. */
#define W__SLEEP_LOG_AT (9 * 60)
/* ... and in either case only within this long after it. */
#define W__SLEEP_LOG_WINDOW 360
/* Reports further apart than this are not one night. */
#define W__SLEEP_GAP_S (3 * 3600)

void w_steps_report(uint32_t chip_total)
{
    w__roll();
    w_state_t *st = w_state();
    if (chip_total == st->steps_chip) {
        return;
    }
    /* A count below the last one means the chip restarted from 0. */
    const uint32_t delta = chip_total > st->steps_chip ? chip_total - st->steps_chip : chip_total;
    st->steps_chip = chip_total;
    st->steps += delta;
    w__dirty();
}

void w_steps_minute(uint32_t steps_in_minute)
{
    w__roll();
    w_state_t *st = w_state();
    const uint32_t now = w_clock_valid() ? (uint32_t)w_clock_utc() : 0;
    uint32_t minutes = 1;
    if (now != 0 && st->steps_min_t != 0 && now > st->steps_min_t) {
        minutes = (now - st->steps_min_t + 30u) / 60u;
        if (minutes < 1) {
            minutes = 1;
        }
    }
    if (st->steps_min_t != now) {
        st->steps_min_t = now;
        w__dirty();
    }
    if (steps_in_minute < W__ACTIVE_STEPS) {
        return;
    }
    uint32_t active = 1;
    if (minutes > 1) {
        /* Several minutes at once (the watch slept): an estimate. */
        active = (steps_in_minute + W__STEPS_PER_ACTIVE_MIN / 2u) / W__STEPS_PER_ACTIVE_MIN;
        if (active < 1) {
            active = 1;
        }
        if (active > minutes) {
            active = minutes;
        }
    }
    const uint32_t total = st->active_min + active;
    st->active_min = (uint16_t)(total > 1440u ? 1440u : total);
    w__dirty();
}

void w__steps_flush(void)
{
    w_state_t *st = w_state();
    const uint32_t steps = st->steps > st->steps_logged ? st->steps - st->steps_logged : 0;
    const int active = st->active_min > st->active_logged ? st->active_min - st->active_logged : 0;
    st->steps_logged = st->steps;
    st->active_logged = st->active_min;
    if (steps != 0 || active != 0) {
        /* An hour with nothing in it is not logged. */
        w_log("stp", (int32_t)(steps > (uint32_t)INT32_MAX ? (uint32_t)INT32_MAX : steps), active, 0);
    }
}

void w_steps_log_hour(void)
{
    w__roll();
    w__steps_flush();
}

bool w_health_targets_on(void)
{
    const w_state_t *st = w_state();
    if (st->first_day == 0 || !w_clock_valid()) {
        return false;
    }
    w_time_t now;
    w_clock_now(&now);
    return w_days_between(st->first_day, now.ymd) >= 13; /* the 14th day */
}

/* ---- sleep --------------------------------------------------------------- */

void w_sleep_report(bool moved)
{
    if (!w_clock_valid()) {
        return;
    }
    w_state_t *st = w_state();
    const uint32_t now = (uint32_t)w_clock_utc();
    const bool fresh = st->slp_last == 0 || now < st->slp_last || now - st->slp_last > W__SLEEP_GAP_S;
    if (fresh) {
        /* A new night: forget the last one's stretches. */
        st->slp_run_start = 0;
        st->slp_best_start = 0;
        st->slp_best_end = 0;
    }
    if (moved) {
        st->slp_run_start = 0;
    } else {
        if (st->slp_run_start == 0) {
            /* Still since the last report, when there was one. */
            st->slp_run_start = fresh ? now : st->slp_last;
        }
        if (now - st->slp_run_start > st->slp_best_end - st->slp_best_start) {
            st->slp_best_start = st->slp_run_start;
            st->slp_best_end = now;
        }
    }
    st->slp_last = now;
    w__dirty();
}

void w__sleep_tick(const w_time_t *now)
{
    w_state_t *st = w_state();
    if (st->slp_best_end == 0) {
        return;
    }
    const int up = w_cfg()->set.qb_end;
    const int at = up >= 0 ? up : W__SLEEP_LOG_AT;
    int since = now->minute_of_day - at;
    if (since < 0) {
        since += 1440;
    }
    if (since >= W__SLEEP_LOG_WINDOW || (uint32_t)w_clock_utc() < st->slp_best_end) {
        return;
    }
    if (st->slp_best_end > st->slp_best_start) {
        st->sleep_start = st->slp_best_start;
        st->sleep_end = st->slp_best_end;
        w_log("slp", (int32_t)st->sleep_start, (int32_t)st->sleep_end, 0);
    }
    st->slp_run_start = 0;
    st->slp_best_start = 0;
    st->slp_best_end = 0;
    st->slp_last = 0;
    w__dirty();
}

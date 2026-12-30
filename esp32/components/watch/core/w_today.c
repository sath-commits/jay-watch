/* SPDX-License-Identifier: Apache-2.0 */
/* The Today list, ticks and the timer.
 *
 * done[] holds only Must do and Practice items finished today. A Track only
 * timer adds its minutes to read_min and is never in done[], so
 * w_today_is_done() is always false for it: its display is the minutes read. */
#include "w_priv.h"

bool w__act_on(const w_act_t *a, int wday)
{
    return wday >= 0 && wday < 7 && (((unsigned)a->days >> wday) & 1u) != 0;
}

int w__done_index(uint16_t id)
{
    const w_state_t *st = w_state();
    for (int i = 0; i < st->n_done && i < W_MAX_ACT; i++) {
        if (st->done[i].id == id) {
            return i;
        }
    }
    return -1;
}

int w_today_list(int group, uint16_t *ids, int max)
{
    const w_cfg_t *c = w_cfg();
    const int wd = w__wday();
    int n = 0;
    for (int i = 0; i < c->n_act && n < max; i++) {
        if (c->act[i].group == group && w__act_on(&c->act[i], wd)) {
            if (ids) {
                ids[n] = c->act[i].id;
            }
            n++;
        }
    }
    return n;
}

bool w_today_is_done(uint16_t id)
{
    return w__done_index(id) >= 0;
}

/* Counts today's items of the groups in mask (bit per W_GRP_*): all and done. */
static void count(unsigned mask, int *total, int *done)
{
    const w_cfg_t *c = w_cfg();
    const int wd = w__wday();
    *total = 0;
    *done = 0;
    for (int i = 0; i < c->n_act; i++) {
        const w_act_t *a = &c->act[i];
        if (a->group > W_GRP_TRACK || !((mask >> a->group) & 1u) || !w__act_on(a, wd)) {
            continue;
        }
        (*total)++;
        if (w__done_index(a->id) >= 0) {
            (*done)++;
        }
    }
}

int w_today_must_total(void)
{
    int total, done;
    count(1u << W_GRP_MUST, &total, &done);
    return total;
}

int w_today_must_done(void)
{
    int total, done;
    count(1u << W_GRP_MUST, &total, &done);
    return done;
}

bool w_today_musts_done(void)
{
    int total, done;
    count(1u << W_GRP_MUST, &total, &done);
    return done >= total;
}

int w_today_total(void)
{
    int total, done;
    count((1u << W_GRP_MUST) | (1u << W_GRP_PRACTICE), &total, &done);
    return total;
}

int w_today_done(void)
{
    int total, done;
    count((1u << W_GRP_MUST) | (1u << W_GRP_PRACTICE), &total, &done);
    return done;
}

int w_today_peanuts_earned(void)
{
    /* Each entry of done[] earned one, and an untick takes its entry away. */
    return w_state()->n_done;
}

int w__open_musts(uint16_t *ids, int max)
{
    const w_cfg_t *c = w_cfg();
    const int wd = w__wday();
    int open = 0;
    for (int i = 0; i < c->n_act; i++) {
        const w_act_t *a = &c->act[i];
        if (a->group == W_GRP_MUST && w__act_on(a, wd) && w__done_index(a->id) < 0) {
            if (ids && open < max) {
                ids[open] = a->id;
            }
            open++;
        }
    }
    return open;
}

/* The days this week an activity was finished: +1 or -1. */
static void week_count(uint16_t id, int delta)
{
    w_state_t *st = w_state();
    for (int i = 0; i < st->n_wk && i < W_MAX_ACT; i++) {
        if (st->wk[i].id != id) {
            continue;
        }
        if (delta > 0) {
            if (st->wk[i].count < 7) {
                st->wk[i].count++;
            }
        } else if (st->wk[i].count > 1) {
            st->wk[i].count--;
        } else {
            st->wk[i] = st->wk[st->n_wk - 1];
            st->n_wk--;
        }
        return;
    }
    if (delta > 0 && st->n_wk < W_MAX_ACT) {
        st->wk[st->n_wk].id = id;
        st->wk[st->n_wk].count = 1;
        st->n_wk++;
    }
}

void w__chore_recheck(void)
{
    w_state_t *st = w_state();
    int total, done;
    count(1u << W_GRP_MUST, &total, &done);
    /* A day with no must-dos is not a chore day. */
    const bool all = total > 0 && done >= total;
    if (all && !st->chore_day_counted) {
        if (st->chore_days < 7) {
            st->chore_days++;
        }
        st->chore_day_counted = 1;
        w__dirty();
    } else if (!all && st->chore_day_counted) {
        if (st->chore_days > 0) {
            st->chore_days--;
        }
        st->chore_day_counted = 0;
        w__dirty();
    }
}

bool w__finish_activity(const w_act_t *a, bool by_timer, int minutes)
{
    w_state_t *st = w_state();
    if (w__done_index(a->id) >= 0 || st->n_done >= W_MAX_ACT) {
        return false;
    }
    w_done_t *d = &st->done[st->n_done++];
    d->id = a->id;
    d->t = (uint32_t)w_clock_utc();
    d->by_timer = by_timer;
    if (st->peanuts < 32767) {
        st->peanuts++;
    }
    w_log("done", a->id, by_timer ? minutes : 0, by_timer ? 1 : 0);
    w_log("pn", 1, st->peanuts, 1);
    week_count(a->id, +1);
    w__chore_recheck();
    w__dirty();
    return true;
}

bool w_today_tick(uint16_t id)
{
    w__roll();
    const w_act_t *a = w_cfg_act(id);
    if (!a || a->kind != W_KIND_TICK || a->group == W_GRP_TRACK || !w__act_on(a, w__wday())) {
        return false;
    }
    return w__finish_activity(a, false, 0);
}

bool w_today_untick(uint16_t id)
{
    w__roll();
    w_state_t *st = w_state();
    const w_act_t *a = w_cfg_act(id);
    const int i = w__done_index(id);
    if (!a || a->kind != W_KIND_TICK || i < 0 || st->done[i].by_timer || st->peanuts < 1) {
        return false;
    }
    for (int j = i; j + 1 < st->n_done; j++) {
        st->done[j] = st->done[j + 1];
    }
    st->n_done--;
    memset(&st->done[st->n_done], 0, sizeof st->done[0]);
    st->peanuts--;
    w_log("undo", id, 0, 0);
    w_log("pn", -1, st->peanuts, 4);
    week_count(id, -1);
    w__chore_recheck();
    w__dirty();
    return true;
}

/* ---- timer --------------------------------------------------------------- */

bool w_timer_start(uint16_t act_id)
{
    w__roll();
    w_state_t *st = w_state();
    const w_act_t *a = w_cfg_act(act_id);
    if (!w_clock_valid() || !a || a->kind != W_KIND_TIMER || a->minutes == 0 ||
        !w__act_on(a, w__wday())) {
        return false;
    }
    /* A Must do or Practice item counts once a day. */
    if (a->group != W_GRP_TRACK && w__done_index(act_id) >= 0) {
        return false;
    }
    memset(&st->timer, 0, sizeof st->timer);
    st->timer.active = 1;
    st->timer.act_id = act_id;
    st->timer.total_s = (uint16_t)(a->minutes * 60);
    st->timer.end_utc = (uint32_t)(w_clock_utc() + st->timer.total_s);
    w__dirty();
    return true;
}

void w_timer_pause(void)
{
    w_state_t *st = w_state();
    if (st->timer.active != 1) {
        return;
    }
    const int64_t left = (int64_t)st->timer.end_utc - w_clock_utc();
    if (left <= 0) {
        return; /* it is due: the next tick finishes it */
    }
    st->timer.left_s = (uint16_t)(left > st->timer.total_s ? st->timer.total_s : left);
    st->timer.end_utc = 0;
    st->timer.active = 2;
    w__dirty();
}

void w_timer_resume(void)
{
    w_state_t *st = w_state();
    if (st->timer.active != 2 || !w_clock_valid()) {
        return;
    }
    st->timer.end_utc = (uint32_t)(w_clock_utc() + st->timer.left_s);
    st->timer.left_s = 0;
    st->timer.active = 1;
    w__dirty();
}

void w_timer_cancel(void)
{
    w_state_t *st = w_state();
    if (st->timer.active != 0) {
        memset(&st->timer, 0, sizeof st->timer);
        w__dirty();
    }
}

const w_timer_t *w_timer(void)
{
    return &w_state()->timer;
}

int w_timer_left_s(void)
{
    const w_state_t *st = w_state();
    if (st->timer.active == 2) {
        return st->timer.left_s;
    }
    if (st->timer.active == 1) {
        const int64_t left = (int64_t)st->timer.end_utc - w_clock_utc();
        return left <= 0 ? 0 : left > st->timer.total_s ? st->timer.total_s : (int)left;
    }
    return 0;
}

uint16_t w_timer_finish_if_due(void)
{
    w_state_t *st = w_state();
    if (st->timer.active != 1 || !w_clock_valid() || w_clock_utc() < (int64_t)st->timer.end_utc) {
        return 0;
    }
    w__roll();
    const uint16_t id = st->timer.act_id;
    const int minutes = st->timer.total_s / 60;
    memset(&st->timer, 0, sizeof st->timer);
    w__dirty();
    const w_act_t *a = w_cfg_act(id);
    if (!a) {
        return 0; /* the Sheet dropped it while it ran */
    }
    if (a->group == W_GRP_TRACK) {
        const int total = st->read_min + minutes;
        st->read_min = (uint16_t)(total > 65535 ? 65535 : total);
        w_log("read", id, minutes, 0);
    } else {
        /* It counts for the day it ends on, even one it is not listed for. */
        (void)w__finish_activity(a, true, minutes);
    }
    return id;
}

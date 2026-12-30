/* SPDX-License-Identifier: Apache-2.0 */
/* Reminders, the two alarms, quiet and night modes, and the next wake.
 *
 * Slots: one per activity, by its place in the Sheet (state rem_id says which
 * activity a slot's stage belongs to, so a changed Sheet cannot mix them up),
 * then W_MAX_ACT for the wake-up alarm and W_MAX_ACT + 1 for bedtime.
 *
 * rem_stage: 0 waiting, 1 fired once, 2 finished. While a slot is at stage 1,
 * rem_again_at holds the minute of the second buzz (first buzz + 10), with
 * W__UNARMED set until the first card has been answered with "In 10 minutes"
 * or has timed out.
 *
 * A reminder that is noticed more than W__LATE_MIN minutes late is finished
 * without a card. A card left unanswered for W__CARD_S seconds is answered
 * as timed out by the next tick, so a lost answer cannot block the rest. */
#include "w_priv.h"

#define W__UNARMED 0x8000u
#define W__LATE_MIN 30
#define W__AGAIN_MIN 10
#define W__CARD_S 120

static w_reminder_t s_cur;
static bool s_cur_valid;
static int64_t s_cur_since;

/* The minute of the second buzz, without the unarmed mark. */
static int again_minute(uint16_t v)
{
    return (int)(v & 0x7FFFu);
}

void w__remind_drop_current(void)
{
    s_cur_valid = false;
}

const w_reminder_t *w_remind_current(void)
{
    return s_cur_valid ? &s_cur : NULL;
}

/* ---- modes --------------------------------------------------------------- */

bool w_school_now(void)
{
    if (!w_clock_valid()) {
        return false;
    }
    const w_set_t *s = &w_cfg()->set;
    w_time_t now;
    w_clock_now(&now);
    return (((unsigned)s->qs_days >> now.wday) & 1u) != 0 &&
           w__in_range(now.minute_of_day, s->qs_start, s->qs_end);
}

bool w_quiet_now(void)
{
    if (w_state()->quiet_toggle) {
        return true;
    }
    if (!w_clock_valid()) {
        return false;
    }
    const w_set_t *s = &w_cfg()->set;
    w_time_t now;
    w_clock_now(&now);
    return w_school_now() || w__in_range(now.minute_of_day, s->qb_start, s->qb_end);
}

bool w_night_now(void)
{
    if (!w_clock_valid()) {
        return false;
    }
    const w_set_t *s = &w_cfg()->set;
    w_time_t now;
    w_clock_now(&now);
    return w__in_range(now.minute_of_day, s->qb_start, s->qb_end);
}

int w_brightness(void)
{
    if (w_night_now()) {
        return 0;
    }
    const int own = w_state()->brightness;
    const int v = own != 255 ? own : w_cfg()->set.brightness;
    return v > 2 ? 2 : v;
}

int w_screen_timeout_s(bool in_game)
{
    if (in_game) {
        return 15;
    }
    const int s = w_cfg()->set.screen_s;
    return s < 3 ? 3 : s > 60 ? 60 : s;
}

bool w_sync_allowed_now(void)
{
    return !w_night_now() && !w_school_now();
}

/* ---- slots --------------------------------------------------------------- */

/* The minute a slot fires at, -1 when it has nothing to fire today. Keeps
 * rem_id in step with the activity list. */
static int slot_minute(int slot, int wday)
{
    const w_cfg_t *c = w_cfg();
    w_state_t *st = w_state();
    if (slot == W__SLOT_WAKE) {
        return c->set.wake;
    }
    if (slot == W__SLOT_BED) {
        return c->set.bed;
    }
    if (slot >= c->n_act) {
        return -1;
    }
    const w_act_t *a = &c->act[slot];
    if (st->rem_id[slot] != a->id) {
        /* The stage here was another activity's. */
        st->rem_id[slot] = a->id;
        st->rem_stage[slot] = 0;
        st->rem_again_at[slot] = 0;
        w__dirty();
    }
    if (a->remind_at < 0 || !w__act_on(a, wday) || w__done_index(a->id) >= 0) {
        return -1;
    }
    return a->remind_at;
}

void w__remind_remap(const uint16_t *old_id, const int16_t *old_at, int n_old, const w_cfg_t *neu)
{
    w_state_t *st = w_state();
    uint8_t stage[W_MAX_ACT];
    uint16_t again[W_MAX_ACT];
    uint16_t ids[W_MAX_ACT];
    memset(stage, 0, sizeof stage);
    memset(again, 0, sizeof again);
    memset(ids, 0, sizeof ids);
    for (int i = 0; i < neu->n_act && i < W_MAX_ACT; i++) {
        const w_act_t *a = &neu->act[i];
        ids[i] = a->id;
        for (int j = 0; j < W_MAX_ACT; j++) {
            if (st->rem_id[j] != a->id) {
                continue;
            }
            /* A reminder moved to another time starts over. */
            bool same_time = true;
            for (int k = 0; k < n_old; k++) {
                if (old_id[k] == a->id && old_at[k] != a->remind_at) {
                    same_time = false;
                }
            }
            if (same_time) {
                stage[i] = st->rem_stage[j];
                again[i] = st->rem_again_at[j];
            }
            break;
        }
    }
    memcpy(st->rem_stage, stage, sizeof stage);
    memcpy(st->rem_again_at, again, sizeof again);
    memcpy(st->rem_id, ids, sizeof ids);
    if (s_cur_valid && s_cur.slot < W_MAX_ACT) {
        /* The card on show follows its activity, or goes with it. */
        s_cur_valid = false;
        for (int i = 0; i < neu->n_act && i < W_MAX_ACT; i++) {
            if (neu->act[i].id == (uint16_t)s_cur.act_id) {
                s_cur.slot = (int16_t)i;
                s_cur_valid = true;
            }
        }
    }
    w__dirty();
}

/* "Time for piano": the first letter goes lower case when it is the name's
 * only capital, so "Piano" reads as a word in the sentence while "TV time"
 * and "Read with Mom" stay as the Sheet has them. */
static void card_title(const w_act_t *a, char *out, size_t n)
{
    char name[W_NAME_LEN];
    memcpy(name, a->name, sizeof name);
    name[sizeof name - 1] = '\0';
    if (name[0] >= 'A' && name[0] <= 'Z') {
        bool other = false;
        for (const char *p = name + 1; *p; p++) {
            other = other || (*p >= 'A' && *p <= 'Z');
        }
        if (!other) {
            name[0] = (char)(name[0] - 'A' + 'a');
        }
    }
    snprintf(out, n, "Time for %s", name);
}

static void make_card(int slot, int minute, bool second)
{
    const w_cfg_t *c = w_cfg();
    char clock[12];
    memset(&s_cur, 0, sizeof s_cur);
    s_cur.slot = (int16_t)slot;
    s_cur.second = second;
    w_fmt_clock_ampm(minute, clock, sizeof clock);
    if (slot == W__SLOT_WAKE) {
        s_cur.act_id = -1;
        snprintf(s_cur.title, sizeof s_cur.title, "Good morning");
        snprintf(s_cur.detail, sizeof s_cur.detail, "%s", clock);
        s_cur.sound = true; /* the wake-up alarm always sounds */
    } else if (slot == W__SLOT_BED) {
        s_cur.act_id = -2;
        snprintf(s_cur.title, sizeof s_cur.title, "Time for bed");
        snprintf(s_cur.detail, sizeof s_cur.detail, "%s", clock);
        s_cur.sound = !w_quiet_now();
    } else {
        const w_act_t *a = &c->act[slot];
        s_cur.act_id = (int16_t)a->id; /* ids above 32767 wrap: read it as uint16_t */
        card_title(a, s_cur.title, sizeof s_cur.title);
        s_cur.is_timer = a->kind == W_KIND_TIMER;
        s_cur.earns_peanut = a->group != W_GRP_TRACK;
        if (s_cur.is_timer) {
            snprintf(s_cur.detail, sizeof s_cur.detail, "%s, %d minute%s", clock, (int)a->minutes,
                     a->minutes == 1 ? "" : "s");
        } else {
            snprintf(s_cur.detail, sizeof s_cur.detail, "%s", clock);
        }
        s_cur.sound = !w_quiet_now();
    }
    s_cur_valid = true;
    s_cur_since = w_clock_utc();
}

/* What goes in the log for a slot: the activity id, -1 or -2. */
static int32_t slot_log_id(int slot)
{
    if (slot == W__SLOT_WAKE) {
        return -1;
    }
    if (slot == W__SLOT_BED) {
        return -2;
    }
    return w_cfg()->act[slot].id;
}

unsigned w__remind_tick(const w_time_t *now)
{
    w_state_t *st = w_state();
    const int m = now->minute_of_day;
    if (s_cur_valid) {
        if (w_clock_utc() - s_cur_since < W__CARD_S && w_clock_utc() >= s_cur_since) {
            return 0; /* one card at a time */
        }
        w_remind_answer(3);
    }
    for (int slot = 0; slot < W__SLOTS; slot++) {
        const int at = slot_minute(slot, now->wday);
        if (at < 0) {
            continue;
        }
        if (st->rem_stage[slot] == 0) {
            if (m < at) {
                continue;
            }
            if (m - at > W__LATE_MIN) {
                st->rem_stage[slot] = 2; /* too late to be useful */
                w__dirty();
                continue;
            }
            st->rem_stage[slot] = 1;
            st->rem_again_at[slot] = (uint16_t)((unsigned)(m + W__AGAIN_MIN) | W__UNARMED);
            make_card(slot, at, false);
        } else if (st->rem_stage[slot] == 1) {
            /* (An unarmed slot with no card on show lost its answer: it is
             * treated as timed out.) */
            const int again = again_minute(st->rem_again_at[slot]);
            if (m < again) {
                continue;
            }
            st->rem_stage[slot] = 2;
            w__dirty();
            if (m - again > W__LATE_MIN) {
                continue;
            }
            make_card(slot, at, true);
        } else {
            continue;
        }
        w_log("rem", slot_log_id(slot), 0, 0);
        w__dirty();
        return W_DUE_REMINDER;
    }
    return 0;
}

void w_remind_answer(int action)
{
    if (!s_cur_valid) {
        return;
    }
    w_state_t *st = w_state();
    const int slot = s_cur.slot;
    const bool second = s_cur.second;
    const bool is_timer = s_cur.is_timer;
    const int32_t log_id = slot_log_id(slot);
    s_cur_valid = false;
    if (action < 1 || action > 3) {
        action = 3;
    }
    w_log("rem", log_id, action, 0);
    if (action == 1) {
        st->rem_stage[slot] = 2;
        if (is_timer && slot < W_MAX_ACT) {
            (void)w_timer_start(w_cfg()->act[slot].id);
        }
    } else if (!second && st->rem_stage[slot] == 1) {
        const int again = again_minute(st->rem_again_at[slot]);
        if (again >= 1440) {
            st->rem_stage[slot] = 2; /* the second buzz would be tomorrow */
        } else {
            st->rem_again_at[slot] = (uint16_t)again;
        }
    } else {
        st->rem_stage[slot] = 2;
    }
    w__dirty();
}

bool w_remind_next(char *name, size_t n, int *minute_of_day)
{
    if (!w_clock_valid()) {
        return false;
    }
    const w_cfg_t *c = w_cfg();
    const w_state_t *st = w_state();
    w_time_t now;
    w_clock_now(&now);
    int best = -1, best_slot = -1;
    for (int slot = 0; slot < W__SLOTS; slot++) {
        const int at = slot_minute(slot, now.wday);
        if (at < now.minute_of_day || st->rem_stage[slot] != 0) {
            continue;
        }
        if (best < 0 || at < best) {
            best = at;
            best_slot = slot;
        }
    }
    if (best < 0) {
        return false;
    }
    if (name && n > 0) {
        const char *src = best_slot == W__SLOT_WAKE  ? "Wake up"
                          : best_slot == W__SLOT_BED ? "Bedtime"
                                                     : c->act[best_slot].name;
        snprintf(name, n, "%s", src);
    }
    if (minute_of_day) {
        *minute_of_day = best;
    }
    return true;
}

int w_next_wake_s(void)
{
    if (!w_clock_valid()) {
        return 3600;
    }
    const w_state_t *st = w_state();
    w_time_t now;
    w_clock_now(&now);
    const int m = now.minute_of_day;
    const int sod = m * 60 + now.sec;
    int best = 3600 - sod % 3600; /* the top of the hour */
    if (86400 - sod < best) {
        best = 86400 - sod;       /* local midnight */
    }
    if (st->timer.active == 1) {
        const int64_t left = (int64_t)st->timer.end_utc - w_clock_utc();
        if (left < best) {
            best = left < 1 ? 1 : (int)left;
        }
    }
    const int dl = w_cfg()->set.deadline;
    if (!st->deadline_done && dl >= 0 && dl * 60 - sod < best) {
        best = dl * 60 - sod;
    }
    for (int slot = 0; slot < W__SLOTS; slot++) {
        const int at = slot_minute(slot, now.wday);
        int due;
        if (at < 0 || st->rem_stage[slot] >= 2) {
            continue;
        }
        if (st->rem_stage[slot] == 0) {
            if (m - at > W__LATE_MIN) {
                continue;
            }
            due = at;
        } else {
            if ((st->rem_again_at[slot] & W__UNARMED) && s_cur_valid && s_cur.slot == slot) {
                continue; /* its card is on show: the answer comes first */
            }
            due = again_minute(st->rem_again_at[slot]);
        }
        if (due * 60 - sod < best) {
            best = due * 60 - sod;
        }
    }
    return best < 1 ? 1 : best > 3600 ? 3600 : best;
}

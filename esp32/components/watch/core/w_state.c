/* SPDX-License-Identifier: Apache-2.0 */
/* The persistent state: the one static struct, its save blob (the struct and
 * a CRC32), the dirty flag, and w_tick() with the day, week and hour
 * rollover. */
#include "w_priv.h"

static w_state_t s_st;
static bool s_init;
static bool s_dirty;
static unsigned s_pending; /* W_DUE_* found by w__roll(), kept for w_tick() */

static void reset_fields(void)
{
    memset(&s_st, 0, sizeof s_st);
    s_st.version = W_STATE_VERSION;
    s_st.math_level = 1;
    s_st.brightness = 255; /* follow the Sheet */
    s_st.rng = 0x9E3779B9u;
}

w_state_t *w_state(void)
{
    if (!s_init) {
        s_init = true;
        reset_fields();
    }
    return &s_st;
}

void w_state_reset(void)
{
    s_init = true;
    reset_fields();
    s_pending = 0;
    s_dirty = true;
    w__remind_drop_current();
    /* Events still held keep their numbers: numbering never goes backwards. */
    w__log_state_loaded();
}

void w_state_fresh(void)
{
    const uint32_t chip = w_state()->steps_chip;
    const uint16_t bonus = w_state()->bonus_seq; /* or old bonuses would come again */
    w_state_reset();
    s_st.steps_chip = chip;
    s_st.bonus_seq = bonus;
    w_log("sys", 11, 0, 0);
}

void w__dirty(void)
{
    s_dirty = true;
}

void w_state_mark_dirty(void)
{
    s_dirty = true;
}

bool w_state_dirty(void)
{
    return s_dirty;
}

void w_state_clear_dirty(void)
{
    s_dirty = false;
}

uint32_t w__crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

size_t w_state_save(uint8_t *buf, size_t n)
{
    if (!buf || n < W_STATE_BLOB_SIZE) {
        return 0;
    }
    memcpy(buf, w_state(), sizeof s_st);
    const uint32_t crc = w__crc32(buf, sizeof s_st);
    uint8_t *p = buf + sizeof s_st;
    p[0] = (uint8_t)crc;
    p[1] = (uint8_t)(crc >> 8);
    p[2] = (uint8_t)(crc >> 16);
    p[3] = (uint8_t)(crc >> 24);
    return W_STATE_BLOB_SIZE;
}

bool w_state_load(const uint8_t *buf, size_t n)
{
    bool ok = buf != NULL && n == W_STATE_BLOB_SIZE;
    if (ok) {
        const uint8_t *p = buf + sizeof s_st;
        const uint32_t crc = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
                             ((uint32_t)p[3] << 24);
        ok = crc == w__crc32(buf, sizeof s_st);
    }
    if (ok) {
        memcpy(&s_st, buf, sizeof s_st);
        /* A blob that passes the checksum can still be from another build. */
        ok = s_st.version == W_STATE_VERSION && s_st.n_done <= W_MAX_ACT && s_st.n_wk <= W_MAX_ACT &&
             s_st.n_tkt <= W_MAX_REW && s_st.timer.active <= 2;
    }
    if (!ok) {
        w_state_reset();
        return false;
    }
    s_init = true;
    s_st.words_day[sizeof s_st.words_day - 1] = '\0';
    s_pending = 0;
    s_dirty = false;
    w__remind_drop_current();
    w__log_state_loaded();
    return true;
}

/* ---- rollover ------------------------------------------------------------ */

static void new_day(w_state_t *st)
{
    st->n_done = 0;
    memset(st->done, 0, sizeof st->done);
    st->read_min = 0;
    st->snake_s = 0;
    st->snake_bonus_s = 0;
    st->deadline_done = 0;
    st->chore_day_counted = 0;
    memset(st->rem_stage, 0, sizeof st->rem_stage);
    memset(st->rem_again_at, 0, sizeof st->rem_again_at);
    st->steps = 0;
    st->active_min = 0;
    st->steps_logged = 0;
    st->active_logged = 0;
}

static void new_week(w_state_t *st)
{
    st->n_wk = 0;
    memset(st->wk, 0, sizeof st->wk);
    st->chore_days = 0;
    st->n_tkt = 0;
    memset(st->tkt, 0, sizeof st->tkt);
    st->egg_hatched = 0;
}

void w__roll(void)
{
    if (!w_clock_valid()) {
        return;
    }
    w_state_t *st = w_state();
    w_time_t now;
    w_clock_now(&now);
    if (st->day != now.ymd) {
        const bool first = st->day == 0;
        if (!first) {
            /* The steps of the last hour belong to the day that ended. */
            w__steps_flush();
            s_pending |= W_DUE_DAY;
        }
        new_day(st);
        st->day = now.ymd;
        w__remind_drop_current();
        /* A watch first switched on after the deadline raises no alarm. */
        const int dl = w_cfg()->set.deadline;
        if (first && dl >= 0 && now.minute_of_day >= dl) {
            st->deadline_done = 1;
        }
        w__dirty();
    }
    if (st->week != now.yyyyww) {
        new_week(st);
        st->week = now.yyyyww;
        w__dirty();
    }
    const int64_t local = w_clock_utc() + w_clock_off();
    const uint32_t hour = local > 0 ? (uint32_t)(local / 3600) : 0;
    if (st->hour_mark != hour) {
        if (st->hour_mark != 0) {
            s_pending |= W_DUE_HOUR;
        }
        st->hour_mark = hour;
        w__dirty();
    }
}

unsigned w_tick(void)
{
    if (!w_clock_valid()) {
        return W_DUE_NONE;
    }
    w__roll();
    unsigned due = s_pending;
    s_pending = 0;

    if (w_timer_finish_if_due() != 0) {
        due |= W_DUE_TIMER;
    }

    w_state_t *st = w_state();
    w_time_t now;
    w_clock_now(&now);

    /* The must-do deadline: once a day, at or after its minute. */
    const int dl = w_cfg()->set.deadline;
    if (!st->deadline_done && dl >= 0 && now.minute_of_day >= dl) {
        uint16_t ids[8];
        const int open = w__open_musts(ids, W__LEN(ids));
        st->deadline_done = 1;
        w__dirty();
        if (open > 0) {
            w_log_list("dl", open, ids, open < W__LEN(ids) ? open : W__LEN(ids));
            due |= W_DUE_DEADLINE;
        }
    }

    w__sleep_tick(&now);
    due |= w__remind_tick(&now);
    return due;
}

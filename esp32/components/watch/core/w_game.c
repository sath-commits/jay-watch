/* SPDX-License-Identifier: Apache-2.0 */
/* Peanuts, Jay's nest, tickets, the weekly quest and its unlocks. */
#include "w_priv.h"

int w_peanuts(void)
{
    return w_state()->peanuts;
}

/* ---- Jay and the nest ---------------------------------------------------- */

#define W__ALBUM_MASK ((1u << W_TREASURES) - 1u)

int w_nest_count(void)
{
    unsigned bits = w_state()->treasures & W__ALBUM_MASK;
    int n = 0;
    for (; bits; bits &= bits - 1u) {
        n++;
    }
    return n;
}

bool w_nest_has(int index)
{
    return index >= 0 && index < W_TREASURES && (((unsigned)w_state()->treasures >> index) & 1u) != 0;
}

bool w_jay_feed(int *treasure)
{
    w__roll();
    w_state_t *st = w_state();
    if (treasure) {
        *treasure = -1;
    }
    if (st->peanuts < 1) {
        return false;
    }
    st->peanuts--;
    w_log("pn", -1, st->peanuts, 2);
    /* One feed in three, and always the 4th in a row without one. */
    const bool lucky = w__rand_n(3) == 0;
    if (lucky || st->feeds_dry >= 3) {
        const int missing = W_TREASURES - w_nest_count();
        int pick = (int)w__rand_n((uint32_t)missing);
        int index = 0;
        for (; index < W_TREASURES; index++) {
            if (!w_nest_has(index) && pick-- == 0) {
                break;
            }
        }
        if (index >= W_TREASURES) {
            index = W_TREASURES - 1; /* cannot happen: an album is never left full */
        }
        st->treasures = (uint16_t)(st->treasures | (1u << index));
        st->feeds_dry = 0;
        /* Albums are numbered from 1 in the log. */
        w_log("tre", st->albums + 1, index, 0);
        if ((st->treasures & W__ALBUM_MASK) == W__ALBUM_MASK) {
            if (st->albums < 255) {
                st->albums++;
            }
            st->treasures = 0;
        }
        if (treasure) {
            *treasure = index;
        }
    } else {
        st->feeds_dry++;
    }
    w__dirty();
    return true;
}

/* ---- a bonus from the parents -------------------------------------------- */

static w_bonus_t s_bonus[5];
static int s_n_bonus;

void w__game_time_add(int minutes)
{
    w_state_t *st = w_state();
    const int bonus = st->snake_bonus_s + minutes * 60;
    st->snake_bonus_s = (uint16_t)(bonus > 65535 ? 65535 : bonus);
}

void w__bonus_add(uint16_t seq, int n, const char *why, int game_min)
{
    w__roll(); /* game time is for today: a day that just ended is closed first */
    w_state_t *st = w_state();
    if (seq <= st->bonus_seq) {
        return;
    }
    st->bonus_seq = seq; /* saved together with the peanuts, so never one without the other */
    w__dirty();
    if (n < 0 || n > 255 || st->peanuts > 32767 - n) {
        return;
    }
    if (n > 0) { /* 0: a treat with no peanuts, only the card */
        st->peanuts = (int16_t)(st->peanuts + n);
        w_log("pn", n, st->peanuts, 5);
    }
    if (game_min > 0) {
        w__game_time_add(game_min > 240 ? 240 : game_min);
    }
    if (s_n_bonus == W__LEN(s_bonus)) {
        memmove(&s_bonus[0], &s_bonus[1], sizeof s_bonus - sizeof s_bonus[0]);
        s_n_bonus--;
    }
    w_bonus_t *b = &s_bonus[s_n_bonus++];
    b->n = (uint8_t)n;
    snprintf(b->why, sizeof b->why, "%s", why ? why : "");
}

bool w_bonus_waiting(void)
{
    return s_n_bonus > 0;
}

bool w_bonus_take(w_bonus_t *out)
{
    if (s_n_bonus == 0) {
        return false;
    }
    *out = s_bonus[0];
    s_n_bonus--;
    memmove(&s_bonus[0], &s_bonus[1], sizeof s_bonus[0] * (size_t)s_n_bonus);
    return true;
}

/* ---- tickets ------------------------------------------------------------- */

static int bought_this_week(uint16_t rew_id)
{
    const w_state_t *st = w_state();
    for (int i = 0; i < st->n_tkt && i < W_MAX_REW; i++) {
        if (st->tkt[i].id == rew_id) {
            return st->tkt[i].count;
        }
    }
    return 0;
}

int w_ticket_check(uint16_t rew_id)
{
    const w_rew_t *r = w_cfg_rew(rew_id);
    if (!r) {
        return W_TKT_UNKNOWN;
    }
    if (!w_today_musts_done()) {
        return W_TKT_LOCKED;
    }
    if (r->weekend_only && w__wday() < 5) {
        return W_TKT_WEEKEND;
    }
    if (r->max_week != 0 && bought_this_week(rew_id) >= r->max_week) {
        return W_TKT_MAX;
    }
    if (w_state()->peanuts < r->peanuts) {
        return W_TKT_PEANUTS;
    }
    return W_TKT_OK;
}

int w_ticket_buy(uint16_t rew_id)
{
    w__roll();
    const int why = w_ticket_check(rew_id);
    if (why != W_TKT_OK) {
        return why;
    }
    w_state_t *st = w_state();
    const w_rew_t *r = w_cfg_rew(rew_id);
    st->peanuts = (int16_t)(st->peanuts - r->peanuts);
    int i = 0;
    for (; i < st->n_tkt && i < W_MAX_REW; i++) {
        if (st->tkt[i].id == rew_id) {
            break;
        }
    }
    if (i < st->n_tkt) {
        if (st->tkt[i].count < 255) {
            st->tkt[i].count++;
        }
    } else if (st->n_tkt < W_MAX_REW) {
        st->tkt[st->n_tkt].id = rew_id;
        st->tkt[st->n_tkt].count = 1;
        st->n_tkt++;
    }
    if (r->snake_min != 0) {
        w__game_time_add(r->snake_min);
    }
    if (r->peanuts != 0) {
        w_log("pn", -(int32_t)r->peanuts, st->peanuts, 3);
    }
    w_log("tkt", rew_id, r->peanuts, 0);
    w__dirty();
    return W_TKT_OK;
}

/* ---- weekly quest -------------------------------------------------------- */

static int week_days_done(uint16_t id)
{
    const w_state_t *st = w_state();
    for (int i = 0; i < st->n_wk && i < W_MAX_ACT; i++) {
        if (st->wk[i].id == id) {
            return st->wk[i].count;
        }
    }
    return 0;
}

static int chore_want(void)
{
    const int rest = w_cfg()->set.rest_days;
    return rest >= 7 ? 1 : 7 - rest;
}

int w_quest_rows(w_quest_row_t *rows, int max)
{
    const w_cfg_t *c = w_cfg();
    int n = 0;
    bool any_must = false;
    for (int i = 0; i < c->n_act; i++) {
        const w_act_t *a = &c->act[i];
        any_must = any_must || a->group == W_GRP_MUST;
        /* At most three activities carry a target: amber, pink, blue. */
        if (a->weekly == 0 || n >= 3 || n >= max) {
            continue;
        }
        if (rows) {
            w_quest_row_t *r = &rows[n];
            const int have = week_days_done(a->id);
            memset(r, 0, sizeof *r);
            memcpy(r->name, a->name, sizeof r->name);
            r->name[sizeof r->name - 1] = '\0';
            r->want = a->weekly;
            r->have = (uint8_t)(have > a->weekly ? a->weekly : have);
            r->colour = (uint8_t)n;
        }
        n++;
    }
    if (any_must && n < max) {
        if (rows) {
            w_quest_row_t *r = &rows[n];
            const int want = chore_want();
            const int have = w_state()->chore_days;
            memset(r, 0, sizeof *r);
            snprintf(r->name, sizeof r->name, "All must-dos done");
            r->want = (uint8_t)want;
            r->have = (uint8_t)(have > want ? want : have);
            r->colour = 3;
        }
        n++;
    }
    return n;
}

bool w_quest_complete(void)
{
    w_quest_row_t rows[4];
    const int n = w_quest_rows(rows, W__LEN(rows));
    for (int i = 0; i < n; i++) {
        if (rows[i].have < rows[i].want) {
            return false;
        }
    }
    return n > 0;
}

int w_quest_days_left(void)
{
    const int wd = w__wday();
    return wd < 0 ? 7 : 7 - wd;
}

int w_quest_rest_left(void)
{
    const w_state_t *st = w_state();
    const int wd = w__wday();
    const int rest = w_cfg()->set.rest_days;
    if (wd < 0) {
        return rest;
    }
    /* The days before today that were not chore days used up rest days. */
    const int chore_before = st->chore_days - (st->chore_day_counted ? 1 : 0);
    const int missed = wd - (chore_before > 0 ? chore_before : 0);
    const int left = rest - (missed > 0 ? missed : 0);
    return left > 0 ? left : 0;
}

bool w_unlocked(int unlock)
{
    return unlock >= 0 && unlock < W_UNLOCK_COUNT && ((w_state()->unlocks >> unlock) & 1u) != 0;
}

const char *w_unlock_name(int unlock)
{
    static const char *const names[W_UNLOCK_COUNT] = {
        "Party hat", "Pink snake",  "Green face",  "Flip trick",
        "Crown",     "Blue snake",  "Purple face", "Spin trick",
        "Beanie",    "Amber snake", "Coral face",  "Wave trick",
    };
    return (unlock >= 0 && unlock < W_UNLOCK_COUNT) ? names[unlock] : "";
}

/* The lowest one she does not have yet; the last one again once all are. */
int w_quest_next_unlock(void)
{
    int unlock = 0;
    while (unlock < W_UNLOCK_COUNT - 1 && w_unlocked(unlock)) {
        unlock++;
    }
    return unlock;
}

const w_treat_t *w_quest_treat(void)
{
    const int i = w_state()->egg_hatched - 2;
    return i >= 0 && i < w_cfg()->n_treat ? &w_cfg()->treat[i] : NULL;
}

int w_quest_hatch(void)
{
    w__roll();
    w_state_t *st = w_state();
    if (st->egg_hatched || !w_quest_complete()) {
        return -1;
    }
    const int unlock = w_quest_next_unlock();
    st->egg_hatched = 1;
    st->unlocks |= 1u << unlock;
    if (w_cfg()->n_treat > 0) {
        /* The list in turn, one a week: never the same treat two weeks running. */
        w_time_t now;
        w_clock_now(&now);
        const int week = w_days_between(19700105, now.ymd) / 7; /* that was a Monday */
        st->egg_hatched = (uint8_t)(2 + week % w_cfg()->n_treat);
    }
    const w_treat_t *t = w_quest_treat();
    if (t && t->snake_min != 0) {
        w__game_time_add(t->snake_min);
    }
    w_log("egg", (int32_t)st->week, unlock, t ? t->id : 0);
    w__dirty();
    return unlock;
}

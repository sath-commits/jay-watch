/* SPDX-License-Identifier: Apache-2.0 */
/* The config: built-in defaults (the Sheet's starting rows), the parser for
 * the "cfg" object of a sync response, and the timetable and countdown reads.
 *
 * Parsing rules: the text must be one complete JSON object with a "rev"
 * string. A list that is present must be an array, and each row must have the
 * right shape with its id (1-65535) and name: otherwise the whole config is
 * refused. Numbers out of their range are clamped (a reminder or alarm time
 * outside 0-1439 becomes "none"). A row with an id already seen is dropped,
 * as are rows beyond the limits. Settings that are missing keep the Sheet's
 * defaults. A Timer row with 0 minutes becomes a Tick row.
 *
 * The parsers take a NULL config to check a text without keeping anything,
 * which is how w_cfg_set_json() replaces the config in place: check first,
 * then parse again straight into the one in use, with no second copy. */
#include "w_priv.h"

W_BIG_BSS static w_cfg_t s_cfg;
static bool s_cfg_init;

static void copy_name(char *dst, size_t n, const char *src)
{
    size_t len = strlen(src);
    if (len >= n) {
        len = n - 1;
        /* Cut at a character boundary, not inside a UTF-8 sequence. */
        while (len > 0 && ((unsigned char)src[len] & 0xC0u) == 0x80u) {
            len--;
        }
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void def_act(w_cfg_t *c, uint16_t id, const char *name, uint8_t group, uint8_t kind,
                    uint8_t minutes, int16_t remind_at, uint8_t weekly)
{
    w_act_t *a = &c->act[c->n_act++];
    a->id = id;
    copy_name(a->name, sizeof a->name, name);
    a->group = group;
    a->kind = kind;
    a->minutes = minutes;
    a->days = 127;
    a->remind_at = remind_at;
    a->weekly = weekly;
}

static void def_rew(w_cfg_t *c, uint16_t id, const char *name, uint8_t peanuts,
                    uint8_t weekend_only, uint8_t snake_min)
{
    w_rew_t *r = &c->rew[c->n_rew++];
    r->id = id;
    copy_name(r->name, sizeof r->name, name);
    r->peanuts = peanuts;
    r->weekend_only = weekend_only;
    r->max_week = 0;
    r->snake_min = snake_min;
}

static void def_settings(w_set_t *s)
{
    s->qs_start = 8 * 60 + 30;
    s->qs_end = 15 * 60 + 30;
    s->qs_days = 31; /* Monday to Friday */
    s->qb_start = 20 * 60;
    s->qb_end = 6 * 60 + 30;
    s->wake = 6 * 60 + 30;
    s->bed = 20 * 60;
    s->deadline = 18 * 60 + 30;
    s->rest_days = 1;
    s->brightness = 1;
    s->screen_s = 5;
    s->snake_min = 10;
    s->math_level = 0;
    s->muse_side = 0;
}

void w_cfg_defaults(w_cfg_t *out)
{
    memset(out, 0, sizeof *out);
    /* rev stays "": the first sync then asks the server for the real one. */
    def_act(out, 101, "Homework", W_GRP_MUST, W_KIND_TICK, 0, -1, 0);
    def_act(out, 102, "Read a few pages", W_GRP_MUST, W_KIND_TICK, 0, -1, 3);
    def_act(out, 103, "Put toys away", W_GRP_MUST, W_KIND_TICK, 0, -1, 0);
    def_act(out, 104, "Put shoes away", W_GRP_MUST, W_KIND_TICK, 0, -1, 0);
    def_act(out, 105, "Piano", W_GRP_PRACTICE, W_KIND_TIMER, 20, 17 * 60, 5);
    def_act(out, 106, "Drawing", W_GRP_PRACTICE, W_KIND_TIMER, 15, -1, 0);
    def_act(out, 107, "Math", W_GRP_PRACTICE, W_KIND_TIMER, 15, -1, 0);
    def_act(out, 108, "Clothes in the washer", W_GRP_PRACTICE, W_KIND_TICK, 0, -1, 0);
    def_act(out, 109, "Set the table", W_GRP_PRACTICE, W_KIND_TICK, 0, -1, 0);
    def_act(out, 110, "Reading", W_GRP_TRACK, W_KIND_TIMER, 30, -1, 0);
    def_rew(out, 201, "20 min YouTube", 5, 0, 0);
    def_rew(out, 202, "Stay up 15 min later", 4, 1, 0);
    def_rew(out, 203, "Friday movie pick", 10, 0, 0);
    def_rew(out, 204, "Ice cream trip", 15, 0, 0);
    def_rew(out, 205, "10 more minutes of games", 3, 0, 10);
    def_rew(out, 206, "A small toy", 12, 0, 0);
    def_rew(out, 207, "Trip to the playground", 8, 0, 0);
    def_rew(out, 208, "Family game night", 8, 1, 0);
    def_rew(out, 209, "Playdate with a friend", 12, 1, 0);
    def_rew(out, 210, "Bake cookies together", 10, 0, 0);
    def_settings(&out->set);
}

const w_cfg_t *w_cfg(void)
{
    if (!s_cfg_init) {
        s_cfg_init = true;
        w_cfg_defaults(&s_cfg);
    }
    return &s_cfg;
}

const w_act_t *w_cfg_act(uint16_t id)
{
    const w_cfg_t *c = w_cfg();
    for (int i = 0; id != 0 && i < c->n_act; i++) {
        if (c->act[i].id == id) {
            return &c->act[i];
        }
    }
    return NULL;
}

const w_rew_t *w_cfg_rew(uint16_t id)
{
    const w_cfg_t *c = w_cfg();
    for (int i = 0; id != 0 && i < c->n_rew; i++) {
        if (c->rew[i].id == id) {
            return &c->rew[i];
        }
    }
    return NULL;
}

/* ---- parsing ------------------------------------------------------------- */

/* A number that may be missing (then *v keeps its default). False when the
 * key is there but is not a number. */
static bool opt_int(const w_json_t *obj, const char *key, int32_t *v)
{
    w_json_t val;
    if (!w_json_find(obj, key, &val)) {
        return true;
    }
    return w_json_int(&val, v);
}

static int32_t clamp(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int16_t minute_or_none(int32_t v)
{
    return (v < 0 || v > 1439) ? (int16_t)-1 : (int16_t)v;
}

static bool req_name(const w_json_t *val, char *out, size_t n)
{
    return w__json_starts(val, '"') && w_json_str(val, out, n) && out[0] != '\0';
}

static bool parse_acts(const w_json_t *arr, w_cfg_t *c)
{
    if (!w__json_starts(arr, '[')) {
        return false;
    }
    w_json_t it = { NULL, NULL }, row, val;
    while (w_json_next(arr, &it, &row)) {
        if (c && c->n_act >= W_MAX_ACT) {
            break;
        }
        int32_t id = 0, g = 0, k = 0, m = 0, d = 127, at = -1, wk = 0;
        w_act_t a;
        memset(&a, 0, sizeof a);
        if (!w__json_starts(&row, '{') || !w_json_find(&row, "id", &val) ||
            !w_json_int(&val, &id) || id < 1 || id > 65535 || !w_json_find(&row, "n", &val) ||
            !req_name(&val, a.name, sizeof a.name)) {
            return false;
        }
        if (!opt_int(&row, "g", &g) || !opt_int(&row, "k", &k) || !opt_int(&row, "m", &m) ||
            !opt_int(&row, "d", &d) || !opt_int(&row, "at", &at) || !opt_int(&row, "wk", &wk)) {
            return false;
        }
        if (!c) {
            continue;
        }
        bool seen = false;
        for (int i = 0; i < c->n_act; i++) {
            seen = seen || c->act[i].id == (uint16_t)id;
        }
        if (seen) {
            continue;
        }
        a.id = (uint16_t)id;
        a.group = (uint8_t)clamp(g, W_GRP_MUST, W_GRP_TRACK);
        a.minutes = (uint8_t)clamp(m, 0, 255);
        a.kind = (k == W_KIND_TIMER && a.minutes > 0) ? W_KIND_TIMER : W_KIND_TICK;
        a.days = (uint8_t)(d & 127);
        a.remind_at = minute_or_none(at);
        a.weekly = (uint8_t)clamp(wk, 0, 7);
        c->act[c->n_act++] = a;
    }
    return true;
}

static bool parse_rews(const w_json_t *arr, w_cfg_t *c)
{
    if (!w__json_starts(arr, '[')) {
        return false;
    }
    w_json_t it = { NULL, NULL }, row, val;
    while (w_json_next(arr, &it, &row)) {
        if (c && c->n_rew >= W_MAX_REW) {
            break;
        }
        int32_t id = 0, p = 0, we = 0, mx = 0, fx = 0;
        w_rew_t r;
        memset(&r, 0, sizeof r);
        if (!w__json_starts(&row, '{') || !w_json_find(&row, "id", &val) ||
            !w_json_int(&val, &id) || id < 1 || id > 65535 || !w_json_find(&row, "n", &val) ||
            !req_name(&val, r.name, sizeof r.name)) {
            return false;
        }
        if (!opt_int(&row, "p", &p) || !opt_int(&row, "we", &we) || !opt_int(&row, "mx", &mx) ||
            !opt_int(&row, "fx", &fx)) {
            return false;
        }
        if (!c) {
            continue;
        }
        bool seen = false;
        for (int i = 0; i < c->n_rew; i++) {
            seen = seen || c->rew[i].id == (uint16_t)id;
        }
        if (seen) {
            continue;
        }
        r.id = (uint16_t)id;
        r.peanuts = (uint8_t)clamp(p, 0, 255);
        r.weekend_only = we != 0;
        r.max_week = (uint8_t)clamp(mx, 0, 255);
        r.snake_min = (uint8_t)clamp(fx, 0, 255);
        c->rew[c->n_rew++] = r;
    }
    return true;
}

static bool parse_treats(const w_json_t *arr, w_cfg_t *c)
{
    if (!w__json_starts(arr, '[')) {
        return false;
    }
    w_json_t it = { NULL, NULL }, row, val;
    while (w_json_next(arr, &it, &row)) {
        if (c && c->n_treat >= W_MAX_TREAT) {
            break;
        }
        int32_t id = 0, fx = 0;
        w_treat_t t;
        memset(&t, 0, sizeof t);
        if (!w__json_starts(&row, '{') || !w_json_find(&row, "id", &val) ||
            !w_json_int(&val, &id) || id < 1 || id > 65535 || !w_json_find(&row, "n", &val) ||
            !req_name(&val, t.name, sizeof t.name) || !opt_int(&row, "fx", &fx)) {
            return false;
        }
        if (!c) {
            continue;
        }
        t.id = (uint16_t)id;
        t.snake_min = (uint8_t)clamp(fx, 0, 255);
        c->treat[c->n_treat++] = t;
    }
    return true;
}

static bool parse_tt(const w_json_t *arr, w_cfg_t *c)
{
    if (!w__json_starts(arr, '[')) {
        return false;
    }
    w_json_t it = { NULL, NULL }, row;
    while (w_json_next(arr, &it, &row)) {
        if (c && c->n_tt >= W_MAX_TT) {
            break;
        }
        w_json_t rit = { NULL, NULL }, v_day, v_start, v_name;
        int32_t day = 0, start = 0;
        w_tt_t t;
        memset(&t, 0, sizeof t);
        if (!w__json_starts(&row, '[') || !w_json_next(&row, &rit, &v_day) ||
            !w_json_next(&row, &rit, &v_start) || !w_json_next(&row, &rit, &v_name) ||
            !w_json_int(&v_day, &day) || !w_json_int(&v_start, &start) ||
            !req_name(&v_name, t.name, sizeof t.name)) {
            return false;
        }
        if (!c || day < 1 || day > 7 || start < 0 || start > 1439) {
            continue; /* a row for no day: left out */
        }
        t.day = (uint8_t)(day - 1);
        t.start = (uint16_t)start;
        c->tt[c->n_tt++] = t;
    }
    return true;
}

static bool parse_cd(const w_json_t *arr, w_cfg_t *c)
{
    if (!w__json_starts(arr, '[')) {
        return false;
    }
    w_json_t it = { NULL, NULL }, row;
    while (w_json_next(arr, &it, &row)) {
        if (c && c->n_cd >= W_MAX_CD) {
            break;
        }
        w_json_t rit = { NULL, NULL }, v_name, v_date;
        int32_t ymd = 0;
        w_cd_t d;
        memset(&d, 0, sizeof d);
        if (!w__json_starts(&row, '[') || !w_json_next(&row, &rit, &v_name) ||
            !w_json_next(&row, &rit, &v_date) || !req_name(&v_name, d.name, sizeof d.name) ||
            !w_json_int(&v_date, &ymd)) {
            return false;
        }
        const int32_t mm = (ymd / 100) % 100, dd = ymd % 100;
        if (!c || ymd < 19700101 || ymd > 99991231 || mm < 1 || mm > 12 || dd < 1 || dd > 31) {
            continue; /* not a date */
        }
        d.ymd = (uint32_t)ymd;
        c->cd[c->n_cd++] = d;
    }
    return true;
}

/* "qs":[start,end]. Missing keeps the default; anything out of range is off. */
static bool parse_range(const w_json_t *set, const char *key, int16_t *start, int16_t *end)
{
    w_json_t arr;
    if (!w_json_find(set, key, &arr)) {
        return true;
    }
    *start = -1;
    *end = -1;
    if (!w__json_starts(&arr, '[')) {
        return true; /* null or a lone number: off */
    }
    w_json_t it = { NULL, NULL }, a, b;
    int32_t s = -1, e = -1;
    if (w_json_next(&arr, &it, &a) && w_json_next(&arr, &it, &b) && w_json_int(&a, &s) &&
        w_json_int(&b, &e) && s >= 0 && s <= 1439 && e >= 0 && e <= 1439) {
        *start = (int16_t)s;
        *end = (int16_t)e;
    }
    return true;
}

static bool parse_set(const w_json_t *set, w_set_t *s)
{
    if (!w__json_starts(set, '{')) {
        return false;
    }
    int32_t qsd = s->qs_days, wake = s->wake, bed = s->bed, dl = s->deadline;
    int32_t rest = s->rest_days, bri = s->brightness, scr = s->screen_s, snk = s->snake_min;
    int32_t mth = s->math_level, mus = s->muse_side;
    if (!parse_range(set, "qs", &s->qs_start, &s->qs_end) ||
        !parse_range(set, "qb", &s->qb_start, &s->qb_end) || !opt_int(set, "qsd", &qsd) ||
        !opt_int(set, "wake", &wake) || !opt_int(set, "bed", &bed) || !opt_int(set, "dl", &dl) ||
        !opt_int(set, "rest", &rest) || !opt_int(set, "bri", &bri) || !opt_int(set, "scr", &scr) ||
        !opt_int(set, "snk", &snk) || !opt_int(set, "mth", &mth) ||
        !opt_int(set, "mus", &mus)) {
        return false;
    }
    s->qs_days = (uint8_t)(qsd & 127);
    s->wake = minute_or_none(wake);
    s->bed = minute_or_none(bed);
    s->deadline = minute_or_none(dl);
    s->rest_days = (uint8_t)clamp(rest, 0, 6);
    s->brightness = (uint8_t)clamp(bri, 0, 2);
    s->screen_s = (uint8_t)clamp(scr, 0, 255);
    s->snake_min = (uint8_t)clamp(snk, 0, 255);
    s->math_level = (uint8_t)clamp(mth, 0, 5);
    s->muse_side = mus == 1;
    return true;
}

/* Parses a checked document into *out, or only checks it when out is NULL. */
static bool parse_doc(const w_json_t *doc, w_cfg_t *out)
{
    w_json_t val;
    char rev[sizeof(((w_cfg_t *)0)->rev)];
    w_set_t set;
    def_settings(&set);
    if (out) {
        memset(out, 0, sizeof *out);
        out->set = set;
    }
    if (!w_json_find(doc, "rev", &val) || !w__json_starts(&val, '"') ||
        !w_json_str(&val, rev, sizeof rev)) {
        return false;
    }
    if (w_json_find(doc, "act", &val) && !parse_acts(&val, out)) {
        return false;
    }
    if (w_json_find(doc, "rew", &val) && !parse_rews(&val, out)) {
        return false;
    }
    if (w_json_find(doc, "tt", &val) && !parse_tt(&val, out)) {
        return false;
    }
    if (w_json_find(doc, "cd", &val) && !parse_cd(&val, out)) {
        return false;
    }
    if (w_json_find(doc, "egg", &val) && !parse_treats(&val, out)) {
        return false;
    }
    if (w_json_find(doc, "set", &val) && !parse_set(&val, &set)) {
        return false;
    }
    if (out) {
        memcpy(out->rev, rev, sizeof out->rev);
        out->set = set;
    }
    return true;
}

bool w_cfg_parse(const char *json, size_t len, w_cfg_t *out)
{
    w_json_t doc;
    return out && w__json_doc(json, len, true, &doc) && parse_doc(&doc, out);
}

/* ---- apply --------------------------------------------------------------- */

static bool has_act(const w_cfg_t *c, uint16_t id)
{
    for (int i = 0; i < c->n_act; i++) {
        if (c->act[i].id == id) {
            return true;
        }
    }
    return false;
}

static bool has_rew(const w_cfg_t *c, uint16_t id)
{
    for (int i = 0; i < c->n_rew; i++) {
        if (c->rew[i].id == id) {
            return true;
        }
    }
    return false;
}

/* The ids and reminder times of the list in use, for the reminder stages to
 * follow their activities into a new list. */
typedef struct {
    uint16_t id[W_MAX_ACT];
    int16_t at[W_MAX_ACT];
    int n;
} w__old_acts_t;

static void snapshot(w__old_acts_t *old)
{
    old->n = s_cfg.n_act > W_MAX_ACT ? W_MAX_ACT : s_cfg.n_act;
    for (int i = 0; i < old->n; i++) {
        old->id[i] = s_cfg.act[i].id;
        old->at[i] = s_cfg.act[i].remind_at;
    }
}

/* After the config in use changed: forget what named activities and rewards
 * that are gone. */
static void tidy(const w__old_acts_t *old)
{
    w_state_t *st = w_state();
    if (s_cfg.n_act > W_MAX_ACT) {
        s_cfg.n_act = W_MAX_ACT;
    }
    if (s_cfg.n_rew > W_MAX_REW) {
        s_cfg.n_rew = W_MAX_REW;
    }
    if (s_cfg.n_tt > W_MAX_TT) {
        s_cfg.n_tt = W_MAX_TT;
    }
    if (s_cfg.n_cd > W_MAX_CD) {
        s_cfg.n_cd = W_MAX_CD;
    }
    s_cfg.rev[sizeof s_cfg.rev - 1] = '\0';
    w__remind_remap(old->id, old->at, old->n, &s_cfg);
    uint8_t n = 0;
    for (int i = 0; i < st->n_done && i < W_MAX_ACT; i++) {
        if (has_act(&s_cfg, st->done[i].id)) {
            st->done[n++] = st->done[i];
        }
    }
    st->n_done = n;
    n = 0;
    for (int i = 0; i < st->n_wk && i < W_MAX_ACT; i++) {
        if (has_act(&s_cfg, st->wk[i].id)) {
            st->wk[n++] = st->wk[i];
        }
    }
    st->n_wk = n;
    n = 0;
    for (int i = 0; i < st->n_tkt && i < W_MAX_REW; i++) {
        if (has_rew(&s_cfg, st->tkt[i].id)) {
            st->tkt[n++] = st->tkt[i];
        }
    }
    st->n_tkt = n;
    if (st->timer.active) {
        const w_act_t *a = w_cfg_act(st->timer.act_id);
        if (!a || a->kind != W_KIND_TIMER) {
            w_timer_cancel();
        }
    }
    w__chore_recheck();
    w__dirty();
}

void w_cfg_apply(const w_cfg_t *cfg)
{
    if (!cfg) {
        return;
    }
    (void)w_cfg(); /* make sure the one in use exists */
    w__old_acts_t old;
    snapshot(&old);
    if (cfg != &s_cfg) {
        s_cfg = *cfg;
    }
    tidy(&old);
}

bool w_cfg_set_json(const char *json, size_t len)
{
    w_json_t doc;
    if (!w__json_doc(json, len, true, &doc) || !parse_doc(&doc, NULL)) {
        return false; /* the one in use is untouched */
    }
    (void)w_cfg();
    w__old_acts_t old;
    snapshot(&old);
    if (!parse_doc(&doc, &s_cfg)) {
        /* Cannot happen after the check; never leave half a config in use. */
        w_cfg_defaults(&s_cfg);
        tidy(&old);
        return false;
    }
    tidy(&old);
    return true;
}

/* ---- timetable and countdowns ------------------------------------------- */

#define W_TT_NOW_MIN 120

int w_timetable_today(const w_tt_t **rows, int max, int *now_index)
{
    if (now_index) {
        *now_index = -1;
    }
    if (!w_clock_valid()) {
        return 0;
    }
    const w_cfg_t *c = w_cfg();
    w_time_t now;
    w_clock_now(&now);
    int n = 0, last_start = 0;
    for (int i = 0; i < c->n_tt && n < max; i++) {
        if (c->tt[i].day != now.wday) {
            continue;
        }
        if (rows) {
            rows[n] = &c->tt[i];
        }
        /* The row in progress is the last one that has started. */
        if (now_index && (int)c->tt[i].start <= now.minute_of_day) {
            *now_index = n;
            last_start = c->tt[i].start;
        }
        n++;
    }
    /* Rows carry no end time, so the last one of the day would stay "in
     * progress" until midnight. Two hours after it began, nothing is. */
    if (now_index && *now_index >= 0 && now.minute_of_day - last_start > W_TT_NOW_MIN) {
        *now_index = -1;
    }
    return n;
}

bool w_countdown_next(char *name, size_t n, int *days)
{
    if (!w_clock_valid()) {
        return false;
    }
    const w_cfg_t *c = w_cfg();
    w_time_t now;
    w_clock_now(&now);
    const w_cd_t *best = NULL;
    for (int i = 0; i < c->n_cd; i++) {
        if (c->cd[i].ymd >= now.ymd && (!best || c->cd[i].ymd < best->ymd)) {
            best = &c->cd[i];
        }
    }
    if (!best) {
        return false;
    }
    if (name && n > 0) {
        copy_name(name, n, best->name);
    }
    if (days) {
        *days = w_days_between(now.ymd, best->ymd);
    }
    return true;
}

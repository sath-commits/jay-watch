/* SPDX-License-Identifier: Apache-2.0 */
/* The sync request body and the response (docs/protocol.md). */
#include "w_priv.h"

#define W__DEV "watch-206"

/* ---- a bounded writer ---------------------------------------------------- */

typedef struct {
    char *buf;
    size_t n;   /* room, terminator included */
    size_t len;
    bool over;
} wr_t;

static void wr_char(wr_t *w, char c)
{
    if (w->len + 1 < w->n) {
        w->buf[w->len++] = c;
    } else {
        w->over = true;
    }
}

static void wr_raw(wr_t *w, const char *s)
{
    while (*s) {
        wr_char(w, *s++);
    }
}

static void wr_i64(wr_t *w, int64_t v)
{
    char tmp[24];
    int i = 0;
    uint64_t u = v < 0 ? 0u - (uint64_t)v : (uint64_t)v;
    do {
        tmp[i++] = (char)('0' + (int)(u % 10u));
        u /= 10u;
    } while (u != 0);
    if (v < 0) {
        wr_char(w, '-');
    }
    while (i > 0) {
        wr_char(w, tmp[--i]);
    }
}

/* A JSON string of at most max bytes of s. */
static void wr_str(wr_t *w, const char *s, size_t max)
{
    static const char hex[] = "0123456789abcdef";
    wr_char(w, '"');
    for (size_t i = 0; s && i < max && s[i]; i++) {
        const unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            wr_char(w, '\\');
            wr_char(w, (char)c);
        } else if (c < 0x20u) {
            wr_raw(w, "\\u00");
            wr_char(w, hex[c >> 4]);
            wr_char(w, hex[c & 15u]);
        } else {
            wr_char(w, (char)c);
        }
    }
    wr_char(w, '"');
}

static void wr_event(wr_t *w, const w_event_t *e)
{
    /* Trailing zeros are left out: the server reads missing numbers as 0. */
    int last = e->n_list > 0 ? 3 : e->c != 0 ? 3 : e->b != 0 ? 2 : e->a != 0 ? 1 : 0;
    wr_char(w, '[');
    wr_i64(w, e->t);
    wr_char(w, ',');
    wr_str(w, e->kind, sizeof e->kind);
    if (last >= 1) {
        wr_char(w, ',');
        wr_i64(w, e->a);
    }
    if (last >= 2) {
        wr_char(w, ',');
        wr_i64(w, e->b);
    }
    if (last >= 3) {
        wr_char(w, ',');
        if (e->n_list > 0) {
            wr_char(w, '[');
            for (int i = 0; i < e->n_list && i < W__LEN(e->list); i++) {
                if (i > 0) {
                    wr_char(w, ',');
                }
                wr_i64(w, e->list[i]);
            }
            wr_char(w, ']');
        } else {
            wr_i64(w, e->c);
        }
    }
    wr_char(w, ']');
}

size_t w_sync_build(const w_sync_req_t *req, char *buf, size_t n)
{
    if (!req || !buf || n == 0) {
        return 0;
    }
    const w_state_t *st = w_state();
    wr_t w = { buf, n, 0, false };
    wr_raw(&w, "{\"v\":1,\"dev\":\"" W__DEV "\",\"fw\":");
    wr_str(&w, req->fw ? req->fw : "", 32);
    wr_raw(&w, ",\"t\":");
    wr_i64(&w, w_clock_valid() ? w_clock_utc() : 0);
    wr_raw(&w, ",\"cfg\":");
    wr_str(&w, w_cfg()->rev, sizeof w_cfg()->rev);
    wr_raw(&w, ",\"words\":");
    /* Words that did not survive a restart are asked for again. */
    wr_str(&w, w_words_count() > 0 ? st->words_day : "", sizeof st->words_day);
    wr_raw(&w, ",\"msg\":");
    wr_i64(&w, st->msg_last);
    wr_raw(&w, ",\"bon\":");
    wr_i64(&w, st->bonus_seq);
    wr_raw(&w, ",\"bat\":[");
    wr_i64(&w, req->bat_mv);
    wr_char(&w, ',');
    wr_i64(&w, req->bat_pct);
    wr_char(&w, ',');
    wr_i64(&w, req->bat_state);
    wr_char(&w, ']');
    if (req->ota_check) {
        wr_raw(&w, ",\"ota\":1");
    }
    if (req->power && req->power[0]) {
        wr_raw(&w, ",\"pw\":");
        wr_str(&w, req->power, 200);
    }
    wr_raw(&w, ",\"seq\":");
    wr_i64(&w, w_log_first_seq());
    wr_raw(&w, ",\"ev\":[");
    /* Room for the closing "]}" is needed even with no events. */
    if (w.over || w.len + 3 > n) {
        buf[0] = '\0';
        return 0;
    }
    const uint32_t count = w_log_count();
    for (uint32_t i = 0; i < count; i++) {
        w_event_t e;
        char tmp[128];
        wr_t ew = { tmp, sizeof tmp, 0, false };
        if (!w_log_get(i, &e)) {
            break;
        }
        if (i > 0) {
            wr_char(&ew, ',');
        }
        wr_event(&ew, &e);
        if (ew.over || w.len + ew.len + 3 > n) {
            break; /* the rest goes with the next sync */
        }
        memcpy(buf + w.len, tmp, ew.len);
        w.len += ew.len;
    }
    buf[w.len++] = ']';
    buf[w.len++] = '}';
    buf[w.len] = '\0';
    return w.len;
}

/* ---- the response -------------------------------------------------------- */

static uint32_t to_u32(int64_t v)
{
    return v < 0 ? 0u : v > (int64_t)UINT32_MAX ? UINT32_MAX : (uint32_t)v;
}

static uint32_t field_u32(const w_json_t *obj, const char *key)
{
    w_json_t val;
    int64_t v = 0;
    if (!w_json_find(obj, key, &val) || !w_json_i64(&val, &v)) {
        return 0;
    }
    return to_u32(v);
}

void w_sync_apply(const char *json, size_t len, w_sync_result_t *out)
{
    w_sync_result_t res;
    w_json_t doc, val;
    int64_t now = 0;
    memset(&res, 0, sizeof res);
    if (out) {
        *out = res;
    }
    /* A reply without the server's clock is not a sync response. */
    if (!w__json_doc(json, len, true, &doc) || !w_json_find(&doc, "now", &val) ||
        !w_json_i64(&val, &now) || now <= 0) {
        return;
    }
    res.ok = true;

    int32_t off = w_clock_off();
    if (w_json_find(&doc, "off", &val)) {
        (void)w_json_int(&val, &off);
    }
    w_clock_set(now, off);
    /* The next change of offset; none given means none is coming. */
    int64_t dst_at = 0;
    int32_t dst_off = 0;
    if (w_json_find(&doc, "dst", &val) && w__json_starts(&val, '[')) {
        w_json_t it = { NULL, NULL }, a, b;
        if (!w_json_next(&val, &it, &a) || !w_json_next(&val, &it, &b) || !w_json_i64(&a, &dst_at) ||
            !w_json_int(&b, &dst_off)) {
            dst_at = 0;
        }
    }
    w_clock_set_dst(dst_at, dst_off);
    w__roll();

    if (w_json_find(&doc, "ack", &val)) {
        int64_t ack = 0;
        if (w_json_i64(&val, &ack) && ack >= 0 && ack <= (int64_t)UINT32_MAX) {
            w_log_ack((uint32_t)ack);
        }
    }

    /* A config that does not parse is ignored: the one in use stays. */
    if (w_json_find(&doc, "cfg", &val) && w_cfg_set_json(val.p, (size_t)(val.end - val.p))) {
        res.cfg_changed = true;
    }

    if (w_json_find(&doc, "words", &val) && w_words_parse(val.p, (size_t)(val.end - val.p))) {
        res.words_changed = true;
    }

    if (w_json_find(&doc, "bon", &val) && w__json_starts(&val, '[')) {
        w_json_t it = { NULL, NULL }, row;
        while (w_json_next(&val, &it, &row)) {
            w_json_t in = { NULL, NULL }, seq, n, why, game;
            int32_t s = 0, count = 0, minutes = 0;
            char text[sizeof ((w_bonus_t *)0)->why];
            if (!w__json_starts(&row, '[') || !w_json_next(&row, &in, &seq) || !w_json_next(&row, &in, &n) ||
                !w_json_next(&row, &in, &why) || !w_json_int(&seq, &s) || !w_json_int(&n, &count) ||
                s < 1 || s > UINT16_MAX || !w_json_str(&why, text, sizeof text)) {
                continue;
            }
            if (w_json_next(&row, &in, &game) && !w_json_int(&game, &minutes)) {
                minutes = 0;
            }
            w__bonus_add((uint16_t)s, count, text, minutes);
        }
    }

    if (w_json_find(&doc, "msgs", &val) && w__json_starts(&val, '[')) {
        w_json_t it = { NULL, NULL }, row;
        while (res.n_msgs < W__LEN(res.msgs) && w_json_next(&val, &it, &row)) {
            const uint32_t id = field_u32(&row, "id");
            if (!w__json_starts(&row, '{') || id == 0) {
                continue;
            }
            const uint32_t from = field_u32(&row, "from");
            const uint32_t secs = field_u32(&row, "s");
            res.msgs[res.n_msgs].id = id;
            res.msgs[res.n_msgs].from = (uint8_t)(from > 255u ? 255u : from);
            res.msgs[res.n_msgs].t = field_u32(&row, "t");
            res.msgs[res.n_msgs].s = (uint16_t)(secs > 65535u ? 65535u : secs);
            res.msgs[res.n_msgs].n = field_u32(&row, "n");
            res.n_msgs++;
        }
    }

    if (w_json_find(&doc, "ota", &val) && w__json_starts(&val, '{')) {
        w_json_t v;
        if (w_json_find(&val, "ver", &v) && w_json_str(&v, res.ota_ver, sizeof res.ota_ver) &&
            res.ota_ver[0] != '\0') {
            res.ota = true;
            res.ota_size = field_u32(&val, "n");
            if (!w_json_find(&val, "sha", &v) || !w_json_str(&v, res.ota_sha, sizeof res.ota_sha)) {
                res.ota_sha[0] = '\0';
            }
        }
    }

    if (out) {
        *out = res;
    }
}

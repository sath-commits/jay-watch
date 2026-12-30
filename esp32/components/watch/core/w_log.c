/* SPDX-License-Identifier: Apache-2.0 */
/* The event log: a ring of W_LOG_CAP events at 20 bytes each. The id list of
 * a "dl" event lives in one of two side slots, since at most one or two are
 * ever waiting to be sent.
 *
 * Numbering: the oldest held event is number s_first, the next new one is
 * s_first + s_count, which state log_next_seq mirrors so numbering survives a
 * restart even when the ring itself was not kept. */
#include "w_priv.h"

typedef struct {
    uint32_t t;
    char kind[4];
    int32_t a, b, c;
} w__ev_t;

typedef struct {
    uint32_t seq;
    uint16_t ids[8];
    uint8_t n;
    uint8_t used;
} w__side_t;

#define W__SIDES 2
#define W__LOG_MAGIC 0x31474C57u /* "WLG1" */

typedef struct {
    uint32_t magic;
    uint32_t first;
    uint16_t count;
    uint8_t urgent;
    uint8_t pad;
} w__log_hdr_t;

_Static_assert(sizeof(w__ev_t) == 20, "an event is 20 bytes");
_Static_assert(sizeof(w__side_t) == 24, "a side slot is 24 bytes");
_Static_assert(sizeof(w__log_hdr_t) == 12, "the blob header is 12 bytes");
_Static_assert(sizeof(w__log_hdr_t) + sizeof(w__ev_t) * W_LOG_CAP + sizeof(w__side_t) * W__SIDES +
                       4 == W_LOG_BLOB_MAX,
               "W_LOG_BLOB_MAX matches the blob layout");

W_BIG_BSS static w__ev_t s_ring[W_LOG_CAP];
static uint16_t s_head;  /* index of the oldest */
static uint16_t s_count;
static uint32_t s_first; /* number of the oldest */
static bool s_urgent;
static w__side_t s_side[W__SIDES];

static bool kind_is(const char kind[4], const char *name)
{
    char k[5];
    memcpy(k, kind, 4);
    k[4] = '\0';
    return strcmp(k, name) == 0;
}

static bool kind_urgent(const char kind[4])
{
    /* an egg: the parents may have a treat to hand over */
    return kind_is(kind, "tkt") || kind_is(kind, "dl") || kind_is(kind, "egg");
}

static void sync_state_seq(void)
{
    w_state_t *st = w_state();
    const uint32_t next = s_first + s_count;
    if (st->log_next_seq != next) {
        st->log_next_seq = next;
        w__dirty();
    }
}

/* Side slots whose event is no longer held are free again. */
static void sides_prune(void)
{
    for (int i = 0; i < W__SIDES; i++) {
        if (s_side[i].used && (uint32_t)(s_side[i].seq - s_first) >= s_count) {
            s_side[i].used = 0;
        }
    }
}

/* Moves every held event's number by delta (numbers only ever go up). */
static void renumber(uint32_t new_first)
{
    const uint32_t delta = new_first - s_first;
    for (int i = 0; i < W__SIDES; i++) {
        s_side[i].seq += delta;
    }
    s_first = new_first;
}

static uint32_t append(const char *kind, int32_t a, int32_t b, int32_t c)
{
    w_state_t *st = w_state();
    if (s_count == W_LOG_CAP) {
        /* Full: the oldest unsent one goes. */
        s_head = (uint16_t)((s_head + 1) % W_LOG_CAP);
        s_count--;
        s_first++;
        sides_prune();
    }
    w__ev_t *e = &s_ring[(s_head + s_count) % W_LOG_CAP];
    e->t = w_clock_valid() ? (uint32_t)w_clock_utc() : 0;
    memset(e->kind, 0, sizeof e->kind);
    for (int i = 0; i < 4 && kind && kind[i]; i++) {
        e->kind[i] = kind[i];
    }
    e->a = a;
    e->b = b;
    e->c = c;
    const uint32_t seq = s_first + s_count;
    s_count++;
    if (kind_urgent(e->kind)) {
        s_urgent = true;
    }
    if (st->first_day == 0 && w_clock_valid()) {
        w_time_t now;
        w_clock_now(&now);
        st->first_day = now.ymd;
    }
    st->log_next_seq = s_first + s_count;
    w__dirty();
    return seq;
}

void w_log(const char *kind, int32_t a, int32_t b, int32_t c)
{
    (void)append(kind, a, b, c);
}

void w_log_list(const char *kind, int32_t a, const uint16_t *ids, int n)
{
    const uint32_t seq = append(kind, a, 0, 0);
    if (!ids || n <= 0) {
        return;
    }
    /* A free slot, else the one whose event is oldest. */
    w__side_t *slot = &s_side[0];
    for (int i = 0; i < W__SIDES; i++) {
        if (!s_side[i].used) {
            slot = &s_side[i];
            break;
        }
        if (s_side[i].seq < slot->seq) {
            slot = &s_side[i];
        }
    }
    memset(slot, 0, sizeof *slot);
    slot->seq = seq;
    slot->used = 1;
    slot->n = (uint8_t)(n > 8 ? 8 : n);
    for (int i = 0; i < slot->n; i++) {
        slot->ids[i] = ids[i];
    }
}

uint32_t w_log_first_seq(void)
{
    return s_first;
}

uint32_t w_log_count(void)
{
    return s_count;
}

bool w_log_get(uint32_t index, w_event_t *out)
{
    if (!out || index >= s_count) {
        return false;
    }
    const w__ev_t *e = &s_ring[(s_head + index) % W_LOG_CAP];
    memset(out, 0, sizeof *out);
    out->t = e->t;
    memcpy(out->kind, e->kind, 4);
    out->a = e->a;
    out->b = e->b;
    out->c = e->c;
    const uint32_t seq = s_first + index;
    for (int i = 0; i < W__SIDES; i++) {
        if (s_side[i].used && s_side[i].seq == seq) {
            out->n_list = s_side[i].n;
            memcpy(out->list, s_side[i].ids, sizeof out->list);
        }
    }
    return true;
}

static void recompute_urgent(void)
{
    s_urgent = false;
    for (uint32_t i = 0; i < s_count; i++) {
        if (kind_urgent(s_ring[(s_head + i) % W_LOG_CAP].kind)) {
            s_urgent = true;
            return;
        }
    }
}

void w_log_ack(uint32_t seq)
{
    const uint32_t next = s_first + s_count;
    if (seq > next) {
        /* The server holds numbers this watch never gave out, which means the
         * watch lost its numbering (a reset). Events numbered below the ack
         * would be ignored as repeats for ever, so the held ones move up to
         * start at the ack and are sent again under their new numbers. */
        renumber(seq);
        sync_state_seq();
        return;
    }
    if (seq <= s_first) {
        return;
    }
    const uint16_t drop = (uint16_t)(seq - s_first);
    s_head = (uint16_t)((s_head + drop) % W_LOG_CAP);
    s_count = (uint16_t)(s_count - drop);
    s_first = seq;
    sides_prune();
    recompute_urgent();
    w__dirty();
}

bool w_log_urgent(void)
{
    return s_urgent;
}

void w_log_clear_urgent(void)
{
    s_urgent = false;
}

void w__log_state_loaded(void)
{
    w_state_t *st = w_state();
    const uint32_t next = s_first + s_count;
    if (st->log_next_seq > next) {
        /* The state is ahead of the ring: move the held events up to it. */
        renumber(st->log_next_seq - s_count);
    } else {
        sync_state_seq();
    }
}

/* ---- keeping the log across a deep sleep --------------------------------- */

static size_t blob_size(uint16_t count)
{
    return sizeof(w__log_hdr_t) + sizeof(w__ev_t) * count + sizeof s_side + 4;
}

size_t w_log_save(uint8_t *buf, size_t n)
{
    const size_t need = blob_size(s_count);
    if (!buf || n < need) {
        return 0;
    }
    w__log_hdr_t h;
    memset(&h, 0, sizeof h);
    h.magic = W__LOG_MAGIC;
    h.first = s_first;
    h.count = s_count;
    h.urgent = s_urgent;
    uint8_t *p = buf;
    memcpy(p, &h, sizeof h);
    p += sizeof h;
    for (uint32_t i = 0; i < s_count; i++) {
        memcpy(p, &s_ring[(s_head + i) % W_LOG_CAP], sizeof(w__ev_t));
        p += sizeof(w__ev_t);
    }
    memcpy(p, s_side, sizeof s_side);
    p += sizeof s_side;
    const uint32_t crc = w__crc32(buf, (size_t)(p - buf));
    p[0] = (uint8_t)crc;
    p[1] = (uint8_t)(crc >> 8);
    p[2] = (uint8_t)(crc >> 16);
    p[3] = (uint8_t)(crc >> 24);
    return need;
}

bool w_log_load(const uint8_t *buf, size_t n)
{
    w__log_hdr_t h;
    if (!buf || n < blob_size(0)) {
        return false;
    }
    memcpy(&h, buf, sizeof h);
    if (h.magic != W__LOG_MAGIC || h.count > W_LOG_CAP || n != blob_size(h.count)) {
        return false;
    }
    const uint8_t *tail = buf + n - 4;
    const uint32_t crc = (uint32_t)tail[0] | ((uint32_t)tail[1] << 8) | ((uint32_t)tail[2] << 16) |
                         ((uint32_t)tail[3] << 24);
    if (crc != w__crc32(buf, n - 4)) {
        return false;
    }
    const uint8_t *p = buf + sizeof h;
    memcpy(s_ring, p, sizeof(w__ev_t) * h.count);
    p += sizeof(w__ev_t) * h.count;
    memcpy(s_side, p, sizeof s_side);
    s_head = 0;
    s_count = h.count;
    s_first = h.first;
    s_urgent = h.urgent != 0;
    for (int i = 0; i < W__SIDES; i++) {
        if (s_side[i].n > 8) {
            s_side[i].n = 8;
        }
    }
    sides_prune();
    w__log_state_loaded();
    return true;
}

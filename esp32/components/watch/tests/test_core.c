/* SPDX-License-Identifier: Apache-2.0 */
/* Host tests for the watch core (../core). One file, no framework:
 *   tests/run.sh
 * builds it twice (plain, and with the address and undefined-behaviour
 * sanitizers) and runs both. */
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "w_core.h"

/* ---- the tiny harness ---------------------------------------------------- */

static int g_checks, g_failed_checks, g_tests, g_failed_tests;
static const char *g_test = "";

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_checks++;                                                              \
        if (!(cond)) {                                                           \
            g_failed_checks++;                                                   \
            printf("FAIL %s (line %d): %s\n", g_test, __LINE__, #cond);          \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        const long long va_ = (long long)(a), vb_ = (long long)(b);              \
        g_checks++;                                                              \
        if (va_ != vb_) {                                                        \
            g_failed_checks++;                                                   \
            printf("FAIL %s (line %d): %s == %s  (%lld vs %lld)\n", g_test,      \
                   __LINE__, #a, #b, va_, vb_);                                  \
        }                                                                        \
    } while (0)

#define CHECK_STR(a, b)                                                          \
    do {                                                                         \
        const char *sa_ = (a), *sb_ = (b);                                       \
        g_checks++;                                                              \
        if (strcmp(sa_, sb_) != 0) {                                             \
            g_failed_checks++;                                                   \
            printf("FAIL %s (line %d): %s == %s  (\"%s\" vs \"%s\")\n", g_test,  \
                   __LINE__, #a, #b, sa_, sb_);                                  \
        }                                                                        \
    } while (0)

/* Pacific time, a negative offset, as the family's is. */
#define OFF (-28800)

/* Days of the week used below. 2026-12-14 is a Monday. */
#define MON 20261214u
#define TUE 20261215u
#define WED 20261216u
#define THU 20261217u
#define FRI 20261218u
#define SAT 20261219u
#define SUN 20261220u
#define NEXT_MON 20261221u

static void at(uint32_t ymd, int hh, int mm, int ss)
{
    w_clock_set(w_time_to_epoch(ymd, hh * 60 + mm, OFF) + ss, OFF);
}

static void drop_log(void)
{
    w_log_ack(w_log_first_seq() + w_log_count());
    w_log_clear_urgent();
}

/* Factory fresh, default config, no clock, empty log. */
static void fresh(void)
{
    w_cfg_t c;
    w_clock_set(0, 0);
    w_clock_set_dst(0, 0);
    w_state_reset();
    w_cfg_defaults(&c);
    w_cfg_apply(&c);
    drop_log();
    w_rand_seed(12345);
    w_state_clear_dirty();
}

static bool ev_is(const w_event_t *e, const char *kind)
{
    char k[5];
    memcpy(k, e->kind, 4);
    k[4] = '\0';
    return strcmp(k, kind) == 0;
}

static int ev_count(const char *kind)
{
    int n = 0;
    w_event_t e = { 0 };
    for (uint32_t i = 0; w_log_get(i, &e); i++) {
        n += ev_is(&e, kind) ? 1 : 0;
    }
    return n;
}

/* The nth (0-based) event of a kind; n = -1 for the last. */
static bool ev_nth(const char *kind, int n, w_event_t *out)
{
    w_event_t e = { 0 };
    bool found = false;
    int seen = 0;
    memset(out, 0, sizeof *out);
    for (uint32_t i = 0; w_log_get(i, &e); i++) {
        if (!ev_is(&e, kind)) {
            continue;
        }
        if (n < 0 || seen == n) {
            *out = e;
            found = true;
            if (n >= 0) {
                return true;
            }
        }
        seen++;
    }
    return found;
}

static void use_cfg(const w_cfg_t *c)
{
    w_cfg_apply(c);
}

/* A heap copy with no terminator and no slack, so the sanitizer sees any
 * read past the end. */
static char *exact_copy(const char *s, size_t len)
{
    char *p = malloc(len ? len : 1);
    if (!p) {
        abort();
    }
    memcpy(p, s, len);
    return p;
}

static const char CFG_EXAMPLE[] =
    "{\"rev\":\"a1b2c3d4\",\n"
    " \"act\":[{\"id\":101,\"n\":\"Homework\",\"g\":0,\"k\":0,\"m\":0,\"d\":127,\"at\":-1,\"wk\":0},\n"
    "        {\"id\":105,\"n\":\"Piano\",\"g\":1,\"k\":1,\"m\":20,\"d\":127,\"at\":1020,\"wk\":5}],\n"
    " \"rew\":[{\"id\":201,\"n\":\"20 min YouTube\",\"p\":5,\"we\":0,\"mx\":0,\"fx\":0},\n"
    "        {\"id\":205,\"n\":\"10 more minutes of Snake\",\"p\":3,\"we\":0,\"mx\":0,\"fx\":10}],\n"
    " \"tt\":[[1,535,\"Morning meeting\"],[1,570,\"Math\"]],\n"
    " \"cd\":[[\"Your birthday\",20270501]],\n"
    " \"set\":{\"qs\":[510,930],\"qsd\":31,\"qb\":[1200,390],\"wake\":390,\"bed\":1200,\n"
    "        \"dl\":1110,\"rest\":1,\"bri\":0,\"scr\":5,\"snk\":10,\"mth\":0,\"mus\":1}}";

static const char WORDS_EXAMPLE[] =
    "{\"day\":\"2026-12-19\",\"w\":[\n"
    " {\"l\":\"ta\",\"w\":\"\xE0\xAE\xAA\xE0\xAE\xB1\xE0\xAE\xB5\xE0\xAF\x88\",\"r\":\"paravai\","
    "\"img\":\"ta-3fa2c1.a8\",\"iw\":300,\"ih\":96,\n"
    "  \"o\":[\"Bird\",\"Tree\",\"River\"],\"a\":0},\n"
    " {\"l\":\"en\",\"w\":\"curious\",\"o\":[\"Wanting to know more\",\"Very tired\",\"Full of food\"],"
    "\"a\":0}]}";

/* ---- time ---------------------------------------------------------------- */

static void test_time_known(void)
{
    w_time_t t;
    w_time_from_epoch(0, 0, &t);
    CHECK_EQ(t.ymd, 19700101);
    CHECK_EQ(t.wday, 3); /* Thursday */
    CHECK_EQ(t.minute_of_day, 0);
    CHECK_EQ(t.yyyyww, 197001);

    w_time_from_epoch(-1, 0, &t);
    CHECK_EQ(t.ymd, 19691231);
    CHECK_EQ(t.hour, 23);
    CHECK_EQ(t.min, 59);
    CHECK_EQ(t.sec, 59);
    CHECK_EQ(t.wday, 2);

    w_time_from_epoch(1700000000, 0, &t); /* 2023-11-14 22:13:20 UTC, a Tuesday */
    CHECK_EQ(t.year, 2023);
    CHECK_EQ(t.month, 11);
    CHECK_EQ(t.day, 14);
    CHECK_EQ(t.hour, 22);
    CHECK_EQ(t.min, 13);
    CHECK_EQ(t.sec, 20);
    CHECK_EQ(t.wday, 1);
    CHECK_EQ(t.minute_of_day, 22 * 60 + 13);
    CHECK_EQ(t.yyyyww, 202346);

    /* The same instant in Pacific time is still the 14th; in India the 15th. */
    w_time_from_epoch(1700000000, -28800, &t);
    CHECK_EQ(t.ymd, 20231114);
    CHECK_EQ(t.hour, 14);
    w_time_from_epoch(1700000000, 19800, &t);
    CHECK_EQ(t.ymd, 20231115);
    CHECK_EQ(t.hour, 3);
    CHECK_EQ(t.min, 43);
    CHECK_EQ(t.wday, 2);

    /* A negative offset across midnight and across the year. */
    w_time_from_epoch(w_time_to_epoch(20270101, 0, 0) + 3600, -28800, &t);
    CHECK_EQ(t.ymd, 20261231);
    CHECK_EQ(t.hour, 17);

    /* Leap days. */
    w_time_from_epoch(951782400, 0, &t); /* 2000-02-29, a Tuesday */
    CHECK_EQ(t.ymd, 20000229);
    CHECK_EQ(t.wday, 1);
    w_time_from_epoch(1709164800, 0, &t); /* 2024-02-29, a Thursday */
    CHECK_EQ(t.ymd, 20240229);
    CHECK_EQ(t.wday, 3);
    w_time_from_epoch(1709164800 + 86400, 0, &t);
    CHECK_EQ(t.ymd, 20240301);
    w_time_from_epoch(w_time_to_epoch(21000228, 0, 0) + 86400, 0, &t); /* 2100 is not a leap year */
    CHECK_EQ(t.ymd, 21000301);
    w_time_from_epoch(4102444800LL, 0, &t); /* 2100-01-01, a Friday */
    CHECK_EQ(t.ymd, 21000101);
    CHECK_EQ(t.wday, 4);

    CHECK_EQ(w_time_to_epoch(19700101, 0, 0), 0);
    CHECK_EQ(w_time_to_epoch(20231114, 22 * 60 + 13, 0), 1700000000 - 20);
    CHECK_EQ(w_time_to_epoch(20231114, 14 * 60 + 13, -28800), 1700000000 - 20);
    CHECK_EQ(w_time_to_epoch(20240229, 0, 0), 1709164800);

    CHECK_EQ(w_days_between(20261214, 20261214), 0);
    CHECK_EQ(w_days_between(20261214, 20261221), 7);
    CHECK_EQ(w_days_between(20261221, 20261214), -7);
    CHECK_EQ(w_days_between(20240228, 20240301), 2);
    CHECK_EQ(w_days_between(20230228, 20230301), 1);
    CHECK_EQ(w_days_between(20261214, 20270501), 138);
    CHECK_EQ(w_days_between(20000101, 21000101), 36525);
}

static void test_time_iso_weeks(void)
{
    static const struct {
        uint32_t ymd, yyyyww;
        int wday;
    } cases[] = {
        { 20261214, 202651, 0 }, { 20261220, 202651, 6 }, { 20261221, 202652, 0 },
        { 20261231, 202653, 3 }, /* a Thursday: 2026 has 53 weeks */
        { 20270101, 202653, 4 }, { 20270103, 202653, 6 }, { 20270104, 202701, 0 },
        { 20241229, 202452, 6 }, { 20241230, 202501, 0 }, /* Monday of week 1 is in December */
        { 20250101, 202501, 2 }, { 20210103, 202053, 6 }, { 20210104, 202101, 0 },
        { 20200101, 202001, 2 }, { 20191230, 202001, 0 }, { 20160103, 201553, 6 },
        { 20240229, 202409, 3 }, { 20281231, 202852, 6 }, { 20290101, 202901, 0 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        w_time_t t;
        w_time_from_epoch(w_time_to_epoch(cases[i].ymd, 12 * 60, 0), 0, &t);
        CHECK_EQ(t.ymd, cases[i].ymd);
        CHECK_EQ(t.yyyyww, cases[i].yyyyww);
        CHECK_EQ(t.wday, cases[i].wday);
    }
}

/* Against the C library, over 1960 to 2100 and several offsets. */
static void test_time_against_libc(void)
{
    static const int32_t offs[] = { 0, -28800, -25200, 19800, 45900, -43200, 50400 };
    int bad = 0;
    for (int64_t utc = -315619200LL; utc < 4102444800LL && bad < 5; utc += 86400 * 3 + 12347) {
        for (size_t o = 0; o < sizeof offs / sizeof offs[0]; o++) {
            w_time_t t;
            struct tm tm;
            char week[16], mine[16];
            const time_t local = (time_t)(utc + offs[o]);
            gmtime_r(&local, &tm);
            w_time_from_epoch(utc, offs[o], &t);
            strftime(week, sizeof week, "%G%V", &tm);
            snprintf(mine, sizeof mine, "%06u", (unsigned)t.yyyyww);
            const bool same = t.year == tm.tm_year + 1900 && t.month == tm.tm_mon + 1 &&
                              t.day == tm.tm_mday && t.hour == tm.tm_hour && t.min == tm.tm_min &&
                              t.sec == tm.tm_sec && t.wday == (tm.tm_wday + 6) % 7 &&
                              t.minute_of_day == tm.tm_hour * 60 + tm.tm_min &&
                              strcmp(week, mine) == 0 &&
                              t.ymd == (uint32_t)((tm.tm_year + 1900) * 10000 +
                                                  (tm.tm_mon + 1) * 100 + tm.tm_mday);
            if (!same) {
                bad++;
                printf("  time mismatch at utc %lld off %d\n", (long long)utc, (int)offs[o]);
            }
            /* And back again. */
            if (w_time_to_epoch(t.ymd, t.minute_of_day, offs[o]) + t.sec != utc) {
                bad++;
                printf("  round trip mismatch at utc %lld off %d\n", (long long)utc, (int)offs[o]);
            }
        }
    }
    CHECK_EQ(bad, 0);
}

static void test_fmt_clock(void)
{
    char b[16];
    CHECK_STR(w_fmt_clock(0, b, sizeof b), "12:00");
    CHECK_STR(w_fmt_clock(16 * 60 + 12, b, sizeof b), "4:12");
    CHECK_STR(w_fmt_clock(12 * 60 + 5, b, sizeof b), "12:05");
    CHECK_STR(w_fmt_clock(23 * 60 + 59, b, sizeof b), "11:59");
    CHECK_STR(w_fmt_clock(9 * 60, b, sizeof b), "9:00");
    CHECK_STR(w_fmt_clock_ampm(17 * 60, b, sizeof b), "5:00 PM");
    CHECK_STR(w_fmt_clock_ampm(0, b, sizeof b), "12:00 AM");
    CHECK_STR(w_fmt_clock_ampm(12 * 60, b, sizeof b), "12:00 PM");
    CHECK_STR(w_fmt_clock_ampm(6 * 60 + 30, b, sizeof b), "6:30 AM");
    CHECK_STR(w_fmt_clock_ampm(23 * 60 + 59, b, sizeof b), "11:59 PM");
    /* A short buffer is cut, not overrun. */
    char small[4];
    w_fmt_clock_ampm(17 * 60, small, sizeof small);
    CHECK_STR(small, "5:0");
}

static void test_clock(void)
{
    w_time_t t;
    int64_t dst_at = 1;
    int32_t dst_off = 1;
    CHECK(!w_clock_valid());
    CHECK_EQ(w_tick(), 0); /* no clock: nothing happens */
    CHECK_EQ(w_state()->day, 0);
    CHECK(!w_clock_get_dst(&dst_at, &dst_off));
    CHECK_EQ(dst_at, 0);

    at(MON, 9, 30, 15);
    CHECK(w_clock_valid());
    CHECK_EQ(w_clock_off(), OFF);
    w_clock_now(&t);
    CHECK_EQ(t.ymd, MON);
    CHECK_EQ(t.hour, 9);
    CHECK_EQ(t.min, 30);
    CHECK_EQ(t.sec, 15);
    CHECK_EQ(t.wday, 0);

    /* A change of offset takes effect at its moment and not before. */
    const int64_t change = w_clock_utc() + 3600;
    w_clock_set_dst(change, OFF + 3600);
    CHECK_EQ(w_clock_off(), OFF);
    CHECK(w_clock_get_dst(&dst_at, &dst_off));
    CHECK_EQ(dst_at, change);
    CHECK_EQ(dst_off, OFF + 3600);
    w_clock_set(change - 1, OFF);
    CHECK_EQ(w_clock_off(), OFF);
    w_clock_set(change, OFF);
    CHECK_EQ(w_clock_off(), OFF + 3600);
    w_clock_now(&t);
    CHECK_EQ(t.hour, 11);
    CHECK_EQ(t.min, 30);
    w_clock_set_dst(0, 0);
    CHECK_EQ(w_clock_off(), OFF);
}

/* ---- JSON ---------------------------------------------------------------- */

static void test_json_reader(void)
{
    static const char doc[] =
        " { \"a\" : 12 , \"b\":\"x\\ty\\\"z\\\\\\/\" ,\r\n \"neg\":-7,\"big\":1766189523000,"
        "\"arr\":[1, [2,3] ,{\"k\":4},\"s\"], \"obj\":{\"in\":{\"deep\":[true,false,null]}},"
        "\"u\":\"\\u0041\\u00e9\\u0BAA\\uD83D\\uDE00\",\"empty\":[],\"f\":2.75,\"e\":1e3,"
        "\"a\":99 } ";
    char *heap = exact_copy(doc, sizeof doc - 1);
    const w_json_t root = { heap, heap + sizeof doc - 1 };
    w_json_t v, it, item, inner;
    int32_t i32 = 0;
    int64_t i64 = 0;
    char s[32];

    CHECK(w_json_find(&root, "a", &v) && w_json_int(&v, &i32) && i32 == 12); /* the first "a" */
    CHECK(w_json_find(&root, "neg", &v) && w_json_int(&v, &i32) && i32 == -7);
    CHECK(w_json_find(&root, "big", &v) && !w_json_int(&v, &i32)); /* does not fit 32 bits */
    CHECK(w_json_i64(&v, &i64) && i64 == 1766189523000LL);
    CHECK(w_json_find(&root, "b", &v) && w_json_str(&v, s, sizeof s));
    CHECK_STR(s, "x\ty\"z\\/");
    CHECK(!w_json_int(&v, &i32)); /* a string is not a number */
    CHECK(!w_json_find(&root, "missing", &v));
    CHECK(!w_json_find(&root, "k", &v)); /* a key of a nested object is not a key here */
    CHECK(w_json_find(&root, "f", &v) && w_json_int(&v, &i32) && i32 == 2);
    CHECK(w_json_find(&root, "e", &v) && !w_json_int(&v, &i32));

    /* \u escapes: ASCII, two bytes, three bytes (Tamil pa), a surrogate pair. */
    CHECK(w_json_find(&root, "u", &v) && w_json_str(&v, s, sizeof s));
    CHECK_STR(s, "A\xC3\xA9\xE0\xAE\xAA\xF0\x9F\x98\x80");

    /* Arrays, nested values as single items. */
    CHECK(w_json_find(&root, "arr", &v));
    it.p = NULL;
    CHECK(w_json_next(&v, &it, &item) && w_json_int(&item, &i32) && i32 == 1);
    CHECK(w_json_next(&v, &it, &item));
    inner.p = NULL;
    w_json_t sub;
    CHECK(w_json_next(&item, &inner, &sub) && w_json_int(&sub, &i32) && i32 == 2);
    CHECK(w_json_next(&item, &inner, &sub) && w_json_int(&sub, &i32) && i32 == 3);
    CHECK(!w_json_next(&item, &inner, &sub));
    CHECK(w_json_next(&v, &it, &item) && w_json_find(&item, "k", &sub) && w_json_int(&sub, &i32) &&
          i32 == 4);
    CHECK(w_json_next(&v, &it, &item) && w_json_str(&item, s, sizeof s));
    CHECK_STR(s, "s");
    CHECK(!w_json_next(&v, &it, &item));
    CHECK(!w_json_next(&v, &it, &item)); /* and stays finished */
    CHECK(w_json_find(&root, "empty", &v));
    it.p = NULL;
    CHECK(!w_json_next(&v, &it, &item));

    /* Nested objects, and true and false as numbers. */
    CHECK(w_json_find(&root, "obj", &v) && w_json_find(&v, "in", &item) &&
          w_json_find(&item, "deep", &sub));
    it.p = NULL;
    CHECK(w_json_next(&sub, &it, &item) && w_json_int(&item, &i32) && i32 == 1);
    CHECK(w_json_next(&sub, &it, &item) && w_json_int(&item, &i32) && i32 == 0);
    CHECK(w_json_next(&sub, &it, &item) && !w_json_int(&item, &i32)); /* null */

    /* Not an object, not an array. */
    CHECK(w_json_find(&root, "a", &v));
    CHECK(!w_json_find(&v, "a", &item));
    it.p = NULL;
    CHECK(!w_json_next(&v, &it, &item));
    free(heap);

    /* Numbers at the limits. */
    static const char lim[] = "[2147483647,-2147483648,2147483648,9223372036854775807,"
                              "-9223372036854775808,9223372036854775808,-,1x]";
    const w_json_t arr = { lim, lim + sizeof lim - 1 };
    it.p = NULL;
    CHECK(w_json_next(&arr, &it, &item) && w_json_int(&item, &i32) && i32 == INT32_MAX);
    CHECK(w_json_next(&arr, &it, &item) && w_json_int(&item, &i32) && i32 == INT32_MIN);
    CHECK(w_json_next(&arr, &it, &item) && !w_json_int(&item, &i32));
    CHECK(w_json_next(&arr, &it, &item) && w_json_i64(&item, &i64) && i64 == INT64_MAX);
    CHECK(w_json_next(&arr, &it, &item) && w_json_i64(&item, &i64) && i64 == INT64_MIN);
    CHECK(w_json_next(&arr, &it, &item) && !w_json_i64(&item, &i64));
    CHECK(w_json_next(&arr, &it, &item) && !w_json_i64(&item, &i64));
    CHECK(w_json_next(&arr, &it, &item) && !w_json_i64(&item, &i64));
}

static void test_json_strings(void)
{
    char s[8];
    w_json_t v;

    /* Cut at a character boundary: 3-byte letters into 7 bytes of room. */
    static const char tamil[] = "\"\xE0\xAE\xAA\xE0\xAE\xB1\xE0\xAE\xB5\xE0\xAF\x88\"";
    v.p = tamil;
    v.end = tamil + sizeof tamil - 1;
    CHECK(w_json_str(&v, s, sizeof s));
    CHECK_STR(s, "\xE0\xAE\xAA\xE0\xAE\xB1");
    char one[2];
    CHECK(w_json_str(&v, one, sizeof one));
    CHECK_STR(one, "");
    /* The same from escapes, and a shorter letter does not sneak in after the cut. */
    static const char esc[] = "\"\\u0BAA\\u0BB1\\u0BB5x\"";
    v.p = esc;
    v.end = esc + sizeof esc - 1;
    CHECK(w_json_str(&v, s, sizeof s));
    CHECK_STR(s, "\xE0\xAE\xAA\xE0\xAE\xB1");

    /* Unterminated strings and broken escapes are refused, and still end in 0. */
    static const char open[] = "\"abc";
    v.p = open;
    v.end = open + sizeof open - 1;
    CHECK(!w_json_str(&v, s, sizeof s));
    static const char bad_u[] = "\"a\\u12G4\"";
    v.p = bad_u;
    v.end = bad_u + sizeof bad_u - 1;
    CHECK(!w_json_str(&v, s, sizeof s));
    CHECK_STR(s, "a");
    static const char tail[] = "\"ab\\";
    char *heap = exact_copy(tail, sizeof tail - 1);
    v.p = heap;
    v.end = heap + sizeof tail - 1;
    CHECK(!w_json_str(&v, s, sizeof s));
    free(heap);
    /* A lone surrogate becomes the replacement character. */
    static const char lone[] = "\"\\uD83Dx\"";
    v.p = lone;
    v.end = lone + sizeof lone - 1;
    CHECK(w_json_str(&v, s, sizeof s));
    CHECK_STR(s, "\xEF\xBF\xBDx");
    CHECK(!w_json_str(&v, s, 0));
}

static void test_json_limits(void)
{
    w_json_t v, root;
    /* Nesting within the bound is read; far beyond it is refused, not followed. */
    static const char ok[] = "{\"a\":[[[[[[[[1]]]]]]]],\"b\":5}";
    root.p = ok;
    root.end = ok + sizeof ok - 1;
    int32_t n = 0;
    CHECK(w_json_find(&root, "b", &v) && w_json_int(&v, &n) && n == 5);

    char deep[600];
    size_t len = 0;
    len += (size_t)snprintf(deep + len, sizeof deep - len, "{\"a\":");
    for (int i = 0; i < 200; i++) {
        deep[len++] = '[';
    }
    for (int i = 0; i < 200; i++) {
        deep[len++] = ']';
    }
    len += (size_t)snprintf(deep + len, sizeof deep - len, ",\"b\":5}");
    root.p = deep;
    root.end = deep + len;
    CHECK(!w_json_find(&root, "b", &v));
    CHECK(!w_json_find(&root, "a", &v));

    /* Mismatched and unclosed brackets. */
    static const char mism[] = "{\"a\":[1,2},\"b\":5}";
    root.p = mism;
    root.end = mism + sizeof mism - 1;
    CHECK(!w_json_find(&root, "b", &v));
    static const char cut[] = "{\"a\":[1,2";
    char *heap = exact_copy(cut, sizeof cut - 1);
    root.p = heap;
    root.end = heap + sizeof cut - 1;
    CHECK(!w_json_find(&root, "a", &v));
    free(heap);

    /* Every prefix of a document: no read past the end, whatever it finds. */
    for (size_t cutlen = 0; cutlen < sizeof CFG_EXAMPLE; cutlen++) {
        char *h = exact_copy(CFG_EXAMPLE, cutlen);
        w_json_t it = { NULL, NULL }, item;
        char s[16];
        root.p = h;
        root.end = h + cutlen;
        if (w_json_find(&root, "act", &v)) {
            while (w_json_next(&v, &it, &item)) {
                w_json_t f;
                if (w_json_find(&item, "n", &f)) {
                    (void)w_json_str(&f, s, sizeof s);
                }
            }
        }
        (void)w_json_find(&root, "set", &v);
        free(h);
    }
    CHECK(true);
}

/* ---- config -------------------------------------------------------------- */

static void test_cfg_defaults(void)
{
    const w_cfg_t *c = w_cfg();
    CHECK_STR(c->rev, "");
    CHECK_EQ(c->n_act, 10);
    CHECK_EQ(c->n_rew, 10);
    CHECK_EQ(c->n_tt, 0);
    CHECK_EQ(c->n_cd, 0);
    static const struct {
        const char *name;
        int group, kind, minutes, at, weekly;
    } acts[10] = {
        { "Homework", W_GRP_MUST, W_KIND_TICK, 0, -1, 0 },
        { "Read a few pages", W_GRP_MUST, W_KIND_TICK, 0, -1, 3 },
        { "Put toys away", W_GRP_MUST, W_KIND_TICK, 0, -1, 0 },
        { "Put shoes away", W_GRP_MUST, W_KIND_TICK, 0, -1, 0 },
        { "Piano", W_GRP_PRACTICE, W_KIND_TIMER, 20, 1020, 5 },
        { "Drawing", W_GRP_PRACTICE, W_KIND_TIMER, 15, -1, 0 },
        { "Math", W_GRP_PRACTICE, W_KIND_TIMER, 15, -1, 0 },
        { "Clothes in the washer", W_GRP_PRACTICE, W_KIND_TICK, 0, -1, 0 },
        { "Set the table", W_GRP_PRACTICE, W_KIND_TICK, 0, -1, 0 },
        { "Reading", W_GRP_TRACK, W_KIND_TIMER, 30, -1, 0 },
    };
    for (int i = 0; i < 10; i++) {
        const w_act_t *a = &c->act[i];
        CHECK_STR(a->name, acts[i].name);
        CHECK_EQ(a->group, acts[i].group);
        CHECK_EQ(a->kind, acts[i].kind);
        CHECK_EQ(a->minutes, acts[i].minutes);
        CHECK_EQ(a->remind_at, acts[i].at);
        CHECK_EQ(a->weekly, acts[i].weekly);
        CHECK_EQ(a->days, 127);
        CHECK(a->id != 0);
        CHECK(w_cfg_act(a->id) == a);
        for (int j = 0; j < i; j++) {
            CHECK(c->act[j].id != a->id);
        }
    }
    static const struct {
        const char *name;
        int peanuts, weekend, snake;
    } rews[10] = {
        { "20 min YouTube", 5, 0, 0 },    { "Stay up 15 min later", 4, 1, 0 },
        { "Friday movie pick", 10, 0, 0 }, { "Ice cream trip", 15, 0, 0 },
        { "10 more minutes of games", 3, 0, 10 },
        { "A small toy", 12, 0, 0 },
        { "Trip to the playground", 8, 0, 0 },
        { "Family game night", 8, 1, 0 },
        { "Playdate with a friend", 12, 1, 0 },
        { "Bake cookies together", 10, 0, 0 },
    };
    for (int i = 0; i < 10; i++) {
        const w_rew_t *r = &c->rew[i];
        CHECK_STR(r->name, rews[i].name);
        CHECK_EQ(r->peanuts, rews[i].peanuts);
        CHECK_EQ(r->weekend_only, rews[i].weekend);
        CHECK_EQ(r->snake_min, rews[i].snake);
        CHECK_EQ(r->max_week, 0);
        CHECK(r->id != 0 && w_cfg_rew(r->id) == r);
        for (int j = 0; j < i; j++) {
            CHECK(c->rew[j].id != r->id);
        }
    }
    CHECK_EQ(c->set.qs_start, 510);
    CHECK_EQ(c->set.qs_end, 930);
    CHECK_EQ(c->set.qs_days, 31);
    CHECK_EQ(c->set.qb_start, 1200);
    CHECK_EQ(c->set.qb_end, 390);
    CHECK_EQ(c->set.wake, 390);
    CHECK_EQ(c->set.bed, 1200);
    CHECK_EQ(c->set.deadline, 1110);
    CHECK_EQ(c->set.rest_days, 1);
    CHECK_EQ(c->set.brightness, 1);
    CHECK_EQ(c->set.screen_s, 5);
    CHECK_EQ(c->set.snake_min, 10);
    CHECK_EQ(c->set.math_level, 0);
    CHECK(w_cfg_act(0) == NULL);
    CHECK(w_cfg_act(9999) == NULL);
    CHECK(w_cfg_rew(9999) == NULL);
}

static void test_cfg_parse_example(void)
{
    w_cfg_t c;
    memset(&c, 0xAA, sizeof c);
    CHECK(w_cfg_parse(CFG_EXAMPLE, sizeof CFG_EXAMPLE - 1, &c));
    CHECK_STR(c.rev, "a1b2c3d4");
    CHECK_EQ(c.n_act, 2);
    CHECK_EQ(c.act[0].id, 101);
    CHECK_STR(c.act[0].name, "Homework");
    CHECK_EQ(c.act[0].group, W_GRP_MUST);
    CHECK_EQ(c.act[0].kind, W_KIND_TICK);
    CHECK_EQ(c.act[0].days, 127);
    CHECK_EQ(c.act[0].remind_at, -1);
    CHECK_EQ(c.act[1].id, 105);
    CHECK_STR(c.act[1].name, "Piano");
    CHECK_EQ(c.act[1].group, W_GRP_PRACTICE);
    CHECK_EQ(c.act[1].kind, W_KIND_TIMER);
    CHECK_EQ(c.act[1].minutes, 20);
    CHECK_EQ(c.act[1].remind_at, 1020);
    CHECK_EQ(c.act[1].weekly, 5);
    CHECK_EQ(c.n_rew, 2);
    CHECK_EQ(c.rew[0].id, 201);
    CHECK_STR(c.rew[0].name, "20 min YouTube");
    CHECK_EQ(c.rew[0].peanuts, 5);
    CHECK_EQ(c.rew[1].id, 205);
    CHECK_EQ(c.rew[1].peanuts, 3);
    CHECK_EQ(c.rew[1].snake_min, 10);
    CHECK_EQ(c.n_tt, 2);
    CHECK_EQ(c.tt[0].day, 0); /* the wire's 1 is Monday */
    CHECK_EQ(c.tt[0].start, 535);
    CHECK_STR(c.tt[0].name, "Morning meeting");
    CHECK_EQ(c.tt[1].start, 570);
    CHECK_STR(c.tt[1].name, "Math");
    CHECK_EQ(c.n_cd, 1);
    CHECK_STR(c.cd[0].name, "Your birthday");
    CHECK_EQ(c.cd[0].ymd, 20270501);
    CHECK_EQ(c.set.qs_start, 510);
    CHECK_EQ(c.set.qs_end, 930);
    CHECK_EQ(c.set.qs_days, 31);
    CHECK_EQ(c.set.qb_start, 1200);
    CHECK_EQ(c.set.qb_end, 390);
    CHECK_EQ(c.set.wake, 390);
    CHECK_EQ(c.set.bed, 1200);
    CHECK_EQ(c.set.deadline, 1110);
    CHECK_EQ(c.set.rest_days, 1);
    CHECK_EQ(c.set.screen_s, 5);
    CHECK_EQ(c.set.snake_min, 10);
    CHECK_EQ(c.set.math_level, 0);
    CHECK_EQ(c.set.muse_side, 1);

    /* Unknown keys are ignored; missing settings keep the defaults; alarms off. */
    static const char sparse[] =
        "{\"future\":{\"x\":[1,2,3]},\"rev\":\"r2\",\"act\":[{\"id\":7,\"n\":\"Chess\",\"zz\":1}],"
        "\"set\":{\"wake\":-1,\"bed\":-1,\"dl\":-1,\"qs\":[-1,-1],\"mth\":4,\"bri\":2}}";
    CHECK(w_cfg_parse(sparse, sizeof sparse - 1, &c));
    CHECK_STR(c.rev, "r2");
    CHECK_EQ(c.n_act, 1);
    CHECK_EQ(c.act[0].days, 127);
    CHECK_EQ(c.act[0].remind_at, -1);
    CHECK_EQ(c.n_rew, 0);
    CHECK_EQ(c.set.wake, -1);
    CHECK_EQ(c.set.bed, -1);
    CHECK_EQ(c.set.deadline, -1);
    CHECK_EQ(c.set.qs_start, -1);
    CHECK_EQ(c.set.qs_end, -1);
    CHECK_EQ(c.set.qb_start, 1200); /* not sent: the default */
    CHECK_EQ(c.set.math_level, 4);
    CHECK_EQ(c.set.muse_side, 0);
    CHECK_EQ(c.set.brightness, 2);
    CHECK_EQ(c.set.screen_s, 5);
    CHECK_EQ(c.set.rest_days, 1);
}

static void test_cfg_parse_malformed(void)
{
    w_cfg_t c;
    /* Every proper prefix of a good config is refused (and never overread). */
    int accepted = 0;
    for (size_t len = 0; len + 1 < sizeof CFG_EXAMPLE; len++) {
        char *h = exact_copy(CFG_EXAMPLE, len);
        accepted += w_cfg_parse(h, len, &c) ? 1 : 0;
        free(h);
    }
    CHECK_EQ(accepted, 0);

    static const char *const bad[] = {
        "",
        "null",
        "[]",
        "{}",                                                    /* no rev */
        "{\"rev\":5}",                                           /* rev is not text */
        "{\"rev\":\"x\",\"act\":{}}",                            /* act is not a list */
        "{\"rev\":\"x\",\"act\":[5]}",                           /* a row is not an object */
        "{\"rev\":\"x\",\"act\":[{\"n\":\"No id\"}]}",
        "{\"rev\":\"x\",\"act\":[{\"id\":0,\"n\":\"Zero\"}]}",
        "{\"rev\":\"x\",\"act\":[{\"id\":70000,\"n\":\"Big\"}]}",
        "{\"rev\":\"x\",\"act\":[{\"id\":5}]}",                  /* no name */
        "{\"rev\":\"x\",\"act\":[{\"id\":5,\"n\":7}]}",
        "{\"rev\":\"x\",\"act\":[{\"id\":5,\"n\":\"A\",\"m\":\"ten\"}]}",
        "{\"rev\":\"x\",\"rew\":[{\"id\":5}]}",
        "{\"rev\":\"x\",\"tt\":[[1,535]]}",                      /* a short row */
        "{\"rev\":\"x\",\"tt\":[{\"d\":1}]}",
        "{\"rev\":\"x\",\"cd\":[[\"Trip\"]]}",
        "{\"rev\":\"x\",\"set\":[]}",
        "{\"rev\":\"x\",\"set\":{\"wake\":\"early\"}}",
        "{\"rev\":\"x\"} trailing",
        "{\"rev\":\"x\",\"act\":[}",
        "{\"rev\":\"x\"",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        const bool ok = w_cfg_parse(bad[i], strlen(bad[i]), &c);
        if (ok) {
            printf("  accepted: %s\n", bad[i]);
        }
        CHECK(!ok);
    }
    CHECK(!w_cfg_parse(NULL, 0, &c));

    /* Random damage never crashes or overreads; what it returns is its own
     * business. */
    uint32_t lcg = 7;
    for (int round = 0; round < 3000; round++) {
        char *h = exact_copy(CFG_EXAMPLE, sizeof CFG_EXAMPLE - 1);
        for (int k = 0; k < 3; k++) {
            lcg = lcg * 1664525u + 1013904223u;
            const size_t pos = (lcg >> 8) % (sizeof CFG_EXAMPLE - 1);
            lcg = lcg * 1664525u + 1013904223u;
            h[pos] = (char)(lcg >> 16);
        }
        if (w_cfg_parse(h, sizeof CFG_EXAMPLE - 1, &c)) {
            CHECK(c.n_act <= W_MAX_ACT && c.n_rew <= W_MAX_REW && c.n_tt <= W_MAX_TT &&
                  c.n_cd <= W_MAX_CD);
            CHECK(memchr(c.rev, 0, sizeof c.rev) != NULL);
        }
        free(h);
    }
}

static void test_cfg_parse_oversized(void)
{
    static char big[16384];
    size_t n = 0;
#define ADD(...) n += (size_t)snprintf(big + n, sizeof big - n, __VA_ARGS__)
    ADD("{\"rev\":\"0123456789abcdefXYZ\",\"act\":[");
    for (int i = 0; i < 30; i++) {
        ADD("%s{\"id\":%d,\"n\":\"Activity number %d with a very long name indeed\",\"g\":%d,"
            "\"k\":1,\"m\":%d,\"d\":255,\"at\":%d,\"wk\":%d}",
            i ? "," : "", 1000 + i, i, i % 5, i == 3 ? 0 : 999, i == 4 ? 5000 : 600, i == 5 ? 40 : 0);
    }
    ADD(",{\"id\":1001,\"n\":\"Duplicate id\"}],\"rew\":[");
    for (int i = 0; i < 20; i++) {
        ADD("%s{\"id\":%d,\"n\":\"Reward %d\",\"p\":%d,\"we\":%d,\"mx\":2,\"fx\":0}", i ? "," : "",
            2000 + i, i, i == 0 ? 3000 : 5, i % 2);
    }
    ADD("],\"tt\":[");
    for (int i = 0; i < 70; i++) {
        ADD("%s[%d,%d,\"Lesson %d\"]", i ? "," : "", i % 7 + 1, 480 + i, i);
    }
    ADD(",[9,480,\"No such day\"]],\"cd\":[");
    for (int i = 0; i < 12; i++) {
        ADD("%s[\"Day %d\",202701%02d]", i ? "," : "", i, i + 1);
    }
    ADD("],\"set\":{\"qs\":[3000,10],\"qsd\":255,\"wake\":1440,\"bed\":-5,\"dl\":1439,\"rest\":9,"
        "\"bri\":7,\"scr\":999,\"snk\":300,\"mth\":8}}");
#undef ADD
    CHECK(n < sizeof big);

    w_cfg_t c;
    CHECK(w_cfg_parse(big, n, &c));
    CHECK_STR(c.rev, "0123456789a"); /* 11 characters fit */
    CHECK_EQ(c.n_act, W_MAX_ACT);
    CHECK_EQ(c.n_rew, W_MAX_REW);
    CHECK_EQ(c.n_tt, W_MAX_TT);
    CHECK_EQ(c.n_cd, W_MAX_CD);
    for (int i = 0; i < c.n_act; i++) {
        CHECK_EQ(c.act[i].id, 1000 + i); /* Sheet order, the first 24 */
        CHECK_EQ(strlen(c.act[i].name), 28);
        CHECK(c.act[i].group <= W_GRP_TRACK);
        CHECK_EQ(c.act[i].days, 127);
    }
    CHECK_STR(c.act[0].name, "Activity number 0 with a ver");
    CHECK_EQ(c.act[0].minutes, 255);
    CHECK_EQ(c.act[0].kind, W_KIND_TIMER);
    CHECK_EQ(c.act[3].kind, W_KIND_TICK); /* a timer of 0 minutes is a tick */
    CHECK_EQ(c.act[3].group, W_GRP_TRACK); /* group 3 is clamped */
    CHECK_EQ(c.act[4].remind_at, -1);      /* not a time of day */
    CHECK_EQ(c.act[0].remind_at, 600);
    CHECK_EQ(c.act[5].weekly, 7);
    CHECK_EQ(c.rew[0].peanuts, 255);
    CHECK_EQ(c.rew[1].weekend_only, 1);
    CHECK_EQ(c.rew[1].max_week, 2);
    CHECK_EQ(c.set.qs_start, -1);
    CHECK_EQ(c.set.qs_end, -1);
    CHECK_EQ(c.set.qs_days, 127);
    CHECK_EQ(c.set.wake, -1);
    CHECK_EQ(c.set.bed, -1);
    CHECK_EQ(c.set.deadline, 1439);
    CHECK_EQ(c.set.rest_days, 6);
    CHECK_EQ(c.set.brightness, 2);
    CHECK_EQ(c.set.screen_s, 255);
    CHECK_EQ(w_screen_timeout_s(false), 5);
    CHECK_EQ(c.set.snake_min, 255);
    CHECK_EQ(c.set.math_level, 5);
    use_cfg(&c);
    CHECK_EQ(w_screen_timeout_s(false), 60);

    /* A config with a duplicate id inside the limit keeps the first. */
    static const char dup[] = "{\"rev\":\"d\",\"act\":[{\"id\":5,\"n\":\"One\"},{\"id\":5,\"n\":\"Two\"},"
                              "{\"id\":6,\"n\":\"Three\"}]}";
    CHECK(w_cfg_parse(dup, sizeof dup - 1, &c));
    CHECK_EQ(c.n_act, 2);
    CHECK_STR(c.act[0].name, "One");
    CHECK_STR(c.act[1].name, "Three");
}

/* ---- today --------------------------------------------------------------- */

static void test_today_by_weekday(void)
{
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.act[0].days = 1;           /* Homework: Monday only */
    c.act[1].days = 1 | 4 | 16;  /* Read a few pages: Monday, Wednesday, Friday */
    c.act[5].days = 32 | 64;     /* Drawing: the weekend */
    c.act[9].days = 64;          /* Reading: Sunday */
    use_cfg(&c);
    uint16_t ids[W_MAX_ACT];

    CHECK_EQ(w_today_list(W_GRP_MUST, ids, W_MAX_ACT), 0); /* no clock, no today */

    at(MON, 10, 0, 0);
    CHECK_EQ(w_today_list(W_GRP_MUST, ids, W_MAX_ACT), 4);
    CHECK_EQ(ids[0], 101);
    CHECK_EQ(ids[1], 102);
    CHECK_EQ(ids[2], 103);
    CHECK_EQ(ids[3], 104);
    CHECK_EQ(w_today_list(W_GRP_PRACTICE, ids, W_MAX_ACT), 4);
    CHECK_EQ(ids[0], 105);
    CHECK_EQ(ids[1], 107);
    CHECK_EQ(w_today_list(W_GRP_TRACK, ids, W_MAX_ACT), 0);
    CHECK_EQ(w_today_must_total(), 4);
    CHECK_EQ(w_today_total(), 8);
    CHECK_EQ(w_today_list(W_GRP_MUST, ids, 2), 2); /* no more than asked for */

    at(TUE, 10, 0, 0);
    CHECK_EQ(w_today_list(W_GRP_MUST, ids, W_MAX_ACT), 2);
    CHECK_EQ(ids[0], 103);
    CHECK_EQ(ids[1], 104);
    CHECK_EQ(w_today_total(), 6);

    at(WED, 10, 0, 0);
    CHECK_EQ(w_today_list(W_GRP_MUST, ids, W_MAX_ACT), 3);
    CHECK_EQ(ids[0], 102);

    at(SAT, 10, 0, 0);
    CHECK_EQ(w_today_list(W_GRP_MUST, ids, W_MAX_ACT), 2);
    CHECK_EQ(w_today_list(W_GRP_PRACTICE, ids, W_MAX_ACT), 5);
    CHECK_EQ(ids[1], 106);
    CHECK_EQ(w_today_list(W_GRP_TRACK, ids, W_MAX_ACT), 0);

    at(SUN, 10, 0, 0);
    CHECK_EQ(w_today_list(W_GRP_TRACK, ids, W_MAX_ACT), 1);
    CHECK_EQ(ids[0], 110);
    /* Just before and after local midnight. */
    at(SUN, 23, 59, 59);
    CHECK_EQ(w_today_list(W_GRP_TRACK, ids, W_MAX_ACT), 1);
    at(NEXT_MON, 0, 0, 0);
    CHECK_EQ(w_today_list(W_GRP_TRACK, ids, W_MAX_ACT), 0);
    CHECK_EQ(w_today_list(W_GRP_MUST, ids, W_MAX_ACT), 4);
}

static void test_tick_untick_peanuts(void)
{
    w_event_t e = { 0 };
    CHECK(!w_today_tick(101)); /* no clock yet */
    at(MON, 16, 0, 0);
    CHECK_EQ(w_tick(), 0);
    w_state_clear_dirty();

    CHECK_EQ(w_peanuts(), 0);
    CHECK(!w_today_is_done(101));
    CHECK(w_today_tick(101));
    CHECK(w_state_dirty());
    CHECK(w_today_is_done(101));
    CHECK_EQ(w_peanuts(), 1);
    CHECK_EQ(w_today_peanuts_earned(), 1);
    CHECK_EQ(w_today_must_done(), 1);
    CHECK_EQ(w_today_done(), 1);
    CHECK_EQ(w_today_total(), 9);
    CHECK(!w_today_musts_done());
    CHECK_EQ(w_state()->done[0].id, 101);
    CHECK_EQ(w_state()->done[0].t, (uint32_t)w_clock_utc());
    CHECK_EQ(w_state()->done[0].by_timer, 0);
    /* "done" then "pn", in that order. */
    CHECK_EQ(w_log_count(), 2);
    CHECK(w_log_get(0, &e) && ev_is(&e, "done") && e.a == 101 && e.b == 0 && e.c == 0);
    CHECK_EQ(e.t, (uint32_t)w_clock_utc());
    CHECK(w_log_get(1, &e) && ev_is(&e, "pn") && e.a == 1 && e.b == 1 && e.c == 1);

    CHECK(!w_today_tick(101));  /* already done */
    CHECK(!w_today_tick(105));  /* a Timer item */
    CHECK(!w_today_tick(110));  /* Track only */
    CHECK(!w_today_tick(4242)); /* unknown */
    CHECK_EQ(w_peanuts(), 1);
    CHECK_EQ(w_log_count(), 2);

    CHECK(w_today_tick(108)); /* a Practice tick earns one too */
    CHECK_EQ(w_peanuts(), 2);
    CHECK_EQ(w_today_done(), 2);
    CHECK_EQ(w_today_must_done(), 1);

    /* Untick. */
    CHECK(!w_today_untick(102)); /* not done */
    CHECK(!w_today_untick(4242));
    CHECK(w_today_untick(101));
    CHECK(!w_today_is_done(101));
    CHECK_EQ(w_peanuts(), 1);
    CHECK_EQ(w_today_peanuts_earned(), 1);
    CHECK_EQ(w_state()->n_done, 1);
    CHECK_EQ(w_state()->done[0].id, 108);
    CHECK(ev_nth("undo", -1, &e) && e.a == 101);
    CHECK(ev_nth("pn", -1, &e) && e.a == -1 && e.b == 1 && e.c == 4);
    CHECK(!w_today_untick(101));
    CHECK(w_today_tick(101)); /* and it can be done again */
    CHECK_EQ(w_peanuts(), 2);

    /* No peanut left to give back: the tick stays. */
    int tr;
    CHECK(w_jay_feed(&tr));
    CHECK(w_jay_feed(&tr));
    CHECK_EQ(w_peanuts(), 0);
    CHECK(!w_today_untick(101));
    CHECK(w_today_is_done(101));

    /* A timer's finish cannot be unticked. */
    CHECK(w_timer_start(105));
    w_clock_set(w_clock_utc() + 1200, OFF);
    CHECK_EQ(w_timer_finish_if_due(), 105);
    CHECK_EQ(w_peanuts(), 1);
    CHECK(!w_today_untick(105));

    /* Not today's item. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.act[2].days = 2; /* Tuesday only */
    use_cfg(&c);
    CHECK(!w_today_tick(103));

    /* The next day yesterday's tick is out of reach. */
    at(TUE, 8, 0, 0);
    w_tick();
    CHECK(!w_today_untick(101));
    CHECK_EQ(w_peanuts(), 1);
    CHECK(w_today_tick(103));
}

static void test_chore_days(void)
{
    const w_state_t *st = w_state();
    at(MON, 16, 0, 0);
    w_tick();
    CHECK(w_today_tick(101));
    CHECK(w_today_tick(102));
    CHECK(w_today_tick(103));
    CHECK_EQ(st->chore_days, 0);
    CHECK_EQ(st->chore_day_counted, 0);
    CHECK(w_today_tick(108)); /* practice does not matter */
    CHECK_EQ(st->chore_days, 0);
    CHECK(w_today_tick(104));
    CHECK(w_today_musts_done());
    CHECK_EQ(st->chore_days, 1);
    CHECK_EQ(st->chore_day_counted, 1);

    /* An untick reopens the day and takes the count back. */
    CHECK(w_today_untick(102));
    CHECK_EQ(st->chore_days, 0);
    CHECK_EQ(st->chore_day_counted, 0);
    CHECK(w_today_tick(102));
    CHECK_EQ(st->chore_days, 1);
    CHECK_EQ(st->chore_day_counted, 1);
    /* Unticking practice changes nothing. */
    CHECK(w_today_untick(108));
    CHECK_EQ(st->chore_days, 1);

    /* The weekly day count of one activity follows ticks and unticks. */
    w_quest_row_t rows[4];
    CHECK_EQ(w_quest_rows(rows, 4), 3);
    CHECK_EQ(rows[0].have, 1);

    at(TUE, 16, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_DAY, W_DUE_DAY);
    CHECK_EQ(st->chore_days, 1);
    CHECK_EQ(st->chore_day_counted, 0);
    CHECK(w_today_tick(101) && w_today_tick(102) && w_today_tick(103) && w_today_tick(104));
    CHECK_EQ(st->chore_days, 2);
    CHECK_EQ(w_quest_rows(rows, 4), 3);
    CHECK_EQ(rows[0].have, 2);
    CHECK(w_today_untick(102));
    CHECK_EQ(w_quest_rows(rows, 4), 3);
    CHECK_EQ(rows[0].have, 1);
    CHECK_EQ(rows[2].have, 1);

    /* A day with no must-dos is not a chore day. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    for (int i = 0; i < 4; i++) {
        c.act[i].days = 31;
    }
    use_cfg(&c);
    at(SAT, 10, 0, 0);
    w_tick();
    CHECK_EQ(w_today_must_total(), 0);
    CHECK(w_today_musts_done());
    CHECK(w_today_tick(108));
    CHECK_EQ(st->chore_days, 1);
    CHECK_EQ(st->chore_day_counted, 0);
}

static void test_timer(void)
{
    const w_state_t *st = w_state();
    w_event_t e = { 0 };
    CHECK(!w_timer_start(105)); /* no clock */
    at(MON, 12, 0, 0);
    w_tick();
    CHECK_EQ(w_timer_left_s(), 0);
    CHECK_EQ(w_timer()->active, 0);
    CHECK(!w_timer_start(101));  /* a Tick item */
    CHECK(!w_timer_start(4242)); /* unknown */

    CHECK(w_timer_start(105));
    CHECK_EQ(w_timer()->active, 1);
    CHECK_EQ(w_timer()->act_id, 105);
    CHECK_EQ(w_timer()->total_s, 1200);
    CHECK_EQ(w_timer()->end_utc, (uint32_t)w_clock_utc() + 1200);
    CHECK_EQ(w_timer_left_s(), 1200);

    at(MON, 12, 5, 0);
    CHECK_EQ(w_timer_left_s(), 900);
    CHECK_EQ(w_tick() & W_DUE_TIMER, 0);
    w_timer_pause();
    CHECK_EQ(w_timer()->active, 2);
    CHECK_EQ(w_timer()->left_s, 900);
    at(MON, 12, 45, 0); /* paused: the time left stays */
    CHECK_EQ(w_timer_left_s(), 900);
    CHECK_EQ(w_tick() & W_DUE_TIMER, 0);
    CHECK_EQ(w_timer_finish_if_due(), 0);
    w_timer_pause(); /* twice is once */
    CHECK_EQ(w_timer()->left_s, 900);
    w_timer_resume();
    CHECK_EQ(w_timer()->active, 1);
    CHECK_EQ(w_timer_left_s(), 900);
    CHECK_EQ(w_timer()->end_utc, (uint32_t)w_clock_utc() + 900);
    w_timer_resume(); /* no effect while running */
    CHECK_EQ(w_timer_left_s(), 900);

    at(MON, 12, 59, 59);
    CHECK_EQ(w_timer_left_s(), 1);
    CHECK_EQ(w_timer_finish_if_due(), 0);
    CHECK(!w_today_is_done(105)); /* it counts only when it finishes */
    CHECK_EQ(w_peanuts(), 0);
    drop_log();
    at(MON, 13, 0, 0);
    const unsigned due = w_tick();
    CHECK_EQ(due & W_DUE_TIMER, W_DUE_TIMER);
    CHECK_EQ(w_timer()->active, 0);
    CHECK_EQ(w_timer_left_s(), 0);
    CHECK(w_today_is_done(105));
    CHECK_EQ(w_peanuts(), 1);
    CHECK_EQ(st->done[0].by_timer, 1);
    CHECK(ev_nth("done", 0, &e) && e.a == 105 && e.b == 20 && e.c == 1);
    CHECK(ev_nth("pn", 0, &e) && e.a == 1 && e.b == 1 && e.c == 1);
    CHECK_EQ(w_tick() & W_DUE_TIMER, 0); /* once */
    CHECK(!w_timer_start(105));          /* done for today */

    /* One at a time: a new one replaces the running one. */
    CHECK(w_timer_start(106));
    CHECK(w_timer_start(107));
    CHECK_EQ(w_timer()->act_id, 107);
    CHECK_EQ(w_timer()->total_s, 900);
    w_timer_cancel();
    CHECK_EQ(w_timer()->active, 0);
    CHECK_EQ(w_timer_left_s(), 0);
    at(MON, 14, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_TIMER, 0);
    CHECK(!w_today_is_done(107));
    CHECK(!w_today_is_done(106));

    /* The end is absolute: it is still right after a long sleep, and a save
     * and load in between. */
    CHECK(w_timer_start(106));
    static uint8_t blob[W_STATE_BLOB_SIZE];
    CHECK_EQ(w_state_save(blob, sizeof blob), sizeof blob);
    w_state_reset();
    CHECK_EQ(w_timer()->active, 0);
    CHECK(w_state_load(blob, sizeof blob));
    CHECK_EQ(w_timer()->active, 1);
    at(MON, 15, 30, 0);
    CHECK_EQ(w_timer_left_s(), 0);
    CHECK_EQ(w_tick() & W_DUE_TIMER, W_DUE_TIMER);
    CHECK(w_today_is_done(106));
    CHECK_EQ(w_peanuts(), 2);

    /* Track only: minutes read, no peanut, not in the Today counts. */
    drop_log();
    const int done_before = w_today_done();
    CHECK(w_timer_start(110));
    CHECK_EQ(w_timer()->total_s, 1800);
    at(MON, 16, 0, 0);
    CHECK_EQ(w_timer_finish_if_due(), 110); /* the platform may call it itself */
    CHECK_EQ(st->read_min, 30);
    CHECK_EQ(w_peanuts(), 2);
    CHECK_EQ(st->n_done, 2);
    CHECK_EQ(w_today_done(), done_before);
    CHECK(!w_today_is_done(110));
    CHECK_EQ(ev_count("done"), 0);
    CHECK_EQ(ev_count("pn"), 0);
    CHECK(ev_nth("read", 0, &e) && e.a == 110 && e.b == 30);
    CHECK_EQ(w_tick() & W_DUE_TIMER, 0); /* already finished */
    /* Reading again adds up. */
    CHECK(w_timer_start(110));
    at(MON, 16, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_TIMER, W_DUE_TIMER);
    CHECK_EQ(st->read_min, 60);
    CHECK_EQ(ev_count("read"), 2);

    /* Pausing at the very end leaves it to finish. */
    CHECK(w_timer_start(107));
    at(MON, 16, 45, 0);
    w_timer_pause();
    CHECK_EQ(w_timer()->active, 1);
    CHECK_EQ(w_timer_finish_if_due(), 107);
    CHECK(w_today_is_done(107));
}

/* ---- the game ------------------------------------------------------------ */

static void all_musts(void)
{
    CHECK(w_today_tick(101) && w_today_tick(102) && w_today_tick(103) && w_today_tick(104));
}

static void test_tickets(void)
{
    w_state_t *st = w_state();
    w_event_t e = { 0 };
    at(MON, 16, 0, 0);
    w_tick();
    st->peanuts = 50;

    /* Unknown comes before anything else. */
    CHECK_EQ(w_ticket_check(999), W_TKT_UNKNOWN);
    CHECK_EQ(w_ticket_buy(999), W_TKT_UNKNOWN);
    /* Locked until today's must-dos are done, whatever else is wrong. */
    CHECK_EQ(w_ticket_check(201), W_TKT_LOCKED);
    CHECK_EQ(w_ticket_check(202), W_TKT_LOCKED);
    CHECK_EQ(w_ticket_buy(201), W_TKT_LOCKED);
    CHECK_EQ(st->peanuts, 50);
    CHECK_EQ(ev_count("tkt"), 0);
    CHECK(w_today_tick(101) && w_today_tick(102) && w_today_tick(103));
    CHECK_EQ(w_ticket_check(201), W_TKT_LOCKED); /* one still open */
    CHECK(w_today_tick(104));
    CHECK_EQ(w_ticket_check(201), W_TKT_OK);

    /* Weekend-only on a Monday, even with too few peanuts. */
    CHECK_EQ(w_ticket_check(202), W_TKT_WEEKEND);
    st->peanuts = 0;
    CHECK_EQ(w_ticket_check(202), W_TKT_WEEKEND);
    /* Not enough peanuts. */
    st->peanuts = 4;
    CHECK_EQ(w_ticket_check(201), W_TKT_PEANUTS);
    CHECK_EQ(w_ticket_buy(201), W_TKT_PEANUTS);
    CHECK_EQ(st->peanuts, 4);
    CHECK_EQ(st->n_tkt, 0);
    CHECK(!w_log_urgent());

    /* Buying: "pn" with reason 3, then the urgent "tkt". */
    st->peanuts = 20;
    drop_log();
    w_state_clear_dirty();
    CHECK_EQ(w_ticket_buy(201), W_TKT_OK);
    CHECK_EQ(st->peanuts, 15);
    CHECK(w_state_dirty());
    CHECK(w_log_urgent());
    CHECK_EQ(w_log_count(), 2);
    CHECK(w_log_get(0, &e) && ev_is(&e, "pn") && e.a == -5 && e.b == 15 && e.c == 3);
    CHECK(w_log_get(1, &e) && ev_is(&e, "tkt") && e.a == 201 && e.b == 5);
    CHECK_EQ(st->snake_bonus_s, 0);
    CHECK_EQ(st->n_tkt, 1);
    CHECK_EQ(st->tkt[0].id, 201);
    CHECK_EQ(st->tkt[0].count, 1);

    /* A Snake ticket adds its minutes to today's allowance. */
    CHECK_EQ(w_snake_left_s(), 600);
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);
    CHECK_EQ(st->peanuts, 12);
    CHECK_EQ(st->snake_bonus_s, 600);
    CHECK_EQ(w_snake_left_s(), 1200);
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);
    CHECK_EQ(w_snake_left_s(), 1800);

    /* Max per week, checked before peanuts. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.rew[0].max_week = 2;
    c.rew[1].max_week = 1;
    use_cfg(&c);
    st->peanuts = 30;
    CHECK_EQ(w_ticket_check(201), W_TKT_OK); /* one bought so far */
    CHECK_EQ(w_ticket_buy(201), W_TKT_OK);
    CHECK_EQ(w_ticket_check(201), W_TKT_MAX);
    CHECK_EQ(w_ticket_buy(201), W_TKT_MAX);
    CHECK_EQ(st->peanuts, 25);
    st->peanuts = 0;
    CHECK_EQ(w_ticket_check(201), W_TKT_MAX);
    CHECK_EQ(w_ticket_check(203), W_TKT_PEANUTS);

    /* The count lasts the week: still at its most on Saturday. */
    at(SAT, 10, 0, 0);
    w_tick();
    st->peanuts = 30;
    CHECK_EQ(w_ticket_check(201), W_TKT_LOCKED); /* a new day's must-dos */
    all_musts();
    CHECK_EQ(w_ticket_check(201), W_TKT_MAX);
    /* The weekend ticket is fine on Saturday and Sunday, once a week. */
    CHECK_EQ(w_ticket_check(202), W_TKT_OK);
    CHECK_EQ(w_ticket_buy(202), W_TKT_OK);
    CHECK_EQ(st->peanuts, 30); /* 30, four earned by the must-dos, four spent */
    CHECK_EQ(w_ticket_check(202), W_TKT_MAX);
    at(SUN, 10, 0, 0);
    w_tick();
    all_musts();
    CHECK_EQ(w_ticket_check(202), W_TKT_MAX);
    CHECK_EQ(w_snake_left_s(), 600); /* yesterday's bonus is gone */

    /* A new week: the counts start over; Monday refuses the weekend ticket. */
    at(NEXT_MON, 16, 0, 0);
    w_tick();
    all_musts();
    CHECK_EQ(st->n_tkt, 0);
    CHECK_EQ(w_ticket_check(201), W_TKT_OK);
    CHECK_EQ(w_ticket_check(202), W_TKT_WEEKEND);

    /* No must-dos today: not locked. */
    for (int i = 0; i < 4; i++) {
        c.act[i].days = 2; /* Tuesday only */
    }
    use_cfg(&c);
    CHECK_EQ(w_today_must_total(), 0);
    CHECK_EQ(w_ticket_check(203), W_TKT_OK);
}

static void test_feed_jay(void)
{
    w_state_t *st = w_state();
    w_event_t e = { 0 };
    int tr = 7;
    at(MON, 16, 0, 0);
    w_tick();
    CHECK(!w_jay_feed(&tr)); /* no peanuts */
    CHECK_EQ(tr, -1);
    CHECK_EQ(w_log_count(), 0);
    CHECK_EQ(w_nest_count(), 0);
    CHECK(!w_nest_has(0));
    CHECK(!w_nest_has(-1));
    CHECK(!w_nest_has(12));

    static const uint32_t seeds[] = { 1, 12345, 0xC0FFEEu, 987654321u };
    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; s++) {
        fresh();
        at(MON, 16, 0, 0);
        w_tick();
        w_rand_seed(seeds[s]);
        st->peanuts = 3000;
        int dry = 0, treasures = 0, albums = 0, in_album = 0, worst_dry = 0;
        int bad_repeat = 0, bad_dry = 0, bad_log = 0, bad_album = 0;
        for (int i = 0; i < 3000; i++) {
            const int before_albums = st->albums;
            drop_log();
            CHECK(w_jay_feed(&tr));
            if (!(w_log_get(0, &e) && ev_is(&e, "pn") && e.a == -1 && e.b == 2999 - i && e.c == 2)) {
                bad_log++;
            }
            if (tr < 0) {
                dry++;
                bad_log += w_log_count() != 1;
                if (dry > 3) {
                    bad_dry++;
                }
                if (dry > worst_dry) {
                    worst_dry = dry;
                }
                continue;
            }
            dry = 0;
            treasures++;
            if (tr > 11) {
                bad_repeat++;
            }
            if (!(w_log_get(1, &e) && ev_is(&e, "tre") && e.a == before_albums + 1 && e.b == tr)) {
                bad_log++;
            }
            in_album++;
            if (in_album == W_TREASURES) {
                /* The 12th completes the album and a new one starts. */
                albums++;
                in_album = 0;
                bad_album += st->albums != albums || w_nest_count() != 0;
            } else {
                /* It is in the nest now, and the nest grew by one: so it was
                 * not there before. */
                bad_repeat += !w_nest_has(tr) || w_nest_count() != in_album;
                bad_album += st->albums != albums;
            }
        }
        CHECK_EQ(bad_repeat, 0);
        CHECK_EQ(bad_dry, 0);
        CHECK_EQ(bad_log, 0);
        CHECK_EQ(bad_album, 0);
        CHECK_EQ(worst_dry, 3); /* the guarantee was needed at least once */
        CHECK_EQ(st->peanuts, 0);
        CHECK(albums >= 50);
        /* One in three by luck plus the guarantee: about 41.5% of feeds. */
        CHECK(treasures > 3000 * 37 / 100 && treasures < 3000 * 46 / 100);
        CHECK(!w_jay_feed(&tr));
    }

    /* A NULL out pointer is fine. */
    st->peanuts = 1;
    CHECK(w_jay_feed(NULL));
}

static void test_quest(void)
{
    w_state_t *st = w_state();
    w_quest_row_t rows[4];
    w_event_t e = { 0 };
    static const uint32_t days[] = { MON, TUE, WED, THU, FRI, SAT };

    at(MON, 16, 0, 0);
    w_tick();
    CHECK_EQ(w_quest_rows(rows, 4), 3);
    CHECK_STR(rows[0].name, "Read a few pages");
    CHECK_EQ(rows[0].want, 3);
    CHECK_EQ(rows[0].have, 0);
    CHECK_EQ(rows[0].colour, 0);
    CHECK_STR(rows[1].name, "Piano");
    CHECK_EQ(rows[1].want, 5);
    CHECK_EQ(rows[1].colour, 1);
    CHECK_STR(rows[2].name, "All must-dos done");
    CHECK_EQ(rows[2].want, 6); /* 7 minus 1 rest day */
    CHECK_EQ(rows[2].have, 0);
    CHECK_EQ(rows[2].colour, 3);
    CHECK_EQ(w_quest_rows(rows, 2), 2);
    CHECK(!w_quest_complete());
    CHECK_EQ(w_quest_hatch(), -1);
    CHECK_EQ(w_quest_days_left(), 7);
    CHECK_EQ(w_quest_rest_left(), 1);

    for (int d = 0; d < 6; d++) {
        at(days[d], 16, 0, 0);
        w_tick();
        CHECK(!w_quest_complete());
        CHECK_EQ(w_quest_hatch(), -1);
        CHECK_EQ(w_quest_days_left(), 7 - d);
        CHECK_EQ(w_quest_rest_left(), 1); /* no day missed so far */
        all_musts();
        if (d < 5) { /* piano Monday to Friday */
            CHECK(w_timer_start(105));
            at(days[d], 16, 20, 0);
            CHECK_EQ(w_tick() & W_DUE_TIMER, W_DUE_TIMER);
        }
        CHECK_EQ(w_quest_rows(rows, 4), 3);
        CHECK_EQ(rows[0].have, d + 1 > 3 ? 3 : d + 1); /* capped at the target */
        CHECK_EQ(rows[1].have, d + 1 > 5 ? 5 : d + 1);
        CHECK_EQ(rows[2].have, d + 1);
        CHECK_EQ(w_quest_rest_left(), 1);
    }
    /* Saturday evening: six chore days, piano five times, reading six. */
    CHECK(w_quest_complete());
    drop_log();
    CHECK_EQ(w_quest_hatch(), W_UNLOCK_HAT_PARTY);
    CHECK(w_unlocked(W_UNLOCK_HAT_PARTY));
    CHECK(!w_unlocked(W_UNLOCK_SNAKE_PINK));
    CHECK_EQ(st->egg_hatched, 1);
    CHECK(ev_nth("egg", 0, &e) && e.a == 202651 && e.b == W_UNLOCK_HAT_PARTY);
    CHECK_EQ(w_quest_hatch(), -1); /* one egg a week */
    CHECK_EQ(ev_count("egg"), 1);
    at(SUN, 10, 0, 0);
    w_tick();
    CHECK_EQ(w_quest_days_left(), 1);
    CHECK_EQ(w_quest_hatch(), -1);

    /* The new week starts from nothing. */
    at(NEXT_MON, 10, 0, 0);
    w_tick();
    CHECK_EQ(st->egg_hatched, 0);
    CHECK(!w_quest_complete());
    CHECK_EQ(w_quest_rows(rows, 4), 3);
    CHECK_EQ(rows[0].have, 0);
    CHECK_EQ(rows[2].have, 0);
    CHECK(w_unlocked(W_UNLOCK_HAT_PARTY)); /* unlocks are for good */

    /* Hatch order over the following weeks: each unlock in turn, then the
     * last one again. */
    for (int week = 1; week < W_UNLOCK_COUNT + 3; week++) {
        st->egg_hatched = 0;
        st->n_wk = 2;
        st->wk[0].id = 102;
        st->wk[0].count = 3;
        st->wk[1].id = 105;
        st->wk[1].count = 5;
        st->chore_days = 6;
        CHECK(w_quest_complete());
        const int got = w_quest_hatch();
        CHECK_EQ(got, week < W_UNLOCK_COUNT ? week : W_UNLOCK_COUNT - 1);
        CHECK(w_unlocked(got));
        CHECK_EQ(st->egg_hatched, 1);
    }
    for (int u = 0; u < W_UNLOCK_COUNT; u++) {
        CHECK(w_unlocked(u));
        CHECK(strlen(w_unlock_name(u)) > 0);
    }
    CHECK_STR(w_unlock_name(W_UNLOCK_HAT_PARTY), "Party hat");
    CHECK_STR(w_unlock_name(W_UNLOCK_SNAKE_PINK), "Pink snake");
    CHECK_STR(w_unlock_name(-1), "");
    CHECK_STR(w_unlock_name(W_UNLOCK_COUNT), "");
    CHECK(!w_unlocked(-1));
    CHECK(!w_unlocked(W_UNLOCK_COUNT));

    /* Rest days: each past day that was not a chore day uses one up. */
    fresh();
    at(WED, 10, 0, 0);
    w_tick();
    CHECK_EQ(w_quest_rest_left(), 0); /* Monday and Tuesday both missed, one allowed */
    st->chore_days = 2;
    CHECK_EQ(w_quest_rest_left(), 1);
    st->chore_days = 1;
    CHECK_EQ(w_quest_rest_left(), 0);
    st->chore_days = 3;
    st->chore_day_counted = 1; /* today's does not excuse a past day */
    CHECK_EQ(w_quest_rest_left(), 1);
    st->chore_days = 2;
    CHECK_EQ(w_quest_rest_left(), 0);

    /* No weekly targets and no must-dos: no rows, never complete. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    for (int i = 0; i < c.n_act; i++) {
        c.act[i].weekly = 0;
        c.act[i].group = W_GRP_PRACTICE;
    }
    use_cfg(&c);
    CHECK_EQ(w_quest_rows(rows, 4), 0);
    CHECK(!w_quest_complete());
    /* More than three targets: the first three, then chore days. */
    w_cfg_defaults(&c);
    for (int i = 4; i < 9; i++) {
        c.act[i].weekly = 2;
    }
    c.set.rest_days = 2;
    use_cfg(&c);
    CHECK_EQ(w_quest_rows(rows, 4), 4);
    CHECK_STR(rows[0].name, "Read a few pages");
    CHECK_STR(rows[1].name, "Piano");
    CHECK_STR(rows[2].name, "Drawing");
    CHECK_EQ(rows[2].colour, 2);
    CHECK_STR(rows[3].name, "All must-dos done");
    CHECK_EQ(rows[3].want, 5);
}

/* ---- reminders ----------------------------------------------------------- */

static void test_reminder_first_and_second(void)
{
    const w_reminder_t *r;
    w_event_t e = { 0 };
    at(MON, 12, 0, 0);
    CHECK_EQ(w_tick(), 0); /* the 6:30 alarm is long past: no card for it */
    CHECK(w_remind_current() == NULL);
    at(MON, 16, 59, 59);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);

    at(MON, 17, 0, 0);
    drop_log();
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL);
    if (!r) {
        return;
    }
    CHECK_EQ(r->act_id, 105);
    CHECK_EQ(r->slot, 4);
    CHECK_STR(r->title, "Time for piano");
    CHECK_STR(r->detail, "5:00 PM, 20 minutes");
    CHECK(r->is_timer);
    CHECK(r->earns_peanut);
    CHECK(r->sound);
    CHECK(!r->second);
    CHECK(ev_nth("rem", 0, &e) && e.a == 105 && e.b == 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0); /* reported once; the card stays */
    CHECK(w_remind_current() == r);

    /* "In 10 minutes": one more buzz exactly 10 minutes after the first. */
    at(MON, 17, 0, 40);
    w_remind_answer(2);
    CHECK(w_remind_current() == NULL);
    CHECK(ev_nth("rem", -1, &e) && e.a == 105 && e.b == 2);
    at(MON, 17, 5, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(MON, 17, 9, 59);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL && r->second && r->act_id == 105);
    CHECK(r != NULL && strcmp(r->detail, "5:00 PM, 20 minutes") == 0);
    w_remind_answer(2); /* after the second there is no third */
    CHECK(w_remind_current() == NULL);
    for (int m = 11; m < 60; m += 7) {
        at(MON, 17, m, 0);
        CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    }
    CHECK_EQ(ev_count("rem"), 4); /* shown, In 10, shown, In 10 */
    CHECK_EQ(w_state()->rem_stage[4], 2);
    CHECK(!w_timer()->active);

    /* The same when the first card times out unanswered (3). */
    fresh();
    at(MON, 16, 0, 0);
    w_tick();
    at(MON, 17, 0, 5);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    w_remind_answer(3);
    CHECK(ev_nth("rem", -1, &e) && e.a == 105 && e.b == 3);
    at(MON, 17, 9, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->second);
    w_remind_answer(3);
    at(MON, 17, 20, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(MON, 17, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);

    /* Answering with nothing on show does nothing. */
    drop_log();
    w_remind_answer(1);
    CHECK_EQ(w_log_count(), 0);
}

static void test_reminder_start(void)
{
    w_event_t e = { 0 };
    at(MON, 16, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    at(MON, 17, 0, 20);
    w_remind_answer(1);
    CHECK(ev_nth("rem", -1, &e) && e.a == 105 && e.b == 1);
    /* Start opens the timer for a Timer item and finishes the reminder. */
    CHECK_EQ(w_timer()->active, 1);
    CHECK_EQ(w_timer()->act_id, 105);
    CHECK_EQ(w_timer_left_s(), 1200);
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(MON, 17, 20, 20);
    const unsigned due = w_tick();
    CHECK_EQ(due & W_DUE_TIMER, W_DUE_TIMER);
    CHECK_EQ(due & W_DUE_REMINDER, 0);
    CHECK(w_today_is_done(105));

    /* Start on the second buzz works too. */
    fresh();
    at(MON, 16, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    w_tick();
    w_remind_answer(2);
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    w_remind_answer(1);
    CHECK_EQ(w_timer()->active, 1);

    /* A Tick item: "5:00 PM" alone, and Start starts no timer. An item that
     * is already done gets no reminder at all. */
    fresh();
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.act[0].remind_at = 15 * 60 + 45; /* Homework */
    c.act[7].remind_at = 15 * 60 + 50; /* Laundry */
    c.act[9].remind_at = 15 * 60 + 55; /* Reading, Track only */
    use_cfg(&c);
    at(MON, 15, 40, 0);
    w_tick();
    CHECK(w_today_tick(108));
    at(MON, 15, 45, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    const w_reminder_t *r = w_remind_current();
    CHECK(r != NULL);
    if (r) {
        CHECK_STR(r->title, "Time for homework");
        CHECK_STR(r->detail, "3:45 PM");
        CHECK(!r->is_timer);
        CHECK(r->earns_peanut);
        CHECK_EQ(r->act_id, 101);
        CHECK_EQ(r->slot, 0);
    }
    w_remind_answer(1);
    CHECK_EQ(w_timer()->active, 0);
    CHECK(!w_today_is_done(101)); /* Start does not tick it for her */
    at(MON, 15, 50, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0); /* Laundry is done already */
    at(MON, 15, 55, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL);
    if (r) {
        CHECK_STR(r->title, "Time for reading");
        CHECK_STR(r->detail, "3:55 PM, 30 minutes");
        CHECK(!r->earns_peanut); /* Track only */
        CHECK(r->is_timer);
    }
    w_remind_answer(3);
    /* Doing it before the second buzz cancels that buzz. */
    at(MON, 16, 0, 0);
    CHECK(w_timer_start(110));
    at(MON, 16, 5, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER); /* Track only is never "done": it buzzes */
    w_remind_answer(3);

    /* Names keep their capitals when the first is not the only one. */
    fresh();
    w_cfg_defaults(&c);
    snprintf(c.act[4].name, sizeof c.act[4].name, "TV time");
    c.act[4].minutes = 1;
    snprintf(c.act[5].name, sizeof c.act[5].name, "Read with Mom");
    c.act[5].remind_at = 17 * 60;
    snprintf(c.act[6].name, sizeof c.act[6].name, "20 jumps");
    c.act[6].remind_at = 17 * 60;
    use_cfg(&c);
    at(MON, 16, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL && strcmp(r->title, "Time for TV time") == 0);
    CHECK(r != NULL && strcmp(r->detail, "5:00 PM, 1 minute") == 0);
    w_remind_answer(1);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL && strcmp(r->title, "Time for Read with Mom") == 0);
    w_remind_answer(3);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL && strcmp(r->title, "Time for 20 jumps") == 0);
    w_remind_answer(3);
}

static void test_reminder_late_wake(void)
{
    /* Noticed 20 minutes late: it still fires, and the second buzz is 10
     * minutes after that. */
    at(MON, 12, 0, 0);
    w_tick();
    at(MON, 17, 20, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && !w_remind_current()->second);
    w_remind_answer(2);
    at(MON, 17, 29, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(MON, 17, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->second);
    w_remind_answer(3);

    /* Exactly 30 minutes late is the last moment. */
    fresh();
    at(MON, 12, 0, 0);
    w_tick();
    at(MON, 17, 30, 59);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    w_remind_answer(1);

    /* Later than that it is finished without a card or a log line. */
    fresh();
    at(MON, 12, 0, 0);
    w_tick();
    drop_log();
    at(MON, 17, 31, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    CHECK(w_remind_current() == NULL);
    CHECK_EQ(w_state()->rem_stage[4], 2);
    CHECK_EQ(ev_count("rem"), 0);
    at(MON, 17, 45, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);

    /* The second buzz too: armed for 17:10, noticed at 17:50, dropped. */
    fresh();
    at(MON, 12, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    w_tick();
    w_remind_answer(2);
    at(MON, 17, 50, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    CHECK_EQ(w_state()->rem_stage[4], 2);

    /* A card nobody answered is treated as timed out after two minutes, so
     * the second buzz still comes. */
    fresh();
    at(MON, 12, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    at(MON, 17, 1, 0);
    CHECK_EQ(w_tick(), 0);
    CHECK(w_remind_current() != NULL);
    at(MON, 17, 2, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    CHECK(w_remind_current() == NULL);
    w_event_t e = { 0 };
    CHECK(ev_nth("rem", -1, &e) && e.a == 105 && e.b == 3);
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->second);
}

static void test_reminder_quiet_and_alarms(void)
{
    const w_reminder_t *r;
    w_event_t e = { 0 };
    /* The parent's quiet toggle: vibration only. */
    at(MON, 16, 0, 0);
    w_tick();
    w_state()->quiet_toggle = 1;
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL && !r->sound);
    w_remind_answer(1);

    /* Quiet hours from the Sheet: a reminder inside school hours. */
    fresh();
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.act[4].remind_at = 10 * 60;
    use_cfg(&c);
    at(MON, 9, 0, 0);
    w_tick();
    at(MON, 10, 0, 0);
    CHECK(w_quiet_now());
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && !w_remind_current()->sound);
    w_remind_answer(3);
    /* The same reminder on Saturday sounds. */
    at(SAT, 9, 0, 0);
    w_tick();
    at(SAT, 10, 0, 0);
    CHECK(!w_quiet_now());
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->sound);
    w_remind_answer(1);

    /* The wake-up alarm sounds even in quiet mode: with the toggle on ... */
    fresh();
    w_state()->quiet_toggle = 1;
    at(TUE, 6, 0, 0);
    w_tick();
    at(TUE, 6, 30, 0);
    drop_log();
    CHECK(w_quiet_now());
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL);
    if (r) {
        CHECK_EQ(r->act_id, -1);
        CHECK_EQ(r->slot, W_MAX_ACT);
        CHECK_STR(r->title, "Good morning");
        CHECK_STR(r->detail, "6:30 AM");
        CHECK(r->sound);
        CHECK(!r->is_timer);
        CHECK(!r->earns_peanut);
        CHECK(!r->second);
    }
    CHECK(ev_nth("rem", 0, &e) && e.a == -1 && e.b == 0);
    w_remind_answer(2); /* a snooze: once more 10 minutes later, still with sound */
    CHECK(ev_nth("rem", -1, &e) && e.a == -1 && e.b == 2);
    at(TUE, 6, 40, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL && r->second && r->sound && r->act_id == -1);
    w_remind_answer(1);
    CHECK_EQ(w_timer()->active, 0);

    /* ... and inside the Sheet's bedtime quiet hours. */
    fresh();
    w_cfg_defaults(&c);
    c.set.wake = 6 * 60;
    use_cfg(&c);
    at(TUE, 5, 0, 0);
    w_tick();
    at(TUE, 6, 0, 0);
    CHECK(w_quiet_now());
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->sound);
    w_remind_answer(1);

    /* Bedtime: quiet hours start with it, so it only vibrates. */
    at(TUE, 19, 59, 0);
    w_tick();
    at(TUE, 20, 0, 0);
    drop_log();
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    r = w_remind_current();
    CHECK(r != NULL);
    if (r) {
        CHECK_EQ(r->act_id, -2);
        CHECK_EQ(r->slot, W_MAX_ACT + 1);
        CHECK_STR(r->title, "Time for bed");
        CHECK_STR(r->detail, "8:00 PM");
        CHECK(!r->sound);
    }
    CHECK(ev_nth("rem", 0, &e) && e.a == -2 && e.b == 0);
    w_remind_answer(3);
    CHECK(ev_nth("rem", -1, &e) && e.a == -2 && e.b == 3);
    /* With no quiet hours it sounds. */
    fresh();
    w_cfg_defaults(&c);
    c.set.qb_start = -1;
    c.set.qb_end = -1;
    use_cfg(&c);
    at(TUE, 19, 59, 0);
    w_tick();
    at(TUE, 20, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->sound);
    w_remind_answer(1);

    /* Alarms switched off in the Sheet never fire. */
    fresh();
    w_cfg_defaults(&c);
    c.set.wake = -1;
    c.set.bed = -1;
    use_cfg(&c);
    at(TUE, 6, 0, 0);
    w_tick();
    at(TUE, 6, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(TUE, 20, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
}

static void test_reminder_two_together(void)
{
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.act[5].remind_at = 17 * 60; /* Drawing, with Piano */
    use_cfg(&c);
    at(MON, 16, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 105);
    /* One card at a time: the second waits for the first's answer. */
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 105);
    CHECK_EQ(w_next_wake_s(), 1);
    w_remind_answer(2);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 106);
    CHECK(w_remind_current() != NULL && strcmp(w_remind_current()->title, "Time for drawing") == 0);
    w_remind_answer(2);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    CHECK(w_remind_current() == NULL);
    /* And both second buzzes, one after the other. */
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 105 &&
          w_remind_current()->second);
    w_remind_answer(1);
    CHECK_EQ(w_timer()->act_id, 105);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 106 &&
          w_remind_current()->second);
    w_remind_answer(3);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    CHECK_EQ(ev_count("rem"), 8);
}

static void test_reminder_next_up(void)
{
    char name[W_NAME_LEN];
    int minute = -1;
    CHECK(!w_remind_next(name, sizeof name, &minute)); /* no clock */
    at(MON, 5, 0, 0);
    w_tick();
    CHECK(w_remind_next(name, sizeof name, &minute));
    CHECK_STR(name, "Wake up");
    CHECK_EQ(minute, 390);
    at(MON, 12, 0, 0);
    w_tick();
    CHECK(w_remind_next(name, sizeof name, &minute));
    CHECK_STR(name, "Piano");
    CHECK_EQ(minute, 1020);
    /* Done already: the next one is bedtime. */
    CHECK(w_timer_start(105));
    at(MON, 12, 20, 0);
    w_tick();
    CHECK(w_remind_next(name, sizeof name, &minute));
    CHECK_STR(name, "Bedtime");
    CHECK_EQ(minute, 1200);
    at(MON, 20, 0, 0);
    w_tick();
    w_remind_answer(1);
    CHECK(!w_remind_next(name, sizeof name, &minute)); /* nothing more today */
    /* A reminder not listed for today is not next. */
    fresh();
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.act[4].days = 2;
    use_cfg(&c);
    at(MON, 12, 0, 0);
    w_tick();
    CHECK(w_remind_next(name, sizeof name, &minute));
    CHECK_STR(name, "Bedtime");
}

/* ---- deadline ------------------------------------------------------------ */

static void test_deadline(void)
{
    w_event_t e = { 0 };
    at(MON, 12, 0, 0);
    w_tick();
    CHECK(w_today_tick(102));
    at(MON, 18, 29, 59);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    CHECK_EQ(w_state()->deadline_done, 0);
    drop_log();
    w_state_clear_dirty();
    at(MON, 18, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, W_DUE_DEADLINE);
    CHECK_EQ(w_state()->deadline_done, 1);
    CHECK(w_state_dirty());
    CHECK(w_log_urgent());
    CHECK_EQ(ev_count("dl"), 1);
    CHECK(ev_nth("dl", 0, &e));
    CHECK_EQ(e.a, 3);
    CHECK_EQ(e.n_list, 3);
    CHECK_EQ(e.list[0], 101);
    CHECK_EQ(e.list[1], 103);
    CHECK_EQ(e.list[2], 104);
    /* Once a day. */
    for (int m = 31; m < 60; m += 9) {
        at(MON, 18, m, 0);
        CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    }
    at(MON, 23, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    CHECK_EQ(ev_count("dl"), 1);

    /* The next day, everything done in time: checked, nothing sent. */
    at(TUE, 12, 0, 0);
    w_tick();
    CHECK_EQ(w_state()->deadline_done, 0);
    all_musts();
    drop_log();
    at(TUE, 18, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    CHECK_EQ(w_state()->deadline_done, 1);
    CHECK_EQ(ev_count("dl"), 0);
    CHECK(!w_log_urgent());

    /* Noticed late (the watch slept through 18:30): still sent, once. */
    at(WED, 12, 0, 0);
    w_tick();
    at(WED, 21, 15, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, W_DUE_DEADLINE);
    CHECK(ev_nth("dl", 0, &e) && e.a == 4 && e.n_list == 4);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);

    /* A day with no must-dos, and a deadline that is switched off. */
    fresh();
    w_cfg_t c;
    w_cfg_defaults(&c);
    for (int i = 0; i < 4; i++) {
        c.act[i].days = 31;
    }
    use_cfg(&c);
    at(SAT, 12, 0, 0);
    w_tick();
    at(SAT, 19, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    CHECK_EQ(ev_count("dl"), 0);
    fresh();
    w_cfg_defaults(&c);
    c.set.deadline = -1;
    use_cfg(&c);
    at(MON, 12, 0, 0);
    w_tick();
    at(MON, 23, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    CHECK_EQ(ev_count("dl"), 0);

    /* A watch first switched on after the deadline raises no alarm that day. */
    fresh();
    at(MON, 19, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    CHECK_EQ(ev_count("dl"), 0);
    CHECK_EQ(w_state()->deadline_done, 1);
    at(TUE, 18, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, W_DUE_DEADLINE);

    /* More open must-dos than the list holds: the count is still right. */
    fresh();
    w_cfg_defaults(&c);
    for (int i = 4; i < 10; i++) {
        c.act[i].group = W_GRP_MUST;
        c.act[i].kind = W_KIND_TICK;
    }
    use_cfg(&c);
    at(MON, 12, 0, 0);
    w_tick();
    at(MON, 18, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, W_DUE_DEADLINE);
    CHECK(ev_nth("dl", 0, &e) && e.a == 10 && e.n_list == 8 && e.list[7] == 108);
}

/* ---- rollover ------------------------------------------------------------ */

static void test_rollover(void)
{
    w_state_t *st = w_state();
    int tr;
    CHECK_EQ(w_tick(), 0); /* no clock yet */
    at(MON, 16, 0, 0);
    CHECK_EQ(w_tick(), 0); /* the very first day is not "a new day" */
    CHECK_EQ(st->day, MON);
    CHECK_EQ(st->week, 202651);
    all_musts();
    CHECK(w_today_tick(108));
    CHECK(w_timer_start(110));
    at(MON, 16, 30, 0);
    CHECK_EQ(w_tick(), W_DUE_TIMER);
    st->peanuts = 30;
    CHECK(w_jay_feed(&tr));
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);
    w_snake_played(120);
    w_steps_report(4000);
    w_steps_minute(80);
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & (W_DUE_HOUR | W_DUE_REMINDER), W_DUE_HOUR | W_DUE_REMINDER);
    w_remind_answer(2);
    at(MON, 18, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, 0);
    const int peanuts = st->peanuts;
    const int dry = st->feeds_dry;
    const int treasures = st->treasures;

    CHECK_EQ(st->n_done, 5);
    CHECK_EQ(st->read_min, 30);
    CHECK_EQ(st->snake_s, 120);
    CHECK_EQ(st->snake_bonus_s, 600);
    CHECK_EQ(st->deadline_done, 1);
    CHECK_EQ(st->chore_day_counted, 1);
    CHECK_EQ(st->steps, 4000);
    CHECK_EQ(st->active_min, 1);
    CHECK(st->rem_stage[4] != 0);

    /* Same day, later: nothing rolls. */
    at(MON, 23, 59, 59);
    CHECK_EQ(w_tick() & W_DUE_DAY, 0);
    CHECK_EQ(st->n_done, 5);

    /* Midnight: today's parts go, the week's stay. */
    drop_log();
    at(TUE, 0, 0, 0);
    w_state_clear_dirty();
    const unsigned due = w_tick();
    CHECK_EQ(due & W_DUE_DAY, W_DUE_DAY);
    CHECK_EQ(due & W_DUE_HOUR, W_DUE_HOUR);
    CHECK(w_state_dirty());
    CHECK_EQ(st->day, TUE);
    CHECK_EQ(st->n_done, 0);
    CHECK(!w_today_is_done(101));
    CHECK_EQ(w_today_peanuts_earned(), 0);
    CHECK_EQ(st->read_min, 0);
    CHECK_EQ(st->snake_s, 0);
    CHECK_EQ(st->snake_bonus_s, 0);
    CHECK_EQ(w_snake_left_s(), 600);
    CHECK_EQ(st->deadline_done, 0);
    CHECK_EQ(st->chore_day_counted, 0);
    CHECK_EQ(st->steps, 0);
    CHECK_EQ(st->active_min, 0);
    for (int i = 0; i < W_MAX_ACT + 2; i++) {
        CHECK_EQ(st->rem_stage[i], 0);
    }
    /* Nothing the week needs was lost: the last hour's steps were logged, the
     * chore day and the weekly counts are there, peanuts and the nest too. */
    w_event_t e = { 0 };
    CHECK(ev_nth("stp", 0, &e) && e.a == 4000 && e.b == 1);
    CHECK_EQ(st->week, 202651);
    CHECK_EQ(st->chore_days, 1);
    CHECK_EQ(st->n_wk, 5);
    CHECK_EQ(st->n_tkt, 1);
    CHECK_EQ(st->tkt[0].count, 1);
    CHECK_EQ(st->peanuts, peanuts);
    CHECK_EQ(st->feeds_dry, dry);
    CHECK_EQ(st->treasures, treasures);
    CHECK_EQ(w_tick() & (W_DUE_DAY | W_DUE_HOUR), 0); /* reported once */

    /* Sunday to Monday: the week's parts go too. */
    at(SUN, 12, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_DAY, W_DUE_DAY);
    CHECK_EQ(st->week, 202651);
    CHECK_EQ(st->chore_days, 1);
    st->egg_hatched = 1;
    at(SUN, 23, 59, 59);
    w_tick();
    CHECK_EQ(st->n_wk, 5);
    at(NEXT_MON, 0, 0, 1);
    CHECK_EQ(w_tick() & W_DUE_DAY, W_DUE_DAY);
    CHECK_EQ(st->week, 202652);
    CHECK_EQ(st->n_wk, 0);
    CHECK_EQ(st->chore_days, 0);
    CHECK_EQ(st->n_tkt, 0);
    CHECK_EQ(st->egg_hatched, 0);
    CHECK_EQ(st->peanuts, peanuts);
    CHECK_EQ(st->treasures, treasures);

    /* The week follows the ISO calendar across the new year: Thursday
     * 2026-12-31 and Friday 2027-01-01 are the same week. */
    at(20261231, 12, 0, 0);
    w_tick();
    CHECK_EQ(st->week, 202653);
    all_musts();
    CHECK_EQ(st->chore_days, 1);
    at(20270101, 12, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_DAY, W_DUE_DAY);
    CHECK_EQ(st->week, 202653);
    CHECK_EQ(st->chore_days, 1);
    at(20270104, 0, 0, 0);
    w_tick();
    CHECK_EQ(st->week, 202701);
    CHECK_EQ(st->chore_days, 0);

    /* A change made just after midnight, before any tick, lands in the new
     * day. */
    fresh();
    at(MON, 23, 0, 0);
    w_tick();
    CHECK(w_today_tick(101));
    at(TUE, 0, 0, 30);
    CHECK(w_today_tick(101)); /* a new day: it can be done again */
    CHECK_EQ(st->day, TUE);
    CHECK_EQ(st->n_done, 1);
    CHECK_EQ(w_tick() & W_DUE_DAY, W_DUE_DAY); /* and the tick still reports it */

    /* A running timer carries over midnight and counts for the day it ends. */
    fresh();
    at(MON, 23, 50, 0);
    w_tick();
    CHECK(w_timer_start(105));
    at(TUE, 0, 10, 0);
    const unsigned d2 = w_tick();
    CHECK_EQ(d2 & (W_DUE_DAY | W_DUE_TIMER), W_DUE_DAY | W_DUE_TIMER);
    CHECK(w_today_is_done(105));
    CHECK_EQ(st->n_done, 1);

    /* The clock lost again: nothing happens. */
    w_clock_set(0, 0);
    CHECK_EQ(w_tick(), 0);
    CHECK_EQ(st->day, TUE);
}

/* ---- modes --------------------------------------------------------------- */

static void test_modes(void)
{
    /* No clock: no schedule. */
    CHECK(!w_quiet_now() && !w_night_now() && !w_school_now());
    CHECK(w_sync_allowed_now());

    /* School quiet hours, Monday to Friday 8:30 to 15:30. */
    at(MON, 8, 29, 59);
    CHECK(!w_school_now() && !w_quiet_now() && w_sync_allowed_now());
    at(MON, 8, 30, 0);
    CHECK(w_school_now() && w_quiet_now() && !w_sync_allowed_now());
    CHECK(!w_night_now());
    at(FRI, 15, 29, 59);
    CHECK(w_school_now());
    at(FRI, 15, 30, 0);
    CHECK(!w_school_now() && !w_quiet_now() && w_sync_allowed_now());
    at(SAT, 10, 0, 0);
    CHECK(!w_school_now() && !w_quiet_now());
    at(SUN, 10, 0, 0);
    CHECK(!w_school_now());

    /* Bedtime quiet hours and night mode wrap midnight: 20:00 to 6:30. */
    at(MON, 19, 59, 59);
    CHECK(!w_quiet_now() && !w_night_now());
    at(MON, 20, 0, 0);
    CHECK(w_quiet_now() && w_night_now() && !w_sync_allowed_now() && !w_school_now());
    at(MON, 23, 59, 59);
    CHECK(w_quiet_now() && w_night_now());
    at(TUE, 0, 0, 0);
    CHECK(w_quiet_now() && w_night_now());
    at(TUE, 3, 0, 0);
    CHECK(w_quiet_now() && w_night_now());
    at(TUE, 6, 29, 59);
    CHECK(w_quiet_now() && w_night_now());
    at(TUE, 6, 30, 0);
    CHECK(!w_quiet_now() && !w_night_now() && w_sync_allowed_now());
    at(SUN, 22, 0, 0); /* the weekend has nights too */
    CHECK(w_quiet_now() && w_night_now());

    /* The parent toggle. */
    at(SAT, 12, 0, 0);
    CHECK(!w_quiet_now());
    w_state()->quiet_toggle = 1;
    CHECK(w_quiet_now());
    CHECK(!w_night_now() && w_sync_allowed_now());
    w_state()->quiet_toggle = 0;

    /* Brightness: lowest at night, else the parent's, else the Sheet's. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.set.brightness = 2;
    use_cfg(&c);
    at(SAT, 12, 0, 0);
    CHECK_EQ(w_state()->brightness, 255);
    CHECK_EQ(w_brightness(), 2);
    w_state()->brightness = 1;
    CHECK_EQ(w_brightness(), 1);
    w_state()->brightness = 0;
    CHECK_EQ(w_brightness(), 0);
    w_state()->brightness = 2;
    at(SAT, 21, 0, 0);
    CHECK_EQ(w_brightness(), 0);
    at(SUN, 2, 0, 0);
    CHECK_EQ(w_brightness(), 0);
    at(SUN, 7, 0, 0);
    CHECK_EQ(w_brightness(), 2);
    w_state()->brightness = 255;
    c.set.brightness = 1;
    use_cfg(&c);
    CHECK_EQ(w_brightness(), 1);

    /* The night is the bedtime quiet hours, with the alarms off too. */
    c.set.wake = -1;
    c.set.bed = -1;
    use_cfg(&c);
    at(MON, 23, 0, 0);
    CHECK(w_night_now() && w_quiet_now() && !w_sync_allowed_now());
    /* And the alarms alone do not make one. */
    c.set.wake = 390;
    c.set.bed = 1200;
    c.set.qb_start = -1;
    c.set.qb_end = -1;
    use_cfg(&c);
    CHECK(!w_night_now() && !w_quiet_now() && w_sync_allowed_now());
    /* A night that does not wrap (bed after midnight) and school on Saturday. */
    c.set.qb_start = 60;
    c.set.qb_end = 420;
    c.set.qs_days = 32;
    use_cfg(&c);
    at(MON, 0, 30, 0);
    CHECK(!w_night_now() && !w_quiet_now());
    at(MON, 1, 0, 0);
    CHECK(w_night_now());
    at(MON, 7, 0, 0);
    CHECK(!w_night_now());
    at(MON, 9, 0, 0);
    CHECK(!w_school_now());
    at(SAT, 9, 0, 0);
    CHECK(w_school_now() && w_quiet_now());
    /* School hours switched off. */
    c.set.qs_start = -1;
    c.set.qs_end = -1;
    use_cfg(&c);
    CHECK(!w_school_now());

    /* Screen timeout: the Sheet's seconds, 3 to 60; 15 in a game. */
    w_cfg_defaults(&c);
    use_cfg(&c);
    CHECK_EQ(w_screen_timeout_s(false), 5);
    CHECK_EQ(w_screen_timeout_s(true), 15);
    c.set.screen_s = 1;
    use_cfg(&c);
    CHECK_EQ(w_screen_timeout_s(false), 3);
    c.set.screen_s = 200;
    use_cfg(&c);
    CHECK_EQ(w_screen_timeout_s(false), 60);
    CHECK_EQ(w_screen_timeout_s(true), 15);
    c.set.screen_s = 30;
    use_cfg(&c);
    CHECK_EQ(w_screen_timeout_s(false), 30);
}

static void test_next_wake(void)
{
    CHECK_EQ(w_next_wake_s(), 3600); /* no clock */
    at(MON, 12, 0, 0);
    w_tick();
    CHECK_EQ(w_next_wake_s(), 3600); /* the top of the next hour */
    at(MON, 12, 59, 30);
    CHECK_EQ(w_next_wake_s(), 30);
    at(MON, 12, 0, 1);
    CHECK_EQ(w_next_wake_s(), 3599);

    /* The piano reminder at 17:00 and the top of the hour agree. */
    at(MON, 16, 45, 10);
    CHECK_EQ(w_next_wake_s(), 890);

    /* A reminder off the hour comes first. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.act[4].remind_at = 16 * 60 + 50;
    use_cfg(&c);
    CHECK_EQ(w_next_wake_s(), 290);
    at(MON, 16, 50, 0);
    CHECK_EQ(w_next_wake_s(), 1); /* due now: never 0 */
    at(MON, 16, 50, 20);
    CHECK_EQ(w_next_wake_s(), 1);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK_EQ(w_next_wake_s(), 580); /* the card is on show: next is the hour */
    w_remind_answer(2);
    /* The second buzz, 10 minutes after the first. */
    at(MON, 16, 51, 0);
    CHECK_EQ(w_next_wake_s(), 540);
    at(MON, 16, 59, 59);
    CHECK_EQ(w_next_wake_s(), 1);
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    w_remind_answer(3);
    CHECK_EQ(w_next_wake_s(), 3600);
    /* A reminder for a done item or another day does not wake the watch. */
    fresh();
    c.act[4].days = 2;
    use_cfg(&c);
    at(MON, 16, 45, 0);
    w_tick();
    CHECK_EQ(w_next_wake_s(), 900);

    /* The deadline, until it has been checked. */
    fresh();
    at(MON, 18, 10, 0);
    w_tick();
    CHECK_EQ(w_next_wake_s(), 1200);
    at(MON, 18, 30, 0);
    w_tick();
    CHECK_EQ(w_next_wake_s(), 1800);

    /* The timer's end; a paused timer does not count. */
    fresh();
    at(MON, 12, 0, 0);
    w_tick();
    CHECK(w_timer_start(106));
    CHECK_EQ(w_next_wake_s(), 900);
    at(MON, 12, 14, 59);
    CHECK_EQ(w_next_wake_s(), 1);
    at(MON, 12, 15, 30); /* overdue */
    CHECK_EQ(w_next_wake_s(), 1);
    w_tick();
    CHECK(w_timer_start(107));
    w_timer_pause();
    CHECK_EQ(w_next_wake_s(), 2670);
    w_timer_resume();
    CHECK_EQ(w_next_wake_s(), 900);
    w_timer_cancel();
    CHECK(w_timer_start(110)); /* 30 minutes: past the hour, so the hour wins */
    at(MON, 12, 40, 0);
    w_timer_cancel();
    CHECK(w_timer_start(110));
    CHECK_EQ(w_next_wake_s(), 1200);

    /* Bedtime at 20:00 is on the hour; midnight ends the day. */
    fresh();
    at(MON, 19, 59, 0);
    w_tick();
    CHECK_EQ(w_next_wake_s(), 60);
    at(MON, 23, 59, 50);
    CHECK_EQ(w_next_wake_s(), 10);
    /* The wake-up alarm at 6:30. */
    at(TUE, 6, 10, 0);
    w_tick();
    CHECK_EQ(w_next_wake_s(), 1200);

    /* Always between 1 and 3600. */
    for (int m = 0; m < 1440; m += 13) {
        at(WED, m / 60, m % 60, m % 59);
        const int s = w_next_wake_s();
        CHECK(s >= 1 && s <= 3600);
    }
}

/* ---- Snake --------------------------------------------------------------- */

static bool snake_on(const w_snake_t *s, int x, int y)
{
    for (unsigned i = 0; i < s->len; i++) {
        if (s->x[i] == x && s->y[i] == y) {
            return true;
        }
    }
    return false;
}

static void test_snake_game(void)
{
    static w_snake_t s;
    w_snake_init(&s, 42);
    CHECK_EQ(s.len, 3);
    CHECK_EQ(s.x[0], 7);
    CHECK_EQ(s.y[0], 7);
    CHECK_EQ(s.x[1], 6);
    CHECK_EQ(s.x[2], 5);
    CHECK_EQ(s.y[2], 7);
    CHECK_EQ(s.dir, W_DIR_RIGHT);
    CHECK(s.food_x < W_SNAKE_W && s.food_y < W_SNAKE_H);
    CHECK(!snake_on(&s, s.food_x, s.food_y));

    /* One cell forward. */
    s.food_x = 0;
    s.food_y = 0;
    w_snake_step(&s);
    CHECK_EQ(s.x[0], 8);
    CHECK_EQ(s.y[0], 7);
    CHECK_EQ(s.x[2], 6);
    CHECK_EQ(s.len, 3);
    CHECK_EQ(s.grew, 0);
    CHECK_EQ(s.bumped, 0);

    /* A reverse is ignored; other turns are taken on the next step. */
    w_snake_turn(&s, W_DIR_LEFT);
    CHECK_EQ(s.next_dir, W_DIR_RIGHT);
    w_snake_step(&s);
    CHECK_EQ(s.x[0], 9);
    w_snake_turn(&s, 17); /* nonsense */
    w_snake_turn(&s, -1);
    CHECK_EQ(s.next_dir, W_DIR_RIGHT);
    w_snake_turn(&s, W_DIR_UP);
    CHECK_EQ(s.next_dir, W_DIR_UP);
    w_snake_turn(&s, W_DIR_LEFT); /* still moving right until the step: a reverse */
    CHECK_EQ(s.next_dir, W_DIR_UP);
    w_snake_step(&s);
    CHECK_EQ(s.dir, W_DIR_UP);
    CHECK_EQ(s.x[0], 9);
    CHECK_EQ(s.y[0], 6);
    w_snake_turn(&s, W_DIR_DOWN);
    CHECK_EQ(s.next_dir, W_DIR_UP);

    /* Walls wrap: up off the top, right off the side, and back. */
    for (int i = 0; i < 6; i++) {
        w_snake_step(&s);
    }
    CHECK_EQ(s.y[0], 0);
    w_snake_step(&s);
    CHECK_EQ(s.y[0], W_SNAKE_H - 1);
    CHECK_EQ(s.x[0], 9);
    w_snake_turn(&s, W_DIR_RIGHT);
    for (int i = 0; i < 5; i++) {
        w_snake_step(&s);
    }
    CHECK_EQ(s.x[0], W_SNAKE_W - 1);
    w_snake_step(&s);
    CHECK_EQ(s.x[0], 0);
    CHECK_EQ(s.y[0], W_SNAKE_H - 1);
    w_snake_turn(&s, W_DIR_DOWN);
    w_snake_step(&s);
    CHECK_EQ(s.y[0], 0);
    CHECK_EQ(s.x[0], 0);
    CHECK_EQ(s.grew, 1); /* that was the peanut at 0,0 */
    CHECK_EQ(s.len, 4);
    w_snake_turn(&s, W_DIR_LEFT);
    w_snake_step(&s);
    CHECK_EQ(s.x[0], W_SNAKE_W - 1);
    CHECK_EQ(s.grew, 0);
    CHECK_EQ(s.len, 4);

    /* Eating: one longer, the tail stays, new food off the snake. */
    w_snake_init(&s, 7);
    s.food_x = 8;
    s.food_y = 7;
    w_snake_step(&s);
    CHECK_EQ(s.grew, 1);
    CHECK_EQ(s.len, 4);
    CHECK_EQ(s.x[0], 8);
    CHECK_EQ(s.x[3], 5);
    CHECK(!snake_on(&s, s.food_x, s.food_y));
    CHECK(s.food_x < W_SNAKE_W && s.food_y < W_SNAKE_H);
    s.food_x = 0;
    s.food_y = 0;
    w_snake_step(&s);
    CHECK_EQ(s.grew, 0); /* the flag is for the last step only */
    CHECK_EQ(s.len, 4);
    CHECK_EQ(s.x[0], 9);
    CHECK_EQ(s.x[3], 6);

    /* A bite shortens the snake to 3 and the game goes on. */
    w_snake_init(&s, 7);
    static const uint8_t bx[7] = { 5, 6, 6, 5, 4, 3, 2 }, by[7] = { 5, 5, 4, 4, 4, 4, 4 };
    memcpy(s.x, bx, sizeof bx);
    memcpy(s.y, by, sizeof by);
    s.len = 7;
    s.dir = W_DIR_LEFT;
    s.next_dir = W_DIR_LEFT;
    s.food_x = 12;
    s.food_y = 12;
    w_snake_turn(&s, W_DIR_UP);
    w_snake_step(&s);
    CHECK_EQ(s.bumped, 1);
    CHECK_EQ(s.len, 3);
    CHECK_EQ(s.x[0], 5);
    CHECK_EQ(s.y[0], 4);
    CHECK_EQ(s.x[1], 5);
    CHECK_EQ(s.y[1], 5);
    CHECK_EQ(s.grew, 0);
    w_snake_step(&s);
    CHECK_EQ(s.bumped, 0);
    CHECK_EQ(s.len, 3);
    CHECK_EQ(s.y[0], 3);

    /* Moving into the cell the tail is just leaving is not a bite. */
    w_snake_init(&s, 7);
    static const uint8_t lx[4] = { 5, 5, 4, 4 }, ly[4] = { 5, 4, 4, 5 };
    memcpy(s.x, lx, sizeof lx);
    memcpy(s.y, ly, sizeof ly);
    s.len = 4;
    s.dir = W_DIR_DOWN;
    s.next_dir = W_DIR_DOWN;
    s.food_x = 12;
    s.food_y = 12;
    w_snake_turn(&s, W_DIR_LEFT);
    w_snake_step(&s);
    CHECK_EQ(s.bumped, 0);
    CHECK_EQ(s.len, 4);
    CHECK_EQ(s.x[0], 4);
    CHECK_EQ(s.y[0], 5);

    /* A full board: the last peanut resets the snake to 3. */
    w_snake_init(&s, 7);
    for (int k = 1; k < W_SNAKE_MAX; k++) { /* a serpentine path; cell 0,0 is free */
        const int row = k / W_SNAKE_W, col = k % W_SNAKE_W;
        s.x[k - 1] = (uint8_t)((row % 2) ? W_SNAKE_W - 1 - col : col);
        s.y[k - 1] = (uint8_t)row;
    }
    s.len = W_SNAKE_MAX - 1;
    s.dir = W_DIR_LEFT;
    s.next_dir = W_DIR_LEFT;
    s.food_x = 0;
    s.food_y = 0;
    w_snake_step(&s);
    CHECK_EQ(s.grew, 1);
    CHECK_EQ(s.len, 3);
    CHECK_EQ(s.x[0], 0);
    CHECK_EQ(s.y[0], 0);
    CHECK_EQ(s.x[1], 1);
    CHECK(!snake_on(&s, s.food_x, s.food_y));

    /* A long random game: the invariants always hold, and it does grow. */
    static const uint32_t seeds[] = { 1, 2, 99, 0xABCDEFu };
    for (size_t k = 0; k < sizeof seeds / sizeof seeds[0]; k++) {
        uint32_t lcg = seeds[k];
        int bad = 0, eaten = 0, bites = 0, longest = 0;
        w_snake_init(&s, seeds[k]);
        for (int step = 0; step < 60000; step++) {
            lcg = lcg * 1664525u + 1013904223u;
            /* Steer for the peanut most of the time, at random otherwise. */
            if ((lcg >> 28) < 12) {
                const int ddx = (int)s.food_x - (int)s.x[0], ddy = (int)s.food_y - (int)s.y[0];
                if (ddx != 0 && ((lcg >> 20) & 1u)) {
                    w_snake_turn(&s, ddx > 0 ? W_DIR_RIGHT : W_DIR_LEFT);
                } else if (ddy != 0) {
                    w_snake_turn(&s, ddy > 0 ? W_DIR_DOWN : W_DIR_UP);
                } else if (ddx != 0) {
                    w_snake_turn(&s, ddx > 0 ? W_DIR_RIGHT : W_DIR_LEFT);
                }
            } else {
                w_snake_turn(&s, (int)((lcg >> 16) & 3u));
            }
            const unsigned len_before = s.len;
            w_snake_step(&s);
            eaten += s.grew;
            bites += s.bumped;
            if (s.len > (unsigned)longest) {
                longest = s.len;
            }
            bad += s.len < 3 || s.len > W_SNAKE_MAX;
            bad += s.x[0] >= W_SNAKE_W || s.y[0] >= W_SNAKE_H;
            bad += s.food_x >= W_SNAKE_W || s.food_y >= W_SNAKE_H;
            bad += snake_on(&s, s.food_x, s.food_y);
            bad += s.grew && s.bumped;
            bad += s.grew && len_before + 1 != s.len && s.len != 3;
            bad += s.bumped && s.len != 3;
            bad += !s.grew && !s.bumped && s.len != len_before;
            /* No two segments on one cell. */
            if (step % 50 == 0) {
                for (unsigned i = 0; i < s.len; i++) {
                    for (unsigned j = i + 1; j < s.len; j++) {
                        bad += s.x[i] == s.x[j] && s.y[i] == s.y[j];
                    }
                }
            }
        }
        CHECK_EQ(bad, 0);
        CHECK(eaten > 100);
        CHECK(bites > 0);
        CHECK(longest > 10);
    }

    /* The same seed gives the same game. */
    static w_snake_t a, b;
    w_snake_init(&a, 5);
    w_snake_init(&b, 5);
    CHECK(memcmp(&a, &b, sizeof a) == 0);
    w_snake_init(&b, 6);
    w_snake_init(&a, 0); /* a zero seed still works */
    CHECK(!snake_on(&a, a.food_x, a.food_y));
}

static void test_snake_allowance(void)
{
    w_event_t e = { 0 };
    at(MON, 16, 0, 0);
    w_tick();
    CHECK_EQ(w_snake_left_s(), 600);
    CHECK_STR(w_snake_back_text(), "");
    w_snake_played(250);
    CHECK_EQ(w_snake_left_s(), 350);
    CHECK(ev_nth("snk", 0, &e) && e.a == 250);
    w_snake_played(0);
    w_snake_played(-5);
    CHECK_EQ(ev_count("snk"), 1);
    w_snake_played(400); /* over the cap: none left, never negative */
    CHECK_EQ(w_snake_left_s(), 0);
    CHECK_STR(w_snake_back_text(), "Back tomorrow");
    /* The "more Snake" ticket adds 10 minutes. */
    all_musts();
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);
    CHECK_EQ(w_snake_left_s(), 550);
    CHECK_STR(w_snake_back_text(), "");
    /* The Sheet's minutes. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.set.snake_min = 20;
    use_cfg(&c);
    CHECK_EQ(w_snake_left_s(), 1150);
    c.set.snake_min = 0;
    use_cfg(&c);
    CHECK_EQ(w_snake_left_s(), 0);
    /* Tomorrow it is back. */
    w_cfg_defaults(&c);
    use_cfg(&c);
    at(TUE, 7, 0, 0);
    w_tick();
    CHECK_EQ(w_snake_left_s(), 600);
}

/* ---- math ---------------------------------------------------------------- */

/* What each level may ask. lo/hi bound the answer; big is the largest number
 * that may appear in the question. */
static const struct {
    int big, sum_hi, diff_lo, mul_lo, mul_hi, div_lo, div_hi, divisor_hi;
} MATH[6] = {
    { 0 },
    { 100, 100, 12, 24, 108, 0, 0, 0 },        /* 1: no division */
    { 200, 200, 5, 18, 144, 3, 12, 12 },
    { 999, 999, 10, 39, 891, 13, 99, 9 },
    { 4500, 1798, 50, 143, 4950, 13, 499, 25 },
    { 20000, 9900, 100, 156, 19500, 13, 999, 25 },
};

static void test_math_questions(void)
{
    for (int level = 1; level <= 5; level++) {
        int bad_answer = 0, bad_options = 0, bad_range = 0, repeats = 0, far = 0, same_digit = 0, big_answers = 0;
        int index_count[3] = { 0, 0, 0 };
        int ops[4] = { 0, 0, 0, 0 };
        int hardest = 0;
        w_math_q_t prev;
        memset(&prev, 0, sizeof prev);
        for (int i = 0; i < 6000; i++) {
            w_math_q_t q;
            w_math_make(level, &q);
            int answer = 0;
            const int small = q.a < q.b ? q.a : q.b;
            bad_range += q.a < 2 || q.b < 2 || q.a > MATH[level].big || q.b > MATH[level].big;
            switch (q.op) {
            case '+':
                answer = q.a + q.b;
                ops[0]++;
                /* Never a sum with a one-digit number in it. */
                bad_range += q.a < 11 || q.b < 11 || answer > MATH[level].sum_hi;
                break;
            case '-':
                answer = q.a - q.b;
                ops[1]++;
                bad_range += q.b < 11 || answer < MATH[level].diff_lo;
                break;
            case 'x':
                answer = q.a * q.b;
                ops[2]++;
                bad_range += answer < MATH[level].mul_lo || answer > MATH[level].mul_hi;
                /* Levels 1 and 2 stay in the tables; from 3 on one factor has two digits or more. */
                bad_range += level <= 2 ? (q.a > 12 || q.b > 12) : (q.a < 13 && q.b < 13);
                break;
            case '/':
                ops[3]++;
                bad_range += level == 1 || q.b > MATH[level].divisor_hi || q.a % q.b != 0;
                answer = q.b ? q.a / q.b : -1;
                bad_range += answer < MATH[level].div_lo || answer > MATH[level].div_hi;
                break;
            default: bad_range++; break;
            }
            if (answer > hardest) {
                hardest = answer;
            }
            bad_answer += q.answer < 0 || q.answer > 2 || q.options[q.answer] != answer;
            if (q.answer >= 0 && q.answer <= 2) {
                index_count[q.answer]++;
            }
            bad_options += q.options[0] == q.options[1] || q.options[0] == q.options[2] ||
                           q.options[1] == q.options[2];
            const bool tables = q.op == 'x' && q.a <= 12 && q.b <= 12;
            bool digits_match = true;
            for (int k = 0; k < 3; k++) {
                bad_options += q.options[k] < 0;
                const int d = q.options[k] > answer ? q.options[k] - answer : answer - q.options[k];
                /* Near: a slip she could make. */
                bool near = d == 0 || d == 10;
                if (answer < 100) {
                    near = near || d == 1 || d == 2;
                } else {
                    near = near || d == 20 || (d == 100 && answer >= 300) || (d == 1000 && answer >= 3000);
                }
                near = near || (tables && (d == q.a || d == q.b)) || (q.op == 'x' && !tables && d == small * 10);
                far += !near;
                digits_match = digits_match && q.options[k] % 10 == answer % 10;
            }
            /* In a big answer the last digit must not give it away. */
            if (answer >= 100 && !tables) {
                big_answers++;
                same_digit += digits_match;
            }
            repeats += i > 0 && q.op == prev.op && q.a == prev.a && q.b == prev.b;
            prev = q;
        }
        CHECK_EQ(bad_answer, 0);
        CHECK_EQ(bad_options, 0);
        CHECK_EQ(bad_range, 0);
        CHECK_EQ(far, 0);
        CHECK_EQ(repeats, 0);
        CHECK_EQ(same_digit, big_answers);
        /* The right answer sits in each place about a third of the time. */
        for (int k = 0; k < 3; k++) {
            CHECK(index_count[k] > 6000 * 30 / 100 && index_count[k] < 6000 * 37 / 100);
        }
        /* Every kind the level has shows up often. */
        CHECK(ops[0] > 1200 && ops[1] > 1200 && ops[2] > 1200);
        CHECK(level == 1 ? ops[3] == 0 : ops[3] > 1200);
        /* Each level reaches further than the one before. */
        static const int reach[6] = { 0, 90, 180, 800, 1500, 9000 };
        CHECK(hardest >= reach[level]);
    }

    /* A level outside 1 to 5 is clamped, not a crash. */
    w_math_q_t q;
    w_math_make(0, &q);
    CHECK(q.op == '+' || q.op == '-' || q.op == 'x');
    w_math_make(99, &q);
    CHECK(q.op == '+' || q.op == '-' || q.op == 'x' || q.op == '/');
}

/* ---- tilt maze ----------------------------------------------------------- */

/* How far the ball's middle is from a box, squared. */
static int64_t box_dist2(const w_maze_t *m, int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    const int64_t px = m->x < x1 ? x1 : m->x > x2 ? x2 : m->x;
    const int64_t py = m->y < y1 ? y1 : m->y > y2 ? y2 : m->y;
    return (m->x - px) * (m->x - px) + (m->y - py) * (m->y - py);
}

/* The ball is inside the board and not sunk into any wall. */
static bool maze_ball_free(const w_maze_t *m)
{
    const int32_t one = W_MAZE_ONE, h = W_MAZE_WALL_H;
    const int64_t r = W_MAZE_BALL_R - 6; /* whole-number pushes leave it a hair inside */
    const int n = m->n;
    if (m->x < h + r || m->y < h + r || m->x > n * one - h - r || m->y > n * one - h - r) {
        return false;
    }
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            const int32_t ox = x * one, oy = y * one;
            if (x + 1 < n && (m->wall[y][x] & 1) &&
                box_dist2(m, ox + one - h, oy - h, ox + one + h, oy + one + h) < r * r) {
                return false;
            }
            if (y + 1 < n && (m->wall[y][x] & 2) &&
                box_dist2(m, ox - h, oy + one - h, ox + one + h, oy + one + h) < r * r) {
                return false;
            }
        }
    }
    return true;
}

/* A parent's "Start fresh": her progress goes, the chip's step count stays so
 * steps already walked are not counted twice, and the wipe is in the log. */
static void test_start_fresh(void)
{
    w_state_reset();
    w_state_t *st = w_state();
    st->peanuts = 37;
    st->math_level = 4;
    st->snake_s = 300;
    st->steps = 4200;
    st->steps_chip = 9100;
    st->unlocks = 5;
    w_state_fresh();
    st = w_state();
    CHECK_EQ(st->peanuts, 0);
    CHECK_EQ(st->math_level, 1);
    CHECK_EQ(st->snake_s, 0);
    CHECK_EQ(st->steps, 0);
    CHECK_EQ((int)st->unlocks, 0);
    CHECK_EQ((int)st->steps_chip, 9100);
    CHECK(w_state_dirty());
    w_steps_report(9100); /* the chip says what it said before: no steps */
    CHECK_EQ(w_state()->steps, 0);
    w_steps_report(9130);
    CHECK_EQ(w_state()->steps, 30);
    w_state_reset();
}

static void test_maze_made(void)
{
    for (int level = 1; level <= 12; level++) {
        int holes_made = 0;
        for (uint32_t seed = 1; seed <= 60; seed++) {
            w_maze_t m;
            w_maze_init(&m, level, seed * 2654435761u);
            const int n = m.n;
            CHECK_EQ(n, w_maze_cells(level));
            CHECK(n >= 5 && n <= W_MAZE_MAX);
            /* Every cell can be reached from the start. */
            uint8_t seen[W_MAZE_MAX * W_MAZE_MAX] = { 0 };
            uint8_t queue[W_MAZE_MAX * W_MAZE_MAX];
            int head = 0, tail = 0, reached = 0;
            queue[tail++] = 0;
            seen[0] = 1;
            static const int dx[4] = { 0, 1, 0, -1 }, dy[4] = { -1, 0, 1, 0 };
            int bad_pairs = 0;
            while (head < tail) {
                const int c = queue[head++];
                reached++;
                for (int d = 0; d < 4; d++) {
                    const int x = c % n, y = c / n;
                    if (!w_maze_open(&m, x, y, d)) {
                        continue;
                    }
                    /* A way through is a way back. */
                    bad_pairs += !w_maze_open(&m, x + dx[d], y + dy[d], (d + 2) % 4);
                    const int to = (y + dy[d]) * n + x + dx[d];
                    if (!seen[to]) {
                        seen[to] = 1;
                        queue[tail++] = (uint8_t)to;
                    }
                }
            }
            CHECK_EQ(reached, n * n);
            CHECK_EQ(bad_pairs, 0);
            /* The goal is far from the start, and the way there is known. */
            uint8_t path[W_MAZE_MAX * W_MAZE_MAX];
            const int len = w_maze_path(&m, path, (int)sizeof path);
            CHECK(len >= n);
            CHECK_EQ(path[0], 0);
            CHECK_EQ(path[len - 1], m.goal_y * n + m.goal_x);
            /* Holes: as many as the level says, none at the start, at the
             * goal, twice in one cell, or next to each other on the way. */
            CHECK(m.n_holes <= w_maze_hole_count(level));
            holes_made += m.n_holes;
            uint8_t holed[W_MAZE_MAX * W_MAZE_MAX] = { 0 };
            for (int k = 0; k < m.n_holes; k++) {
                const int c = m.hole_y[k] * n + m.hole_x[k];
                CHECK(c != 0 && c != path[len - 1] && !holed[c]);
                holed[c] = 1;
            }
            int on_way = 0, in_a_row = 0;
            for (int i = 0; i < len; i++) {
                on_way += holed[path[i]];
                in_a_row += i > 0 && holed[path[i]] && holed[path[i - 1]];
                CHECK(i > 2 || !holed[path[i]]);
            }
            CHECK_EQ(in_a_row, 0);
            CHECK(level > 3 || on_way == 0);
            CHECK(on_way <= 3);
            /* The same seed makes the same maze. */
            w_maze_t again;
            w_maze_init(&again, level, seed * 2654435761u);
            CHECK(memcmp(&m, &again, sizeof m) == 0);
        }
        /* A small maze now and then has no room for all its holes; nearly all do. */
        CHECK(holes_made * 10 >= w_maze_hole_count(level) * 60 * 9);
    }
    w_maze_t m;
    w_maze_init(&m, 0, 0); /* clamped, not a crash */
    CHECK_EQ(m.n, 5);
}

static void test_maze_ball(void)
{
    w_maze_t m;
    /* Level and still: it stays where it is. */
    w_maze_init(&m, 3, 77);
    const int32_t x0 = m.x, y0 = m.y;
    CHECK_EQ(x0, W_MAZE_ONE / 2);
    for (int i = 0; i < 100; i++) {
        w_maze_step(&m, 10, -20, 33); /* a wrist's tremble */
    }
    CHECK_EQ(m.x, x0);
    CHECK_EQ(m.y, y0);

    /* Tipped: it rolls that way and a wall stops it. */
    for (int dir = 0; dir < 4; dir++) {
        w_maze_init(&m, 1, 5);
        memset(m.wall, 3, sizeof m.wall); /* shut in its cell */
        m.n_holes = 0;
        m.goal_x = 4;
        m.goal_y = 4;
        const int ax = dir == 0 ? 300 : dir == 1 ? -300 : 0, ay = dir == 2 ? 300 : dir == 3 ? -300 : 0;
        for (int i = 0; i < 60; i++) {
            w_maze_step(&m, ax, ay, 33);
            CHECK(maze_ball_free(&m));
        }
        const int32_t rest = W_MAZE_ONE - W_MAZE_WALL_H - W_MAZE_BALL_R;
        const int32_t near = W_MAZE_WALL_H + W_MAZE_BALL_R;
        if (dir == 0) {
            CHECK(m.x >= rest - 8 && m.x <= rest + 2 && m.y == y0);
        } else if (dir == 1) {
            CHECK(m.x >= near - 2 && m.x <= near + 8 && m.y == y0);
        } else if (dir == 2) {
            CHECK(m.y >= rest - 8 && m.y <= rest + 2 && m.x == x0);
        } else {
            CHECK(m.y >= near - 2 && m.y <= near + 8 && m.x == x0);
        }
    }

    /* Shaken about hard for a long time, it never sinks into a wall, leaves
     * the board, or gets from one cell to the next through a wall. */
    uint32_t r = 12345;
    for (int level = 1; level <= 8; level++) {
        w_maze_init(&m, level, 1000u + (uint32_t)level);
        m.n_holes = 0;
        m.goal_x = m.goal_y = 0; /* out of the way: the start is where it began */
        int stuck = 0, through = 0, ax = 0, ay = 0;
        int32_t far = 0;
        for (int i = 0; i < 40000; i++) {
            if (i % 12 == 0) {
                r = r * 1664525u + 1013904223u;
                ax = (int)((r >> 8) % 1601) - 800;
                ay = (int)((r >> 20) % 1601) - 800;
            }
            const int cx = (int)(m.x / W_MAZE_ONE), cy = (int)(m.y / W_MAZE_ONE);
            m.won = 0;
            w_maze_step(&m, ax, ay, 20 + (int)(r % 30));
            stuck += !maze_ball_free(&m);
            const int nx = (int)(m.x / W_MAZE_ONE), ny = (int)(m.y / W_MAZE_ONE);
            if (nx != cx && ny == cy) {
                through += !w_maze_open(&m, cx, cy, nx > cx ? W_DIR_RIGHT : W_DIR_LEFT);
            } else if (ny != cy && nx == cx) {
                through += !w_maze_open(&m, cx, cy, ny > cy ? W_DIR_DOWN : W_DIR_UP);
            } else if (nx != cx && ny != cy) {
                /* round a corner inside one step: one of the two ways must be open */
                const int h = nx > cx ? W_DIR_RIGHT : W_DIR_LEFT, v = ny > cy ? W_DIR_DOWN : W_DIR_UP;
                through += !((w_maze_open(&m, cx, cy, h) && w_maze_open(&m, nx, cy, v)) ||
                             (w_maze_open(&m, cx, cy, v) && w_maze_open(&m, cx, ny, h)));
            }
            if (m.x + m.y > far) {
                far = m.x + m.y;
            }
        }
        CHECK_EQ(stuck, 0);
        CHECK_EQ(through, 0);
        CHECK(far > 3 * W_MAZE_ONE); /* and it did get about */
    }

    /* A hole catches the ball; nothing moves after that until a new start. */
    w_maze_init(&m, 1, 5);
    memset(m.wall, 0, sizeof m.wall);
    m.n_holes = 1;
    m.hole_x[0] = 2;
    m.hole_y[0] = 0;
    for (int i = 0; i < 200 && !m.fell; i++) {
        w_maze_step(&m, 250, 0, 33);
    }
    CHECK_EQ(m.fell, 1);
    CHECK_EQ(m.won, 0);
    const int32_t fx = m.x;
    w_maze_step(&m, 500, 500, 33);
    CHECK_EQ(m.x, fx);
    w_maze_start(&m);
    CHECK_EQ(m.fell, 0);
    CHECK_EQ(m.x, W_MAZE_ONE / 2);
    /* Rolled along the wall, it gets past the same hole. */
    for (int i = 0; i < 400 && m.x < 4 * W_MAZE_ONE; i++) {
        w_maze_step(&m, 200, 300, 33);
    }
    CHECK_EQ(m.fell, 0);
    CHECK(m.x >= 4 * W_MAZE_ONE);

    /* The goal ends the level. */
    w_maze_init(&m, 1, 5);
    memset(m.wall, 0, sizeof m.wall);
    m.n_holes = 0;
    m.goal_x = 3;
    m.goal_y = 0;
    for (int i = 0; i < 200 && !m.won; i++) {
        w_maze_step(&m, 250, 0, 33);
    }
    CHECK_EQ(m.won, 1);
    /* The feel: weight, not drift. Open floor, tipped 10 degrees: a cell
     * crossed in the first fifth of a second, 5 to 6 cells a second within
     * half a second and no more however long it is held; level again,
     * stopped dead within 0.6 s. */
    w_maze_init(&m, 1, 5);
    memset(m.wall, 0, sizeof m.wall);
    m.n_holes = 0;
    m.goal_x = 4;
    m.goal_y = 4;
    for (int i = 0; i < 7; i++) {
        w_maze_step(&m, 174, 0, 33);
    }
    CHECK(m.x > W_MAZE_ONE);  /* started in the middle of cell 0: now in cell 1 */
    for (int i = 0; i < 8; i++) {
        w_maze_step(&m, 174, 0, 33);
    }
    CHECK(m.vx > 9 * W_MAZE_ONE / 2);
    for (int i = 0; i < 8; i++) {
        w_maze_step(&m, 174, 0, 33);
    }
    CHECK(m.vx > 5 * W_MAZE_ONE && m.vx < 13 * W_MAZE_ONE / 2);
    w_maze_start(&m);
    for (int i = 0; i < 12; i++) {
        w_maze_step(&m, 174, 0, 33);
    }
    for (int i = 0; i < 18; i++) {
        w_maze_step(&m, 0, 0, 33);
    }
    CHECK_EQ(m.vx, 0);
    /* The least tilt past a still wrist rolls it gently, not with a jump. */
    w_maze_start(&m);
    for (int i = 0; i < 30; i++) {
        w_maze_step(&m, 40, 0, 33);
    }
    CHECK(m.vx > 0 && m.vx < W_MAZE_ONE);
    /* A wrist's tremble (about a degree) rolls nothing. */
    w_maze_start(&m);
    for (int i = 0; i < 30; i++) {
        w_maze_step(&m, i % 2 ? 20 : -20, 20, 33);
    }
    CHECK_EQ(m.vx, 0);
    CHECK_EQ(m.vy, 0);
    CHECK_EQ(m.x, W_MAZE_ONE / 2);

    /* So does sliding into its square along a wall: the star need not be hit in the middle. */
    w_maze_init(&m, 1, 5);
    memset(m.wall, 0, sizeof m.wall);
    m.n_holes = 0;
    m.goal_x = 3;
    m.goal_y = 0;
    w_maze_start(&m);
    CHECK_EQ(m.won, 0);
    for (int i = 0; i < 200 && !m.won; i++) {
        w_maze_step(&m, 250, -300, 33);
    }
    CHECK_EQ(m.won, 1);
    CHECK(m.y < W_MAZE_ONE / 3);
}

/* Steers the ball the way a careful child would: towards the middle of the
 * next cell on the way, easing off as it gets there. Every maze without holes
 * on the way can be finished like this, well inside a minute. */
static void test_maze_can_be_finished(void)
{
    for (int level = 1; level <= 3; level++) {
        for (uint32_t seed = 1; seed <= 25; seed++) {
            w_maze_t m;
            w_maze_init(&m, level, seed * 7919u);
            uint8_t path[W_MAZE_MAX * W_MAZE_MAX];
            const int len = w_maze_path(&m, path, (int)sizeof path);
            int at_i = 0, ms = 0;
            while (!m.won && !m.fell && ms < 60000) {
                const int cell = (int)(m.y / W_MAZE_ONE) * m.n + (int)(m.x / W_MAZE_ONE);
                for (int i = 0; i < len; i++) {
                    if (path[i] == cell) {
                        at_i = i;
                    }
                }
                const int to = path[at_i + 1 < len ? at_i + 1 : at_i];
                const int32_t tx = (to % m.n) * W_MAZE_ONE + W_MAZE_ONE / 2, ty = (to / m.n) * W_MAZE_ONE + W_MAZE_ONE / 2;
                /* line up across the way first, then go along it */
                const int here_x = (cell % m.n) * W_MAZE_ONE + W_MAZE_ONE / 2, here_y = (cell / m.n) * W_MAZE_ONE + W_MAZE_ONE / 2;
                const bool across = (to % m.n) != (cell % m.n);
                int32_t ex = across ? tx - m.x : here_x - m.x, ey = across ? here_y - m.y : ty - m.y;
                if (to == cell) {
                    ex = tx - m.x;
                    ey = ty - m.y;
                }
                int ax = (int)(ex / 2 - m.vx / 6), ay = (int)(ey / 2 - m.vy / 6);
                ax = ax > 350 ? 350 : ax < -350 ? -350 : ax;
                ay = ay > 350 ? 350 : ay < -350 ? -350 : ay;
                w_maze_step(&m, ax, ay, 33);
                ms += 33;
            }
            CHECK(m.won);
            CHECK_EQ(m.fell, 0);
        }
    }
}

static void test_math_levels(void)
{
    w_state_t *st = w_state();
    w_event_t e = { 0 };
    at(MON, 16, 0, 0);
    w_tick();
    /* Auto: the level in the state, which starts at 1. */
    CHECK_EQ(w_math_level(), 1);
    w_math_round_done(1, 9, 41);
    CHECK(ev_nth("mth", 0, &e) && e.a == 1 && e.b == 9 && e.c == 41);
    CHECK_EQ(w_math_level(), 2);
    w_math_round_done(2, 10, 30);
    CHECK_EQ(w_math_level(), 3);
    w_math_round_done(3, 8, 30); /* 6 to 8: stays */
    CHECK_EQ(w_math_level(), 3);
    w_math_round_done(3, 6, 30);
    CHECK_EQ(w_math_level(), 3);
    w_math_round_done(3, 5, 30);
    CHECK_EQ(w_math_level(), 2);
    w_math_round_done(2, 0, 30);
    CHECK_EQ(w_math_level(), 1);
    w_math_round_done(1, 2, 30); /* never below 1 */
    CHECK_EQ(w_math_level(), 1);
    st->math_level = 5;
    w_math_round_done(5, 10, 30); /* never above 5 */
    CHECK_EQ(w_math_level(), 5);
    CHECK_EQ(ev_count("mth"), 8);

    /* A level set in the Sheet is used as it is and does not move. */
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.set.math_level = 3;
    use_cfg(&c);
    st->math_level = 2;
    CHECK_EQ(w_math_level(), 3);
    w_math_round_done(3, 10, 30);
    CHECK_EQ(w_math_level(), 3);
    CHECK_EQ(st->math_level, 2);
    CHECK_EQ(ev_count("mth"), 9);
}

/* ---- log ----------------------------------------------------------------- */

static void test_log_ring(void)
{
    w_event_t e = { 0 };
    at(MON, 16, 0, 0);
    const uint32_t first = w_log_first_seq();
    CHECK_EQ(w_log_count(), 0);
    CHECK(!w_log_get(0, &e));
    CHECK_EQ(w_state()->log_next_seq, first);

    w_state_clear_dirty();
    w_log("done", 101, 0, 0);
    CHECK(w_state_dirty());
    w_log("sys", 1, -2, 2147483647);
    CHECK_EQ(w_log_count(), 2);
    CHECK_EQ(w_log_first_seq(), first);
    CHECK_EQ(w_state()->log_next_seq, first + 2);
    CHECK(w_log_get(0, &e));
    CHECK(memcmp(e.kind, "done", 4) == 0); /* four letters, no terminator */
    CHECK_EQ(e.t, (uint32_t)w_clock_utc());
    CHECK_EQ(e.a, 101);
    CHECK_EQ(e.n_list, 0);
    CHECK(w_log_get(1, &e) && ev_is(&e, "sys") && e.a == 1 && e.b == -2 && e.c == 2147483647);
    CHECK(!w_log_get(2, &e));
    CHECK_EQ(w_state()->first_day, MON);

    /* Ack drops everything below a number. */
    w_log_ack(first); /* nothing below */
    CHECK_EQ(w_log_count(), 2);
    w_log_ack(first + 1);
    CHECK_EQ(w_log_count(), 1);
    CHECK_EQ(w_log_first_seq(), first + 1);
    CHECK(w_log_get(0, &e) && ev_is(&e, "sys"));
    w_log_ack(first); /* an old ack again: ignored */
    CHECK_EQ(w_log_count(), 1);
    w_log_ack(first + 2);
    CHECK_EQ(w_log_count(), 0);
    CHECK_EQ(w_log_first_seq(), first + 2);
    CHECK_EQ(w_state()->log_next_seq, first + 2);

    /* Overflow: the oldest go, the numbers keep counting. */
    const uint32_t base = w_log_first_seq();
    for (int i = 0; i < W_LOG_CAP + 50; i++) {
        w_log("bat", i, 0, 0);
    }
    CHECK_EQ(w_log_count(), W_LOG_CAP);
    CHECK_EQ(w_log_first_seq(), base + 50);
    CHECK_EQ(w_state()->log_next_seq, base + 50 + W_LOG_CAP);
    CHECK(w_log_get(0, &e) && e.a == 50);
    CHECK(w_log_get(W_LOG_CAP - 1, &e) && e.a == W_LOG_CAP + 49);
    CHECK(!w_log_get(W_LOG_CAP, &e));
    w_log_ack(base + 60);
    CHECK_EQ(w_log_count(), W_LOG_CAP - 10);
    CHECK(w_log_get(0, &e) && e.a == 60);
    /* The ring keeps working after it wrapped. */
    for (int i = 0; i < 25; i++) {
        w_log("bat", 1000 + i, 0, 0);
    }
    CHECK_EQ(w_log_count(), W_LOG_CAP);
    CHECK(w_log_get(0, &e) && e.a == 75);
    CHECK(w_log_get(W_LOG_CAP - 1, &e) && e.a == 1024);
    int in_order = 1;
    for (uint32_t i = 1; i < W_LOG_CAP - 25; i++) {
        w_log_get(i, &e);
        in_order &= e.a == (int32_t)(75 + i);
    }
    CHECK(in_order);
    drop_log();
    CHECK_EQ(w_log_count(), 0);

    /* Urgent kinds raise the flag; sending (ack) or clearing lowers it. */
    CHECK(!w_log_urgent());
    w_log("pn", 1, 1, 1);
    CHECK(!w_log_urgent());
    w_log("tkt", 201, 5, 0);
    CHECK(w_log_urgent());
    w_log("pn", 1, 2, 1);
    w_log_ack(w_log_first_seq() + 1);
    CHECK(w_log_urgent()); /* the ticket is still waiting */
    w_log_ack(w_log_first_seq() + 1);
    CHECK(!w_log_urgent());
    const uint16_t ids[3] = { 101, 103, 65535 };
    w_log_list("dl", 3, ids, 3);
    CHECK(w_log_urgent());
    w_log_clear_urgent();
    CHECK(!w_log_urgent());
    CHECK(w_log_get(1, &e) && ev_is(&e, "dl") && e.a == 3 && e.n_list == 3);
    CHECK_EQ(e.list[0], 101);
    CHECK_EQ(e.list[2], 65535);
    CHECK(w_log_get(0, &e) && e.n_list == 0); /* the list belongs to its event only */

    /* Lists: at most 8 ids; a third one pending pushes out the oldest's list. */
    uint16_t many[12];
    for (int i = 0; i < 12; i++) {
        many[i] = (uint16_t)(500 + i);
    }
    w_log_list("dl", 12, many, 12);
    CHECK(w_log_get(2, &e) && e.a == 12 && e.n_list == 8 && e.list[7] == 507);
    w_log_list("dl", 1, many, 1);
    CHECK(w_log_get(3, &e) && e.n_list == 1 && e.list[0] == 500);
    CHECK(w_log_get(2, &e) && e.n_list == 8);
    CHECK(w_log_get(1, &e) && ev_is(&e, "dl") && e.a == 3 && e.n_list == 0);
    w_log_list("dl", 0, NULL, 0);
    CHECK(w_log_get(4, &e) && e.n_list == 0);

    /* An ack beyond anything this watch numbered: the watch lost its place
     * (a reset). The held events move up to the ack and stay. */
    drop_log();
    w_log("pn", 1, 1, 1);
    w_log_list("dl", 2, ids, 2);
    const uint32_t jump = w_log_first_seq() + 5000;
    w_log_ack(jump);
    CHECK_EQ(w_log_count(), 2);
    CHECK_EQ(w_log_first_seq(), jump);
    CHECK_EQ(w_state()->log_next_seq, jump + 2);
    CHECK(w_log_get(1, &e) && ev_is(&e, "dl") && e.n_list == 2 && e.list[1] == 103);
    CHECK(w_log_urgent());

    /* With no clock the stamp is 0. */
    drop_log();
    w_clock_set(0, 0);
    w_log("sys", 1, 0, 0);
    CHECK(w_log_get(0, &e) && e.t == 0);
}

static void test_log_save_load(void)
{
    static uint8_t blob[W_LOG_BLOB_MAX], other[W_LOG_BLOB_MAX];
    w_event_t e = { 0 };
    const uint16_t ids[2] = { 102, 104 };
    at(MON, 16, 0, 0);
    CHECK_EQ(w_log_save(blob, sizeof blob), 64); /* an empty log */
    w_log("done", 101, 0, 0);
    w_log("pn", 1, 1, 1);
    w_log_list("dl", 2, ids, 2);
    const uint32_t first = w_log_first_seq();
    const size_t n = w_log_save(blob, sizeof blob);
    CHECK_EQ(n, 64 + 3 * 20);
    CHECK_EQ(w_log_save(other, n - 1), 0); /* too small */

    /* Lose everything (a deep sleep), then load. */
    drop_log();
    CHECK_EQ(w_log_count(), 0);
    CHECK(w_log_load(blob, n));
    CHECK_EQ(w_log_count(), 3);
    CHECK_EQ(w_log_first_seq(), first);
    CHECK(w_log_urgent());
    CHECK(w_log_get(0, &e) && ev_is(&e, "done") && e.a == 101);
    CHECK(w_log_get(2, &e) && ev_is(&e, "dl") && e.n_list == 2 && e.list[0] == 102 && e.list[1] == 104);
    CHECK_EQ(w_state()->log_next_seq, first + 3);

    /* A damaged or cut blob is refused and the log stays as it was. */
    w_log("pn", 1, 2, 1);
    for (size_t pos = 0; pos < n; pos += 7) {
        memcpy(other, blob, n);
        other[pos] ^= 0x20;
        CHECK(!w_log_load(other, n));
    }
    CHECK(!w_log_load(blob, n - 1));
    CHECK(!w_log_load(blob, n + 1));
    CHECK(!w_log_load(blob, 0));
    CHECK(!w_log_load(NULL, n));
    CHECK_EQ(w_log_count(), 4);

    /* A full ring that has wrapped saves and loads in order. */
    drop_log();
    for (int i = 0; i < W_LOG_CAP + 37; i++) {
        w_log("bat", i, i % 100, 0);
    }
    const uint32_t full_first = w_log_first_seq();
    const size_t full = w_log_save(blob, sizeof blob);
    CHECK_EQ(full, W_LOG_BLOB_MAX);
    drop_log();
    CHECK(w_log_load(blob, full));
    CHECK_EQ(w_log_count(), W_LOG_CAP);
    CHECK_EQ(w_log_first_seq(), full_first);
    CHECK(w_log_get(0, &e) && e.a == 37);
    CHECK(w_log_get(W_LOG_CAP - 1, &e) && e.a == W_LOG_CAP + 36);

    /* The state is ahead of an older log blob: numbers never go backwards,
     * the held events move up. Works in either load order. */
    drop_log();
    w_log("pn", 1, 1, 1);
    w_log("pn", 1, 2, 1);
    const uint32_t f2 = w_log_first_seq();
    const size_t n2 = w_log_save(blob, sizeof blob);
    static uint8_t sblob[W_STATE_BLOB_SIZE];
    w_log("pn", 1, 3, 1);
    w_log("pn", 1, 4, 1);
    w_log("pn", 1, 5, 1);
    CHECK_EQ(w_state_save(sblob, sizeof sblob), sizeof sblob); /* next is f2 + 5 */
    CHECK(w_log_load(blob, n2));                                /* holds f2, f2 + 1 */
    CHECK_EQ(w_log_count(), 2);
    CHECK_EQ(w_log_first_seq(), f2 + 3);
    CHECK_EQ(w_state()->log_next_seq, f2 + 5);
    drop_log();
    CHECK(w_log_load(blob, n2));
    CHECK(w_state_load(sblob, sizeof sblob));
    CHECK_EQ(w_log_count(), 2);
    CHECK_EQ(w_log_first_seq() + w_log_count(), f2 + 5);
    CHECK_EQ(w_state()->log_next_seq, f2 + 5);
    w_log("pn", 1, 6, 1);
    CHECK_EQ(w_state()->log_next_seq, f2 + 6);
}

/* ---- state --------------------------------------------------------------- */

static uint32_t crc32_ref(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    }
    return ~crc;
}

static void test_state_save_load(void)
{
    static uint8_t blob[W_STATE_BLOB_SIZE], bad[W_STATE_BLOB_SIZE + 8];
    w_state_t *st = w_state();
    int tr;

    /* Factory fresh. */
    CHECK_EQ(st->version, W_STATE_VERSION);
    CHECK_EQ(st->peanuts, 0);
    CHECK_EQ(st->brightness, 255);
    CHECK_EQ(st->math_level, 1);
    CHECK_EQ(st->n_done, 0);
    CHECK_EQ(st->unlocks, 0);
    CHECK(!w_state_dirty()); /* fresh() cleared it */
    w_state_reset();
    CHECK(w_state_dirty());
    w_rand_seed(12345);
    w_state_clear_dirty();

    at(MON, 16, 0, 0);
    w_tick();
    CHECK(w_state_dirty()); /* the day was set */
    w_state_clear_dirty();
    CHECK_EQ(w_tick(), 0);
    CHECK(!w_state_dirty()); /* a tick that changes nothing writes nothing */
    all_musts();
    CHECK(w_state_dirty());
    st->peanuts = 40;
    CHECK(w_jay_feed(&tr) && w_jay_feed(&tr) && w_jay_feed(&tr) && w_jay_feed(&tr));
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);
    CHECK(w_timer_start(105));
    w_snake_played(77);
    w_steps_report(1234);
    st->face_theme = 2;
    st->quiet_toggle = 1;
    st->msg_last = 17;
    w_state_clear_dirty();
    w_state_mark_dirty();
    CHECK(w_state_dirty());

    CHECK_EQ(w_state_save(bad, W_STATE_BLOB_SIZE - 1), 0); /* too small */
    CHECK_EQ(w_state_save(NULL, sizeof blob), 0);
    CHECK_EQ(w_state_save(blob, sizeof blob), W_STATE_BLOB_SIZE);
    CHECK_EQ(W_STATE_BLOB_SIZE, sizeof(w_state_t) + 4);
    /* The checksum is a plain CRC32 of the struct, little endian, at the end. */
    const uint32_t crc = crc32_ref(blob, sizeof(w_state_t));
    CHECK_EQ(blob[sizeof(w_state_t)], crc & 0xFFu);
    CHECK_EQ(blob[sizeof(w_state_t) + 3], crc >> 24);

    const int peanuts = st->peanuts, treasures = st->treasures, nest = w_nest_count();
    const uint32_t rng = st->rng, end_utc = st->timer.end_utc, next_seq = st->log_next_seq;

    /* Wipe and load: everything is back, and nothing is dirty. */
    w_state_reset();
    CHECK_EQ(st->peanuts, 0);
    CHECK_EQ(st->n_done, 0);
    CHECK(w_state_load(blob, sizeof blob));
    CHECK(!w_state_dirty());
    CHECK_EQ(st->peanuts, peanuts);
    CHECK_EQ(st->treasures, treasures);
    CHECK_EQ(w_nest_count(), nest);
    CHECK_EQ(st->n_done, 4);
    CHECK(w_today_is_done(103));
    CHECK_EQ(st->chore_days, 1);
    CHECK_EQ(st->snake_s, 77);
    CHECK_EQ(st->snake_bonus_s, 600);
    CHECK_EQ(st->steps, 1234);
    CHECK_EQ(st->face_theme, 2);
    CHECK_EQ(st->quiet_toggle, 1);
    CHECK_EQ(st->msg_last, 17);
    CHECK_EQ(st->rng, rng);
    CHECK_EQ(st->timer.active, 1);
    CHECK_EQ(st->timer.act_id, 105);
    CHECK_EQ(st->timer.end_utc, end_utc);
    CHECK_EQ(st->day, MON);
    CHECK_EQ(st->week, 202651);
    CHECK_EQ(st->log_next_seq, next_seq);
    CHECK_EQ(st->n_tkt, 1);

    /* Any damaged byte: refused, and the state is a fresh one. */
    int accepted = 0;
    for (size_t pos = 0; pos < sizeof blob; pos++) {
        memcpy(bad, blob, sizeof blob);
        bad[pos] ^= (uint8_t)(1u << (pos % 8));
        if (w_state_load(bad, sizeof blob)) {
            accepted++;
        } else if (st->peanuts != 0 || st->n_done != 0 || st->version != W_STATE_VERSION ||
                   st->brightness != 255) {
            accepted++;
        }
    }
    CHECK_EQ(accepted, 0);
    CHECK(w_state_dirty()); /* a reset state wants saving */

    /* Missing, short, long. */
    CHECK(!w_state_load(NULL, 0));
    CHECK(!w_state_load(blob, 0));
    CHECK(!w_state_load(blob, sizeof blob - 1));
    memcpy(bad, blob, sizeof blob);
    CHECK(!w_state_load(bad, sizeof blob + 4));
    CHECK_EQ(st->peanuts, 0);

    /* Another version with a good checksum: refused. */
    memcpy(bad, blob, sizeof blob);
    w_state_t copy;
    memcpy(&copy, bad, sizeof copy);
    copy.version = W_STATE_VERSION + 1;
    memcpy(bad, &copy, sizeof copy);
    uint32_t c2 = crc32_ref(bad, sizeof(w_state_t));
    for (int i = 0; i < 4; i++) {
        bad[sizeof(w_state_t) + (size_t)i] = (uint8_t)(c2 >> (8 * i));
    }
    CHECK(!w_state_load(bad, sizeof blob));
    /* Counts out of range with a good checksum: refused too. */
    memcpy(&copy, blob, sizeof copy);
    copy.n_done = W_MAX_ACT + 1;
    memcpy(bad, &copy, sizeof copy);
    c2 = crc32_ref(bad, sizeof(w_state_t));
    for (int i = 0; i < 4; i++) {
        bad[sizeof(w_state_t) + (size_t)i] = (uint8_t)(c2 >> (8 * i));
    }
    CHECK(!w_state_load(bad, sizeof blob));

    /* The good blob still loads after all that. */
    CHECK(w_state_load(blob, sizeof blob));
    CHECK_EQ(st->peanuts, peanuts);

    /* Numbering never goes backwards over a reset while events are held. */
    drop_log();
    w_log("pn", 1, 1, 1);
    const uint32_t seq_before = w_log_first_seq() + w_log_count();
    w_state_reset();
    CHECK_EQ(st->log_next_seq, seq_before);
    CHECK_EQ(w_log_count(), 1);
}

/* ---- sync ---------------------------------------------------------------- */

/* Reads one event of the request back with the JSON reader. */
static bool read_event(const w_json_t *item, w_event_t *out)
{
    w_json_t it = { NULL, NULL }, v;
    int64_t t = 0;
    int32_t num = 0;
    char kind[8];
    memset(out, 0, sizeof *out);
    if (!w_json_next(item, &it, &v) || !w_json_i64(&v, &t)) {
        return false;
    }
    out->t = (uint32_t)t;
    if (!w_json_next(item, &it, &v) || !w_json_str(&v, kind, sizeof kind) || strlen(kind) > 4) {
        return false;
    }
    memcpy(out->kind, kind, strlen(kind));
    if (!w_json_next(item, &it, &v)) {
        return true; /* missing trailing numbers are 0 */
    }
    if (!w_json_int(&v, &num)) {
        return false;
    }
    out->a = num;
    if (!w_json_next(item, &it, &v)) {
        return true;
    }
    if (!w_json_int(&v, &num)) {
        return false;
    }
    out->b = num;
    if (!w_json_next(item, &it, &v)) {
        return true;
    }
    if (w_json_int(&v, &num)) {
        out->c = num;
    } else {
        /* "dl": c is the list of ids. */
        w_json_t lit = { NULL, NULL }, id;
        while (w_json_next(&v, &lit, &id)) {
            if (!w_json_int(&id, &num) || out->n_list >= 8) {
                return false;
            }
            out->list[out->n_list++] = (uint16_t)num;
        }
        if (out->n_list == 0) {
            return false;
        }
    }
    return !w_json_next(item, &it, &v); /* nothing after c */
}

static void test_sync_build(void)
{
    static char buf[8192];
    w_sync_req_t req = { "1.0.0", 3920, 71, 0, true, NULL };
    w_state_t *st = w_state();
    w_json_t root, v, it, item;
    int32_t n32 = 0;
    int64_t n64 = 0;
    char s[32];
    int tr;

    /* Before the clock was ever set: t is 0, and no events is still a body. */
    size_t len = w_sync_build(&req, buf, sizeof buf);
    CHECK(len > 0 && len == strlen(buf));
    root.p = buf;
    root.end = buf + len;
    CHECK(w_json_find(&root, "t", &v) && w_json_i64(&v, &n64) && n64 == 0);
    CHECK(w_json_find(&root, "ev", &v));
    it.p = NULL;
    CHECK(!w_json_next(&v, &it, &item));
    CHECK(strstr(buf, "\"ev\":[]}") != NULL);

    /* A day's worth of every kind of event. */
    at(MON, 16, 0, 0);
    w_tick();
    st->peanuts = 20;
    st->msg_last = 17;
    CHECK(w_today_tick(101));
    CHECK(w_today_untick(101));
    CHECK(w_jay_feed(&tr) && w_jay_feed(&tr) && w_jay_feed(&tr) && w_jay_feed(&tr));
    w_snake_played(95);
    w_math_round_done(1, 9, 48);
    w_word_answered(0, true);
    w_word_answered(1, false);
    w_log("sys", 1, 0, 0);
    w_log("bat", 3920, 71, 0);
    w_log("slp", 1766000000, 1766030000, 0);
    w_log("rem", -1, 0, 0);
    w_log("x", -5, 0, 7); /* a zero in the middle stays */
    at(MON, 18, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_DEADLINE, W_DUE_DEADLINE);
    all_musts();
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);

    len = w_sync_build(&req, buf, sizeof buf);
    CHECK(len > 0 && len == strlen(buf));
    CHECK(strchr(buf, ' ') == NULL && strchr(buf, '\n') == NULL); /* compact */
    /* The fixed part, in the protocol's order. */
    char head[160];
    snprintf(head, sizeof head,
             "{\"v\":1,\"dev\":\"watch-206\",\"fw\":\"1.0.0\",\"t\":%lld,\"cfg\":\"\",\"words\":\"\","
             "\"msg\":17,\"bon\":0,\"bat\":[3920,71,0],\"ota\":1,\"seq\":%u,\"ev\":[[",
             (long long)w_clock_utc(), (unsigned)w_log_first_seq());
    CHECK(strncmp(buf, head, strlen(head)) == 0);
    CHECK(buf[len - 1] == '}' && buf[len - 2] == ']' && buf[len - 3] == ']');
    /* The battery note goes in only when there is one. */
    req.power = "";
    CHECK(w_sync_build(&req, buf, sizeof buf) == len && strstr(buf, "\"pw\"") == NULL);
    req.power = "90 min 98-91% by wifi 3.0%";
    CHECK(w_sync_build(&req, buf, sizeof buf) > len);
    CHECK(strstr(buf, "\"ota\":1,\"pw\":\"90 min 98-91% by wifi 3.0%\",\"seq\":") != NULL);
    req.power = NULL;
    len = w_sync_build(&req, buf, sizeof buf);

    root.p = buf;
    root.end = buf + len;
    CHECK(w_json_find(&root, "v", &v) && w_json_int(&v, &n32) && n32 == 1);
    CHECK(w_json_find(&root, "dev", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, "watch-206"));
    CHECK(w_json_find(&root, "fw", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, "1.0.0"));
    CHECK(w_json_find(&root, "t", &v) && w_json_i64(&v, &n64) && n64 == w_clock_utc());
    CHECK(w_json_find(&root, "cfg", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, ""));
    CHECK(w_json_find(&root, "words", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, ""));
    CHECK(w_json_find(&root, "msg", &v) && w_json_int(&v, &n32) && n32 == 17);
    CHECK(w_json_find(&root, "ota", &v) && w_json_int(&v, &n32) && n32 == 1);
    CHECK(w_json_find(&root, "seq", &v) && w_json_i64(&v, &n64) && n64 == w_log_first_seq());
    CHECK(w_json_find(&root, "bat", &v));
    it.p = NULL;
    CHECK(w_json_next(&v, &it, &item) && w_json_int(&item, &n32) && n32 == 3920);
    CHECK(w_json_next(&v, &it, &item) && w_json_int(&item, &n32) && n32 == 71);
    CHECK(w_json_next(&v, &it, &item) && w_json_int(&item, &n32) && n32 == 0);
    CHECK(!w_json_next(&v, &it, &item));

    /* Every held event comes back exactly, oldest first. */
    CHECK(w_json_find(&root, "ev", &v));
    it.p = NULL;
    uint32_t count = 0;
    int mismatches = 0, dl_seen = 0;
    while (w_json_next(&v, &it, &item)) {
        w_event_t want = { 0 }, got = { 0 };
        if (!w_log_get(count, &want) || !read_event(&item, &got)) {
            mismatches++;
            count++;
            continue;
        }
        mismatches += want.t != got.t || memcmp(want.kind, got.kind, 4) != 0 || want.a != got.a ||
                      want.b != got.b || want.c != got.c || want.n_list != got.n_list ||
                      memcmp(want.list, got.list, sizeof want.list) != 0;
        dl_seen += ev_is(&got, "dl") && got.n_list == 4 && got.a == 4;
        count++;
    }
    CHECK_EQ(mismatches, 0);
    CHECK_EQ(count, w_log_count());
    CHECK_EQ(dl_seen, 1);
    CHECK(count > 20);
    /* Trailing zeros are trimmed; a zero before a number is not. */
    CHECK(strstr(buf, ",\"undo\",101]") != NULL);
    CHECK(strstr(buf, ",\"done\",101]") != NULL);
    CHECK(strstr(buf, ",\"pn\",1,21,1]") != NULL);
    CHECK(strstr(buf, ",\"snk\",95]") != NULL);
    CHECK(strstr(buf, ",\"wrd\",0,1]") != NULL);
    CHECK(strstr(buf, ",\"wrd\",1]") != NULL);
    CHECK(strstr(buf, ",\"sys\",1]") != NULL);
    CHECK(strstr(buf, ",\"rem\",-1]") != NULL);
    CHECK(strstr(buf, ",\"x\",-5,0,7]") != NULL);
    CHECK(strstr(buf, ",\"dl\",4,0,[101,102,103,104]]") != NULL);
    CHECK(strstr(buf, ",\"tkt\",205,3]") != NULL);
    CHECK(strstr(buf, ",\"slp\",1766000000,1766030000]") != NULL);

    /* Not the update check: no "ota" key at all. */
    req.ota_check = false;
    len = w_sync_build(&req, buf, sizeof buf);
    root.p = buf;
    root.end = buf + len;
    CHECK(!w_json_find(&root, "ota", &v));
    CHECK(strstr(buf, "ota") == NULL);

    /* The config and words in hand are named. */
    w_cfg_t c;
    CHECK(w_cfg_parse(CFG_EXAMPLE, sizeof CFG_EXAMPLE - 1, &c));
    use_cfg(&c);
    CHECK(w_words_parse(WORDS_EXAMPLE, sizeof WORDS_EXAMPLE - 1));
    len = w_sync_build(&req, buf, sizeof buf);
    root.p = buf;
    root.end = buf + len;
    CHECK(w_json_find(&root, "cfg", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, "a1b2c3d4"));
    CHECK(w_json_find(&root, "words", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, "2026-12-19"));

    /* An awkward version string is escaped, and a missing one is "". */
    req.fw = "1.0\"\\\n";
    len = w_sync_build(&req, buf, sizeof buf);
    root.p = buf;
    root.end = buf + len;
    CHECK(w_json_find(&root, "fw", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, "1.0\"\\\n"));
    CHECK(w_json_find(&root, "ev", &v));
    req.fw = NULL;
    len = w_sync_build(&req, buf, sizeof buf);
    root.p = buf;
    root.end = buf + len;
    CHECK(w_json_find(&root, "fw", &v) && w_json_str(&v, s, sizeof s) && !strcmp(s, ""));
}

static void test_sync_build_small_buffers(void)
{
    static char full[8192];
    const w_sync_req_t req = { "1.0.0", 3920, 71, 2, true, NULL };
    at(MON, 16, 0, 0);
    w_tick();
    const uint16_t ids[8] = { 65535, 65534, 65533, 65532, 65531, 65530, 65529, 65528 };
    for (int i = 0; i < 40; i++) {
        w_log("pn", -i, i * 1000, i % 5);
        if (i % 13 == 0) {
            w_log_list("dl", 8, ids, 8);
        }
        w_log("sys", INT32_MIN, INT32_MIN, INT32_MIN);
    }
    const size_t full_len = w_sync_build(&req, full, sizeof full);
    CHECK(full_len > 1000);
    const uint32_t total = w_log_count();

    /* Every buffer size from nothing to more than enough: either 0, or a
     * complete body that fits, holding a whole number of events from the
     * front. The heap copy has no slack, so an overrun is caught. */
    int bad = 0;
    size_t smallest = 0;
    uint32_t last_count = 0;
    for (size_t n = 0; n <= full_len + 2; n++) {
        char *buf = malloc(n ? n : 1);
        if (!buf) {
            abort();
        }
        const size_t len = w_sync_build(&req, buf, n);
        if (len == 0) {
            bad += smallest != 0; /* once it fits, it always fits */
            free(buf);
            continue;
        }
        if (smallest == 0) {
            smallest = n;
        }
        w_json_t root = { buf, buf + len }, v, it = { NULL, NULL }, item;
        uint32_t count = 0;
        bad += len >= n || buf[len] != '\0' || buf[len - 1] != '}' || buf[len - 2] != ']';
        bad += memcmp(buf, full, len - 2) != 0; /* a prefix of the full body */
        if (!w_json_find(&root, "ev", &v)) {
            bad++;
        } else {
            while (w_json_next(&v, &it, &item)) {
                w_event_t want = { 0 }, got = { 0 };
                bad += !w_log_get(count, &want) || !read_event(&item, &got) || want.a != got.a ||
                       want.b != got.b || want.c != got.c || want.n_list != got.n_list;
                count++;
            }
        }
        bad += count < last_count || count > total; /* more room, never fewer events */
        last_count = count;
        free(buf);
    }
    CHECK_EQ(bad, 0);
    CHECK(smallest > 60 && smallest < 200);
    CHECK_EQ(last_count, total);
    CHECK_EQ(w_sync_build(&req, full, 0), 0);
    CHECK_EQ(w_sync_build(NULL, full, sizeof full), 0);
    CHECK_EQ(w_sync_build(&req, NULL, 100), 0);
}

static void test_bonus(void)
{
    static const char *const R =
        "{\"now\":1766189523,\"off\":-28800,\"bon\":[[3,5,\"Helped a friend\"],[4,2,\"Shared\"]]}";
    w_sync_result_t res;
    w_bonus_t b;
    char buf[2048];
    w_state_reset();
    w_state()->peanuts = 10;
    w_sync_apply(R, strlen(R), &res);
    CHECK(res.ok);
    CHECK_EQ(w_peanuts(), 17);
    CHECK_EQ(w_state()->bonus_seq, 4);
    w_sync_apply(R, strlen(R), &res); /* sent again: not given again */
    CHECK_EQ(w_peanuts(), 17);
    w_sync_req_t req = { .fw = "1" };
    CHECK(w_sync_build(&req, buf, sizeof buf) > 0);
    CHECK(strstr(buf, "\"bon\":4") != NULL);
    CHECK(strstr(buf, "\"pn\",5,15,5]") != NULL);
    CHECK(w_bonus_take(&b) && b.n == 5);
    CHECK_STR(b.why, "Helped a friend");
    CHECK(w_bonus_take(&b) && b.n == 2);
    CHECK(!w_bonus_waiting() && !w_bonus_take(&b));
    static const char *const FREE = "{\"now\":1766189523,\"bon\":[[5,0,\"30 more minutes\"]]}";
    w_sync_apply(FREE, strlen(FREE), &res);
    CHECK(w_bonus_take(&b) && b.n == 0);
    CHECK_STR(b.why, "30 more minutes");
    CHECK_EQ(w_peanuts(), 17);
    w_sync_apply(FREE, strlen(FREE), &res);
    CHECK(!w_bonus_waiting());
    /* For the games: the minutes are added once, for today. */
    static const char *const GAMES = "{\"now\":1766189523,\"bon\":[[6,0,\"30 more minutes of games\",30]]}";
    const int before = w_snake_left_s();
    w_sync_apply(GAMES, strlen(GAMES), &res);
    w_sync_apply(GAMES, strlen(GAMES), &res);
    CHECK_EQ(w_snake_left_s(), before + 1800);
    CHECK(w_bonus_take(&b) && b.n == 0 && !w_bonus_waiting());
    w_state_fresh();
    CHECK_EQ(w_peanuts(), 0);
    w_sync_apply(R, strlen(R), &res);
    CHECK_EQ(w_peanuts(), 0);
    static const char *const BAD = "{\"now\":1766189523,\"bon\":[7,[5],[6,-3,\"x\"],[70000,3,\"x\"],[7,1,\"ok\"]]}";
    w_sync_apply(BAD, strlen(BAD), &res);
    CHECK_EQ(w_peanuts(), 1);
    CHECK_EQ(w_state()->bonus_seq, 7);
    while (w_bonus_take(&b)) {
    }
    w_state_reset();
}

static void test_sync_apply(void)
{
    static char resp[4096];
    w_sync_result_t res;
    int64_t dst_at = 0;
    int32_t dst_off = 0;
    at(MON, 16, 0, 0);
    w_tick();
    CHECK(w_today_tick(101));
    w_log("sys", 1, 0, 0);
    const uint32_t first = w_log_first_seq();
    CHECK_EQ(w_log_count(), 3);

    const int n = snprintf(
        resp, sizeof resp,
        "{\"now\":1766189523,\"off\":-28800,\"dst\":[1773568800,-25200],\"ack\":%u,\n"
        " \"cfg\":%s,\"words\":%s,\n"
        " \"msgs\":[{\"id\":18,\"from\":2,\"t\":1766187600,\"s\":8,\"n\":64044},"
        "{\"id\":19,\"from\":1,\"t\":1766187700,\"s\":60,\"n\":480044}],\n"
        " \"ota\":{\"ver\":\"1.0.4\",\"n\":1843200,"
        "\"sha\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}}",
        (unsigned)(first + 2), CFG_EXAMPLE, WORDS_EXAMPLE);
    CHECK(n > 0 && (size_t)n < sizeof resp);
    memset(&res, 0xAA, sizeof res);
    w_state_clear_dirty();
    w_sync_apply(resp, (size_t)n, &res);
    CHECK(res.ok);
    CHECK(w_state_dirty());

    /* Clock and the coming change of offset. */
    CHECK_EQ(w_clock_utc(), 1766189523);
    CHECK_EQ(w_clock_off(), -28800);
    CHECK(w_clock_valid());
    CHECK(w_clock_get_dst(&dst_at, &dst_off));
    CHECK_EQ(dst_at, 1773568800);
    CHECK_EQ(dst_off, -25200);
    w_time_t t;
    w_clock_now(&t);
    CHECK_EQ(t.ymd, 20251219); /* 00:12 UTC on the 20th is still the 19th in Pacific time */
    CHECK_EQ(t.hour, 16);
    CHECK_EQ(t.min, 12);

    /* Ack: everything below it is gone. */
    CHECK_EQ(w_log_first_seq(), first + 2);
    CHECK_EQ(w_log_count(), 1);
    w_event_t e = { 0 };
    CHECK(w_log_get(0, &e) && ev_is(&e, "sys"));

    /* Config. */
    CHECK(res.cfg_changed);
    CHECK_STR(w_cfg()->rev, "a1b2c3d4");
    CHECK_EQ(w_cfg()->n_act, 2);
    CHECK_EQ(w_cfg()->n_tt, 2);
    CHECK(w_cfg_act(105) != NULL && w_cfg_act(102) == NULL);

    /* Words. */
    CHECK(res.words_changed);
    CHECK_EQ(w_words_count(), 2);
    CHECK_STR(w_state()->words_day, "2026-12-19");

    /* Messages and the update offer are handed to the platform. */
    CHECK_EQ(res.n_msgs, 2);
    CHECK_EQ(res.msgs[0].id, 18);
    CHECK_EQ(res.msgs[0].from, 2);
    CHECK_EQ(res.msgs[0].t, 1766187600);
    CHECK_EQ(res.msgs[0].s, 8);
    CHECK_EQ(res.msgs[0].n, 64044);
    CHECK_EQ(res.msgs[1].id, 19);
    CHECK_EQ(res.msgs[1].from, 1);
    CHECK_EQ(res.msgs[1].n, 480044);
    CHECK(res.ota);
    CHECK_STR(res.ota_ver, "1.0.4");
    CHECK_EQ(res.ota_size, 1843200);
    CHECK_STR(res.ota_sha, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");
    CHECK_EQ(w_state()->msg_last, 0); /* the platform raises it once a message is stored */

    /* After the change of offset passes, local time follows by itself. */
    w_clock_set(1773568800 - 1, w_clock_off());
    CHECK_EQ(w_clock_off(), -28800);
    w_clock_set(1773568800, w_clock_off());
    CHECK_EQ(w_clock_off(), -25200);

    /* The smallest response: clock and ack only. Nothing else changes, and a
     * missing "dst" clears the pending change. */
    static const char small[] = "{\"now\":1766200000,\"off\":-28800,\"ack\":0}";
    w_sync_apply(small, sizeof small - 1, &res);
    CHECK(res.ok);
    CHECK(!res.cfg_changed && !res.words_changed && !res.ota);
    CHECK_EQ(res.n_msgs, 0);
    CHECK_EQ(w_clock_utc(), 1766200000);
    CHECK(!w_clock_get_dst(&dst_at, &dst_off));
    CHECK_STR(w_cfg()->rev, "a1b2c3d4");
    CHECK_EQ(w_words_count(), 2);
    CHECK_EQ(w_log_count(), 1);

    /* A config that does not parse is ignored; the rest still applies. */
    static const char badcfg[] =
        "{\"now\":1766200100,\"off\":-25200,\"ack\":0,\"cfg\":{\"rev\":\"zz\",\"act\":[{\"id\":0}]},"
        "\"words\":{\"day\":\"2026-12-20\",\"w\":[{\"w\":\"x\",\"o\":[\"a\",\"b\"],\"a\":0}]},"
        "\"msgs\":[{\"id\":20,\"from\":2,\"t\":1,\"s\":2,\"n\":3},{\"from\":1},7,"
        "{\"id\":21},{\"id\":22},{\"id\":23},{\"id\":24},{\"id\":25}]}";
    w_sync_apply(badcfg, sizeof badcfg - 1, &res);
    CHECK(res.ok);
    CHECK(!res.cfg_changed);
    CHECK(!res.words_changed);
    CHECK_STR(w_cfg()->rev, "a1b2c3d4");
    CHECK_STR(w_state()->words_day, "2026-12-19");
    CHECK_EQ(w_clock_utc(), 1766200100);
    CHECK_EQ(w_clock_off(), -25200);
    CHECK_EQ(res.n_msgs, 5); /* at most 5, rows without an id skipped */
    CHECK_EQ(res.msgs[0].id, 20);
    CHECK_EQ(res.msgs[1].id, 21);
    CHECK_EQ(res.msgs[4].id, 24);

    /* Not a sync response: nothing is touched. */
    static const char *const junk[] = {
        "", "{}", "[]", "garbage", "{\"error\":\"nope\"}", "{\"now\":0,\"ack\":99999}",
        "{\"now\":\"soon\"}", "{\"now\":1766200200,\"ack\":99999", "{\"ack\":99999}",
    };
    for (size_t i = 0; i < sizeof junk / sizeof junk[0]; i++) {
        memset(&res, 0xAA, sizeof res);
        w_sync_apply(junk[i], strlen(junk[i]), &res);
        CHECK(!res.ok);
        CHECK(!res.cfg_changed && !res.words_changed && !res.ota && res.n_msgs == 0);
        CHECK_EQ(w_clock_utc(), 1766200100);
        CHECK_EQ(w_log_count(), 1);
    }
    w_sync_apply(NULL, 0, &res);
    CHECK(!res.ok);
    w_sync_apply(small, sizeof small - 1, NULL); /* no result wanted */
    CHECK_EQ(w_clock_utc(), 1766200000);

    /* Damaged responses never crash or overread. */
    uint32_t lcg = 99;
    for (int round = 0; round < 1500; round++) {
        char *h = exact_copy(resp, (size_t)n);
        for (int k = 0; k < 4; k++) {
            lcg = lcg * 1664525u + 1013904223u;
            const size_t pos = (lcg >> 8) % (size_t)n;
            lcg = lcg * 1664525u + 1013904223u;
            h[pos] = (char)(lcg >> 16);
        }
        lcg = lcg * 1664525u + 1013904223u;
        w_sync_apply(h, round % 3 == 0 ? (lcg >> 8) % (size_t)n : (size_t)n, &res);
        CHECK(res.n_msgs >= 0 && res.n_msgs <= 5);
        free(h);
    }
}

/* A new config while the day is under way. */
static void test_cfg_apply_tidy(void)
{
    w_state_t *st = w_state();
    w_cfg_t c;
    at(MON, 16, 0, 0);
    w_tick();
    all_musts();
    CHECK(w_today_tick(108));
    st->peanuts = 30;
    CHECK_EQ(w_ticket_buy(201), W_TKT_OK);
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);
    CHECK(w_timer_start(106));
    CHECK_EQ(st->chore_days, 1);
    CHECK_EQ(st->n_wk, 5);

    /* The Sheet drops Homework and Drawing and the YouTube ticket, and adds
     * a must-do. */
    w_cfg_defaults(&c);
    c.act[0] = c.act[9]; /* Reading moves up to slot 0 */
    c.act[5].id = 300;
    snprintf(c.act[5].name, sizeof c.act[5].name, "Feed the cat");
    c.act[5].group = W_GRP_MUST;
    c.act[5].kind = W_KIND_TICK;
    c.act[5].minutes = 0;
    c.n_act = 9;
    c.rew[0] = c.rew[4];
    c.n_rew = 4;
    snprintf(c.rev, sizeof c.rev, "new");
    w_state_clear_dirty();
    use_cfg(&c);
    CHECK(w_state_dirty());
    CHECK_STR(w_cfg()->rev, "new");
    CHECK_EQ(st->n_done, 4); /* Homework's entry is gone */
    CHECK(!w_today_is_done(101));
    CHECK(w_today_is_done(102) && w_today_is_done(108));
    CHECK_EQ(st->n_wk, 4);
    CHECK_EQ(st->n_tkt, 1); /* the YouTube ticket's count went with it */
    CHECK_EQ(st->tkt[0].id, 205);
    CHECK_EQ(w_timer()->active, 0); /* its activity is gone */
    CHECK_EQ(st->peanuts, 22);      /* peanuts are hers */
    /* The new must-do reopens the day. */
    CHECK_EQ(w_today_must_total(), 4);
    CHECK_EQ(w_today_must_done(), 3);
    CHECK_EQ(st->chore_days, 0);
    CHECK_EQ(st->chore_day_counted, 0);
    CHECK(w_today_tick(300));
    CHECK_EQ(st->chore_days, 1);

    /* A reminder half way through keeps its place when the list shifts. */
    fresh();
    at(MON, 16, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    w_remind_answer(2);
    w_cfg_defaults(&c);
    for (int i = c.n_act; i > 0; i--) {
        c.act[i] = c.act[i - 1];
    }
    c.act[0].id = 400;
    snprintf(c.act[0].name, sizeof c.act[0].name, "Water the plants");
    c.act[0].remind_at = 16 * 60 + 58; /* new, 2 minutes ago: it fires */
    c.n_act++;
    use_cfg(&c);
    at(MON, 17, 0, 30);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 400);
    w_remind_answer(1);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0); /* piano's first buzz is not repeated */
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 105 &&
          w_remind_current()->second && w_remind_current()->slot == 5);
    w_remind_answer(3);
    at(MON, 17, 20, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);

    /* A reminder moved to a later time starts over. */
    c.act[5].remind_at = 17 * 60 + 25;
    use_cfg(&c);
    at(MON, 17, 25, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 105 &&
          !w_remind_current()->second);

    /* The card on show goes when its activity does. */
    w_cfg_defaults(&c);
    c.n_act = 4;
    use_cfg(&c);
    CHECK(w_remind_current() == NULL);
}

/* The platform restores a saved config and a saved state at boot, in either
 * order. Either way the day's progress and the reminder stages survive. */
static void test_restore_orders(void)
{
    static uint8_t blob[W_STATE_BLOB_SIZE];
    w_cfg_t saved, defaults;
    w_cfg_defaults(&defaults);
    CHECK(w_cfg_parse(CFG_EXAMPLE, sizeof CFG_EXAMPLE - 1, &saved));
    /* Give the saved config a second reminder so slots matter. */
    saved.act[0].remind_at = 16 * 60 + 30;

    for (int order = 0; order < 2; order++) {
        fresh();
        use_cfg(&saved);
        at(MON, 16, 0, 0);
        w_tick();
        at(MON, 16, 30, 0);
        CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER); /* Homework */
        w_remind_answer(1);
        at(MON, 17, 0, 0);
        CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER); /* Piano */
        w_remind_answer(2);                                  /* second buzz at 17:10 */
        CHECK(w_today_tick(101));
        CHECK_EQ(w_state_save(blob, sizeof blob), sizeof blob);

        /* "Reboot": the built-in config and a blank state. */
        use_cfg(&defaults);
        w_state_reset();
        at(MON, 17, 5, 0);
        if (order == 0) {
            CHECK(w_state_load(blob, sizeof blob));
            use_cfg(&saved);
        } else {
            use_cfg(&saved);
            CHECK(w_state_load(blob, sizeof blob));
        }
        CHECK(w_today_is_done(101));
        CHECK_EQ(w_peanuts(), 1);
        CHECK_EQ(w_tick() & W_DUE_REMINDER, 0); /* nothing fires again */
        at(MON, 17, 10, 0);
        CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
        CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 105 &&
              w_remind_current()->second);
        w_remind_answer(3);
        at(MON, 17, 25, 0);
        CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    }
}

/* Field by field: the structs have padding, which holds anything. */
static bool cfg_same(const w_cfg_t *x, const w_cfg_t *y)
{
    bool same = strcmp(x->rev, y->rev) == 0 && x->n_act == y->n_act && x->n_rew == y->n_rew &&
                x->n_tt == y->n_tt && x->n_cd == y->n_cd;
    for (int i = 0; same && i < x->n_act; i++) {
        const w_act_t *p = &x->act[i], *q = &y->act[i];
        same = p->id == q->id && strcmp(p->name, q->name) == 0 && p->group == q->group &&
               p->kind == q->kind && p->minutes == q->minutes && p->days == q->days &&
               p->remind_at == q->remind_at && p->weekly == q->weekly;
    }
    for (int i = 0; same && i < x->n_rew; i++) {
        const w_rew_t *p = &x->rew[i], *q = &y->rew[i];
        same = p->id == q->id && strcmp(p->name, q->name) == 0 && p->peanuts == q->peanuts &&
               p->weekend_only == q->weekend_only && p->max_week == q->max_week &&
               p->snake_min == q->snake_min;
    }
    for (int i = 0; same && i < x->n_tt; i++) {
        const w_tt_t *p = &x->tt[i], *q = &y->tt[i];
        same = p->day == q->day && p->start == q->start && strcmp(p->name, q->name) == 0;
    }
    for (int i = 0; same && i < x->n_cd; i++) {
        const w_cd_t *p = &x->cd[i], *q = &y->cd[i];
        same = p->ymd == q->ymd && strcmp(p->name, q->name) == 0;
    }
    const w_set_t *p = &x->set, *q = &y->set;
    return same && p->qs_start == q->qs_start && p->qs_end == q->qs_end && p->qs_days == q->qs_days &&
           p->qb_start == q->qb_start && p->qb_end == q->qb_end && p->wake == q->wake &&
           p->bed == q->bed && p->deadline == q->deadline && p->rest_days == q->rest_days &&
           p->brightness == q->brightness && p->screen_s == q->screen_s &&
           p->snake_min == q->snake_min && p->math_level == q->math_level;
}

/* The config goes from text straight into the one in use, with nothing in
 * between: the same result as parse + apply, and a bad text changes nothing. */
static void test_cfg_set_json(void)
{
    static w_cfg_t want, before;
    w_state_t *st = w_state();
    fresh();
    at(MON, 16, 0, 0);
    w_tick();
    all_musts();
    CHECK(w_today_tick(108));
    st->peanuts = 30;
    CHECK_EQ(w_ticket_buy(201), W_TKT_OK);
    CHECK_EQ(w_ticket_buy(205), W_TKT_OK);
    CHECK(w_today_is_done(101) && w_today_is_done(102));
    const int n_done = st->n_done;
    before = *w_cfg();

    /* Refused: every cut of a good config, and ones with a bad row. */
    w_state_clear_dirty();
    CHECK(!w_cfg_set_json(NULL, 0));
    CHECK(!w_cfg_set_json("", 0));
    for (size_t len = 0; len + 1 < sizeof CFG_EXAMPLE; len++) {
        char *h = exact_copy(CFG_EXAMPLE, len);
        CHECK(!w_cfg_set_json(h, len));
        free(h);
    }
    static const char *const bad[] = {
        "[]",
        "{}",
        "{\"rev\":7}",
        "{\"rev\":\"x\",\"act\":{}}",
        "{\"rev\":\"x\",\"act\":[{\"id\":0,\"n\":\"a\"}]}",
        "{\"rev\":\"x\",\"act\":[{\"id\":5,\"n\":\"a\"},{\"id\":6}]}",
        "{\"rev\":\"x\",\"act\":[{\"id\":5,\"n\":\"a\"}],\"rew\":[{\"id\":70000,\"n\":\"b\"}]}",
        "{\"rev\":\"x\",\"act\":[{\"id\":5,\"n\":\"a\"}],\"tt\":7}",
        "{\"rev\":\"x\",\"act\":[{\"id\":5,\"n\":\"a\"}],\"set\":[]}",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!w_cfg_set_json(bad[i], strlen(bad[i])));
    }
    CHECK(cfg_same(&before, w_cfg()));
    CHECK(!w_state_dirty());
    CHECK_EQ(st->n_done, n_done);
    CHECK_EQ(st->n_tkt, 2);

    /* Taken: the same config w_cfg_parse() gives, and the state tidied. */
    CHECK(w_cfg_parse(CFG_EXAMPLE, sizeof CFG_EXAMPLE - 1, &want));
    char *h = exact_copy(CFG_EXAMPLE, sizeof CFG_EXAMPLE - 1);
    CHECK(w_cfg_set_json(h, sizeof CFG_EXAMPLE - 1));
    free(h);
    CHECK(w_state_dirty());
    CHECK(cfg_same(&want, w_cfg()));
    CHECK_STR(w_cfg()->rev, "a1b2c3d4");
    CHECK_EQ(w_cfg()->n_act, 2);
    CHECK_EQ(st->n_done, 1); /* only Homework is still on the list */
    CHECK(w_today_is_done(101));
    CHECK(!w_today_is_done(102));
    CHECK_EQ(st->n_tkt, 2); /* both rewards are still there */
    CHECK(w_cfg_act(105) != NULL && w_cfg_act(102) == NULL);
    /* Then the Sheet drops the Snake ticket. */
    static const char one_rew[] =
        "{\"rev\":\"r2\",\"act\":[{\"id\":101,\"n\":\"Homework\"}],"
        "\"rew\":[{\"id\":201,\"n\":\"20 min YouTube\",\"p\":5}]}";
    CHECK(w_cfg_set_json(one_rew, sizeof one_rew - 1));
    CHECK_STR(w_cfg()->rev, "r2");
    CHECK_EQ(st->n_tkt, 1);
    CHECK_EQ(st->tkt[0].id, 201);
    CHECK(w_cfg_parse(one_rew, sizeof one_rew - 1, &want));

    /* Applying the config in use to itself is harmless. */
    w_cfg_apply(w_cfg());
    CHECK(cfg_same(&want, w_cfg()));
    CHECK_EQ(st->n_done, 1);

    /* A reminder half way through follows its activity, as with apply. */
    fresh();
    at(MON, 16, 0, 0);
    w_tick();
    at(MON, 17, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER); /* Piano, slot 4 by default */
    w_remind_answer(2);
    CHECK(w_cfg_set_json(CFG_EXAMPLE, sizeof CFG_EXAMPLE - 1)); /* Piano is now slot 1 */
    at(MON, 17, 5, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, 0);
    at(MON, 17, 10, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK(w_remind_current() != NULL && w_remind_current()->act_id == 105 &&
          w_remind_current()->second && w_remind_current()->slot == 1);
    w_remind_answer(3);
}

/* ---- words --------------------------------------------------------------- */

static void test_words(void)
{
    w_event_t e = { 0 };
    CHECK_EQ(w_words_count(), 2); /* left by an earlier test or not: see below */
    CHECK(w_words_parse(WORDS_EXAMPLE, sizeof WORDS_EXAMPLE - 1));
    CHECK_EQ(w_words_count(), 2);
    CHECK_STR(w_state()->words_day, "2026-12-19");
    const w_word_t *w = w_word(0);
    CHECK(w != NULL);
    if (!w) {
        return;
    }
    CHECK_STR(w->lang, "ta");
    CHECK_STR(w->word, "\xE0\xAE\xAA\xE0\xAE\xB1\xE0\xAE\xB5\xE0\xAF\x88"); /* paravai */
    CHECK_EQ(strlen(w->word), 12);
    CHECK_STR(w->roman, "paravai");
    CHECK_STR(w->img, "ta-3fa2c1.a8");
    CHECK_EQ(w->iw, 300);
    CHECK_EQ(w->ih, 96);
    CHECK_STR(w->opt[0], "Bird");
    CHECK_STR(w->opt[1], "Tree");
    CHECK_STR(w->opt[2], "River");
    CHECK_EQ(w->answer, 0);
    w = w_word(1);
    CHECK(w != NULL);
    if (!w) {
        return;
    }
    CHECK_STR(w->lang, "en");
    CHECK_STR(w->word, "curious");
    CHECK_STR(w->roman, "");
    CHECK_STR(w->img, "");
    CHECK_EQ(w->iw, 0);
    CHECK_STR(w->opt[0], "Wanting to know more");
    CHECK_STR(w->opt[2], "Full of food");
    CHECK(w_word(2) == NULL);
    CHECK(w_word(-1) == NULL);

    /* The same Tamil word sent as \u escapes, with an emoji as a pair. */
    static const char escaped[] =
        "{\"day\":\"2026-12-20\",\"w\":[{\"l\":\"ta\",\"w\":\"\\u0BAA\\u0BB1\\u0bb5\\u0BC8\","
        "\"r\":\"paravai\",\"o\":[\"Bird \\uD83D\\uDC26\",\"Tr\\u00e9e\",\"\\\"River\\\"\"],\"a\":2}]}";
    w_state_clear_dirty();
    CHECK(w_words_parse(escaped, sizeof escaped - 1));
    CHECK(w_state_dirty());
    CHECK_EQ(w_words_count(), 1);
    CHECK_STR(w_state()->words_day, "2026-12-20");
    w = w_word(0);
    CHECK(w != NULL);
    if (!w) {
        return;
    }
    CHECK_STR(w->word, "\xE0\xAE\xAA\xE0\xAE\xB1\xE0\xAE\xB5\xE0\xAF\x88");
    CHECK_STR(w->opt[0], "Bird \xF0\x9F\x90\xA6");
    CHECK_STR(w->opt[1], "Tr\xC3\xA9" "e");
    CHECK_STR(w->opt[2], "\"River\"");
    CHECK_EQ(w->answer, 2);

    /* A long Tamil text is cut between letters, never inside one. */
    static char longw[512];
    size_t n = 0;
    n += (size_t)snprintf(longw + n, sizeof longw - n, "{\"day\":\"d\",\"w\":[{\"w\":\"a");
    for (int i = 0; i < 40; i++) {
        n += (size_t)snprintf(longw + n, sizeof longw - n, "\xE0\xAE\xAA");
    }
    n += (size_t)snprintf(longw + n, sizeof longw - n, "\",\"o\":[\"1\",\"2\",\"3\"],\"a\":1}]}");
    CHECK(w_words_parse(longw, n));
    w = w_word(0);
    CHECK(w != NULL);
    if (!w) {
        return;
    }
    CHECK_EQ(strlen(w->word), 61); /* 'a' and 20 whole letters of 3 bytes in 63 */
    CHECK_EQ((unsigned char)w->word[58], 0xE0);
    CHECK_EQ((unsigned char)w->word[60], 0xAA);
    CHECK_STR(w->lang, "en"); /* no language given */

    /* Malformed sets are refused and the words in hand stay. */
    CHECK(w_words_parse(WORDS_EXAMPLE, sizeof WORDS_EXAMPLE - 1));
    static const char *const bad[] = {
        "",
        "{}",
        "{\"day\":\"x\"}",
        "{\"w\":[]}",
        "{\"day\":\"x\",\"w\":{}}",
        "{\"day\":\"x\",\"w\":[{\"w\":\"a\",\"o\":[\"1\",\"2\"],\"a\":0}]}",       /* two meanings */
        "{\"day\":\"x\",\"w\":[{\"w\":\"a\",\"o\":[\"1\",\"2\",\"3\"],\"a\":3}]}", /* no such answer */
        "{\"day\":\"x\",\"w\":[{\"w\":\"a\",\"o\":[\"1\",\"2\",\"3\"]}]}",
        "{\"day\":\"x\",\"w\":[{\"o\":[\"1\",\"2\",\"3\"],\"a\":0}]}",
        "{\"day\":\"x\",\"w\":[{\"w\":\"a\",\"o\":[\"1\",2,\"3\"],\"a\":0}]}",
        "{\"day\":\"x\",\"w\":[{\"w\":\"a\",\"o\":[\"1\",\"2\",\"3\"],\"a\":0}",
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        CHECK(!w_words_parse(bad[i], strlen(bad[i])));
    }
    for (size_t len = 0; len + 1 < sizeof WORDS_EXAMPLE; len++) {
        char *h = exact_copy(WORDS_EXAMPLE, len);
        CHECK(!w_words_parse(h, len));
        free(h);
    }
    CHECK_EQ(w_words_count(), 2);
    CHECK_STR(w_state()->words_day, "2026-12-19");
    CHECK(w_word(0) != NULL && strcmp(w_word(0)->roman, "paravai") == 0);

    /* More words than the watch shows: the first two. */
    static const char three[] =
        "{\"day\":\"d3\",\"w\":[{\"w\":\"a\",\"o\":[\"1\",\"2\",\"3\"],\"a\":0},"
        "{\"w\":\"b\",\"o\":[\"1\",\"2\",\"3\"],\"a\":1},{\"w\":\"c\",\"o\":[\"1\",\"2\",\"3\"],\"a\":2}]}";
    CHECK(w_words_parse(three, sizeof three - 1));
    CHECK_EQ(w_words_count(), W_MAX_WORDS);
    CHECK(w_word(1) != NULL && strcmp(w_word(1)->word, "b") == 0);

    at(MON, 16, 0, 0);
    drop_log();
    w_word_answered(1, true);
    w_word_answered(0, false);
    CHECK(ev_nth("wrd", 0, &e) && e.a == 1 && e.b == 1);
    CHECK(ev_nth("wrd", 1, &e) && e.a == 0 && e.b == 0);
}

/* ---- steps and sleep ----------------------------------------------------- */

/* One second-long beat of walking, n samples at 21 a second: up and down by
 * swing thousandths of g around 1 g, hz tenths of a step a second. */
static int walk(int n, int swing, int hz10)
{
    static const int SINE[16] = { 0, 38, 71, 92, 100, 92, 71, 38, 0, -38, -71, -92, -100, -92, -71, -38 };
    int steps = 0;
    for (int i = 0; i < n; i++) {
        const int phase = (i * 48 * hz10 * 16 / 10000) % 16;
        steps += w_pedo_sample(0, 600, -(800 + swing * SINE[phase] / 200), 48);
    }
    return steps;
}

static void test_pedo(void)
{
    w_pedo_reset();
    CHECK_EQ(walk(21 * 60, 0, 20), 0); /* still */
    int n = walk(21 * 60, 400, 20);    /* a minute at 2 steps a second */
    CHECK(n >= 114 && n <= 122);
    w_pedo_reset();
    n = walk(21 * 60, 900, 30); /* running */
    CHECK(n >= 168 && n <= 184);
    w_pedo_reset();
    CHECK_EQ(walk(21 * 60, 50, 20), 0); /* too small */
    CHECK_EQ(walk(21 * 60, 600, 5), 0); /* rocking slowly: no beat */
    /* Three waves, then nothing, again and again. */
    w_pedo_reset();
    n = 0;
    for (int i = 0; i < 20; i++) {
        n += walk(32, 600, 20);
        n += walk(63, 0, 20);
    }
    CHECK_EQ(n, 0);
    /* Fetched in pieces it is the same walk; the first steps are not lost. */
    w_pedo_reset();
    CHECK_EQ(walk(63, 600, 20), 0);
    CHECK(walk(42, 600, 20) >= 8);
    /* The most the chip can say, and more, stays in range. */
    for (int i = 0; i < 100; i++) {
        w_pedo_sample(i % 2 ? 2000000000 : -2000000000, -2000000000, 2000000000, 48);
    }
    w_pedo_reset();
}

static void test_steps(void)
{
    w_state_t *st = w_state();
    w_event_t e = { 0 };
    at(MON, 9, 0, 0);
    w_tick();
    w_state_clear_dirty();
    w_steps_report(0);
    CHECK(!w_state_dirty()); /* no change, no write */
    w_steps_report(100);
    CHECK(w_state_dirty());
    CHECK_EQ(st->steps, 100);
    w_steps_report(250);
    CHECK_EQ(st->steps, 250);
    w_steps_report(250);
    CHECK_EQ(st->steps, 250);
    w_steps_report(30); /* the chip restarted from 0 */
    CHECK_EQ(st->steps, 280);
    w_steps_report(45);
    CHECK_EQ(st->steps, 295);

    /* Active minutes: 60 steps or more in a minute. */
    w_steps_minute(59);
    CHECK_EQ(st->active_min, 0);
    at(MON, 9, 1, 0);
    w_steps_minute(60);
    CHECK_EQ(st->active_min, 1);
    at(MON, 9, 2, 0);
    w_steps_minute(140);
    CHECK_EQ(st->active_min, 2);
    /* After a sleep the steps of the whole stretch come at once: an
     * estimate, never more minutes than passed. */
    at(MON, 9, 32, 0);
    w_steps_minute(600);
    CHECK_EQ(st->active_min, 8);
    at(MON, 9, 35, 0);
    w_steps_minute(5000);
    CHECK_EQ(st->active_min, 11);
    at(MON, 9, 50, 0);
    w_steps_minute(20);
    CHECK_EQ(st->active_min, 11);

    /* On the hour: "stp" with the steps and active minutes since the last. */
    drop_log();
    at(MON, 10, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_HOUR, W_DUE_HOUR);
    w_steps_log_hour();
    CHECK(ev_nth("stp", 0, &e) && e.a == 295 && e.b == 11);
    w_steps_report(445);
    at(MON, 11, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_HOUR, W_DUE_HOUR);
    w_steps_log_hour();
    CHECK(ev_nth("stp", 1, &e) && e.a == 400 && e.b == 0);
    CHECK_EQ(st->steps, 695);
    /* An hour with nothing in it is not logged. */
    at(MON, 12, 0, 0);
    w_tick();
    w_steps_log_hour();
    CHECK_EQ(ev_count("stp"), 2);

    /* Several hours asleep: one "new hour". */
    at(MON, 15, 0, 0);
    CHECK_EQ(w_tick() & W_DUE_HOUR, W_DUE_HOUR);
    CHECK_EQ(w_tick() & W_DUE_HOUR, 0);

    /* Midnight: the last hour is logged before today's count is cleared, and
     * the chip's own count carries on. */
    w_steps_report(545);
    at(TUE, 0, 0, 2);
    w_tick();
    CHECK(ev_nth("stp", 2, &e) && e.a == 100);
    CHECK_EQ(st->steps, 0);
    w_steps_log_hour();
    CHECK_EQ(ev_count("stp"), 3);
    w_steps_report(565);
    CHECK_EQ(st->steps, 20);

    /* Health targets start on the 14th day of logging. */
    CHECK_EQ(st->first_day, MON);
    CHECK(!w_health_targets_on());
    at(20261226, 12, 0, 0); /* day 13 */
    CHECK(!w_health_targets_on());
    at(20261227, 0, 0, 0); /* day 14 */
    CHECK(w_health_targets_on());
    fresh();
    at(MON, 9, 0, 0);
    CHECK(!w_health_targets_on()); /* nothing logged yet */
}

static void test_sleep(void)
{
    w_state_t *st = w_state();
    w_event_t e = { 0 };
    /* Hourly reports through the night: she moves until 21:00, lies still
     * until a stir at 2:00, then is still again until morning. */
    at(MON, 20, 0, 0);
    w_tick();
    w_remind_answer(3); /* the bedtime card */
    w_sleep_report(true);
    at(MON, 21, 0, 0);
    w_sleep_report(true);
    for (int h = 22; h < 24; h++) {
        at(MON, h, 0, 0);
        w_tick();
        w_sleep_report(false);
    }
    for (int h = 0; h <= 6; h++) {
        at(TUE, h, 0, 0);
        w_tick();
        w_sleep_report(h == 3); /* moved some time between 2:00 and 3:00 */
    }
    CHECK_EQ(ev_count("slp"), 0); /* not before the wake-up alarm */
    CHECK_EQ(st->sleep_start, 0);
    drop_log();
    at(TUE, 6, 30, 0);
    CHECK_EQ(w_tick() & W_DUE_REMINDER, W_DUE_REMINDER);
    CHECK_EQ(ev_count("slp"), 1);
    CHECK(ev_nth("slp", 0, &e));
    /* The longest still stretch: 21:00 to 2:00 (five hours) beats 3:00 to 6:00. */
    CHECK_EQ(e.a, w_time_to_epoch(MON, 21 * 60, OFF));
    CHECK_EQ(e.b, w_time_to_epoch(TUE, 2 * 60, OFF));
    CHECK_EQ(st->sleep_start, (uint32_t)e.a);
    CHECK_EQ(st->sleep_end, (uint32_t)e.b);
    w_remind_answer(1);
    at(TUE, 7, 0, 0);
    w_tick();
    CHECK_EQ(ev_count("slp"), 1); /* once */

    /* Both alarms off, as in her Sheet: logged when the quiet hours end. */
    fresh();
    w_cfg_t c;
    w_cfg_defaults(&c);
    c.set.wake = -1;
    c.set.bed = -1;
    use_cfg(&c);
    at(MON, 21, 0, 0);
    w_tick();
    w_sleep_report(true);
    for (int h = 22; h < 30; h++) {
        at(h < 24 ? MON : TUE, h % 24, 0, 0);
        w_tick();
        w_sleep_report(false);
    }
    CHECK_EQ(ev_count("slp"), 0);
    at(TUE, 6, 30, 0);
    w_tick();
    CHECK(ev_nth("slp", 0, &e));
    CHECK_EQ(e.a, w_time_to_epoch(MON, 21 * 60, OFF));
    CHECK_EQ(e.b, w_time_to_epoch(TUE, 5 * 60, OFF));

    /* The quiet hours taken out of the Sheet meanwhile: logged at 9:00. */
    fresh();
    c.set.qb_start = -1;
    c.set.qb_end = -1;
    use_cfg(&c);
    at(MON, 21, 0, 0);
    w_tick();
    w_sleep_report(true);
    for (int h = 22; h < 24; h++) {
        at(MON, h, 0, 0);
        w_sleep_report(false);
    }
    for (int h = 0; h <= 7; h++) {
        at(TUE, h, 0, 0);
        w_sleep_report(false);
    }
    at(TUE, 8, 0, 0);
    w_tick();
    CHECK_EQ(ev_count("slp"), 0);
    at(TUE, 9, 0, 0);
    w_tick();
    CHECK(ev_nth("slp", 0, &e));
    CHECK_EQ(e.a, w_time_to_epoch(MON, 21 * 60, OFF));
    CHECK_EQ(e.b, w_time_to_epoch(TUE, 7 * 60, OFF));

    /* No still stretch at all: nothing to log. */
    fresh();
    at(MON, 22, 0, 0);
    w_tick();
    w_sleep_report(true);
    at(MON, 23, 0, 0);
    w_sleep_report(true);
    at(TUE, 6, 30, 0);
    w_tick();
    CHECK_EQ(ev_count("slp"), 0);
}

/* ---- timetable and countdowns ------------------------------------------- */

static void test_timetable_countdowns(void)
{
    static const char json[] =
        "{\"rev\":\"t\",\"tt\":[[1,535,\"Morning meeting\"],[1,570,\"Math\"],[1,720,\"Lunch\"],"
        "[3,540,\"Art\"],[7,600,\"Swim club\"]],"
        "\"cd\":[[\"Winter break\",20261219],[\"Your birthday\",20270501],[\"Today!\",20261214],"
        "[\"Long ago\",20200101]]}";
    w_cfg_t c;
    const w_tt_t *rows[8];
    int now = 5, days = -1;
    char name[W_NAME_LEN];
    CHECK(w_cfg_parse(json, sizeof json - 1, &c));
    use_cfg(&c);

    CHECK_EQ(w_timetable_today(rows, 8, &now), 0); /* no clock */
    CHECK_EQ(now, -1);
    CHECK(!w_countdown_next(name, sizeof name, &days));

    at(MON, 8, 0, 0);
    CHECK_EQ(w_timetable_today(rows, 8, &now), 3);
    CHECK_EQ(now, -1); /* nothing has started */
    CHECK_STR(rows[0]->name, "Morning meeting");
    CHECK_EQ(rows[0]->start, 535);
    CHECK_STR(rows[1]->name, "Math");
    CHECK_STR(rows[2]->name, "Lunch");
    at(MON, 8, 55, 0);
    CHECK_EQ(w_timetable_today(rows, 8, &now), 3);
    CHECK_EQ(now, 0);
    at(MON, 9, 29, 59);
    w_timetable_today(rows, 8, &now);
    CHECK_EQ(now, 0);
    at(MON, 9, 30, 0);
    w_timetable_today(rows, 8, &now);
    CHECK_EQ(now, 1);
    at(MON, 14, 0, 0);
    w_timetable_today(rows, 8, &now);
    CHECK_EQ(now, 2);
    at(MON, 14, 1, 0); /* two hours after the last row began, nothing is in progress */
    CHECK_EQ(w_timetable_today(rows, 8, &now), 3);
    CHECK_EQ(now, -1);
    at(MON, 14, 0, 0);
    CHECK_EQ(w_timetable_today(rows, 2, &now), 2); /* no more than asked for */
    CHECK_EQ(w_timetable_today(rows, 8, NULL), 3);
    at(TUE, 10, 0, 0);
    CHECK_EQ(w_timetable_today(rows, 8, &now), 0);
    CHECK_EQ(now, -1);
    at(WED, 10, 0, 0);
    CHECK_EQ(w_timetable_today(rows, 8, &now), 1);
    CHECK_STR(rows[0]->name, "Art");
    CHECK_EQ(now, 0);
    at(SUN, 9, 0, 0);
    CHECK_EQ(w_timetable_today(rows, 8, &now), 1);
    CHECK_STR(rows[0]->name, "Swim club");
    CHECK_EQ(now, -1);

    /* The nearest countdown still to come; today counts as 0 days. */
    at(MON, 10, 0, 0);
    CHECK(w_countdown_next(name, sizeof name, &days));
    CHECK_STR(name, "Today!");
    CHECK_EQ(days, 0);
    at(TUE, 10, 0, 0);
    CHECK(w_countdown_next(name, sizeof name, &days));
    CHECK_STR(name, "Winter break");
    CHECK_EQ(days, 4);
    at(SUN, 10, 0, 0);
    CHECK(w_countdown_next(name, sizeof name, &days));
    CHECK_STR(name, "Your birthday");
    CHECK_EQ(days, 132);
    at(20270501, 23, 59, 0);
    CHECK(w_countdown_next(name, sizeof name, &days));
    CHECK_EQ(days, 0);
    at(20270502, 0, 0, 0);
    CHECK(!w_countdown_next(name, sizeof name, &days));
    /* A short buffer gets a cut name. */
    char tiny[6];
    at(TUE, 10, 0, 0);
    CHECK(w_countdown_next(tiny, sizeof tiny, &days));
    CHECK_STR(tiny, "Winte");
}

/* ---- random -------------------------------------------------------------- */

static void test_rand(void)
{
    w_rand_seed(1);
    const uint32_t a = w_rand(), b = w_rand();
    CHECK(a != b);
    w_rand_seed(1);
    CHECK_EQ(w_rand(), a); /* the same seed, the same numbers */
    CHECK_EQ(w_rand(), b);
    w_rand_seed(2);
    CHECK(w_rand() != a);
    w_rand_seed(0); /* zero would stick: it is replaced */
    CHECK(w_rand() != 0);
    CHECK(w_rand() != 0);
    /* It lives in the state, so it survives a save. */
    CHECK_EQ(w_state()->rng != 0, 1);
    /* Drawing numbers alone does not ask for a flash write. */
    w_state_clear_dirty();
    (void)w_rand();
    CHECK(!w_state_dirty());
    /* Every bit takes both values over a few draws. */
    uint32_t ones = 0, zeros = 0;
    for (int i = 0; i < 200; i++) {
        const uint32_t v = w_rand();
        ones |= v;
        zeros |= ~v;
    }
    CHECK_EQ(ones, 0xFFFFFFFFu);
    CHECK_EQ(zeros, 0xFFFFFFFFu);
}

/* ---- runner -------------------------------------------------------------- */

static void run(const char *name, void (*fn)(void))
{
    const int before = g_failed_checks;
    g_test = name;
    fresh();
    fn();
    g_tests++;
    if (g_failed_checks != before) {
        g_failed_tests++;
        printf("not ok  %s\n", name);
    } else {
        printf("ok      %s\n", name);
    }
}

#define RUN(fn) run(#fn, fn)

static void test_egg_treat(void)
{
    static const char CFG[] =
        "{\"rev\":\"egg\",\"act\":[{\"id\":1,\"n\":\"Room\",\"g\":0}],"
        "\"egg\":[{\"id\":11,\"n\":\"Chocolate\"},{\"id\":12,\"n\":\"10 minutes of games\",\"fx\":10}]}";
    fresh();
    CHECK(w_cfg_set_json(CFG, sizeof CFG - 1));
    CHECK_EQ(w_cfg()->n_treat, 2);
    w_state_t *st = w_state();
    w_event_t e;
    int got[4];
    static const uint32_t DAYS[4] = {20261227, 20270103, 20270110, 20270117}; /* over a year's end */
    for (int i = 0; i < 4; i++) {
        at(DAYS[i], 10, 0, 0);
        w_tick();
        CHECK(w_quest_treat() == NULL);
        st->chore_days = 6;
        drop_log();
        const int before = st->snake_bonus_s;
        CHECK(w_quest_hatch() >= 0);
        const w_treat_t *t = w_quest_treat();
        CHECK(t != NULL);
        got[i] = t ? t->id : 0;
        CHECK_EQ(st->snake_bonus_s - before, got[i] == 12 ? 600 : 0);
        CHECK(ev_nth("egg", 0, &e) && e.c == got[i]);
        CHECK(w_log_urgent()); /* the parents hear of it at once */
        if (i) {
            CHECK(got[i] != got[i - 1]);
        }
    }
    /* The list got shorter after the egg: no treat, and nothing read past the end. */
    st->egg_hatched = 9;
    CHECK(w_quest_treat() == NULL);
    CHECK(!w_cfg_set_json("{\"rev\":\"x\",\"egg\":[{\"n\":\"No id\"}]}", 32));
}

int main(void)
{
    /* The words test's first line needs words in hand whatever ran before. */
    (void)w_words_parse(WORDS_EXAMPLE, sizeof WORDS_EXAMPLE - 1);

    RUN(test_time_known);
    RUN(test_time_iso_weeks);
    RUN(test_time_against_libc);
    RUN(test_fmt_clock);
    RUN(test_clock);
    RUN(test_json_reader);
    RUN(test_json_strings);
    RUN(test_json_limits);
    RUN(test_cfg_defaults);
    RUN(test_cfg_parse_example);
    RUN(test_cfg_parse_malformed);
    RUN(test_cfg_parse_oversized);
    RUN(test_today_by_weekday);
    RUN(test_tick_untick_peanuts);
    RUN(test_chore_days);
    RUN(test_timer);
    RUN(test_tickets);
    RUN(test_feed_jay);
    RUN(test_quest);
    RUN(test_reminder_first_and_second);
    RUN(test_reminder_start);
    RUN(test_reminder_late_wake);
    RUN(test_reminder_quiet_and_alarms);
    RUN(test_reminder_two_together);
    RUN(test_reminder_next_up);
    RUN(test_deadline);
    RUN(test_rollover);
    RUN(test_modes);
    RUN(test_next_wake);
    RUN(test_snake_game);
    RUN(test_snake_allowance);
    RUN(test_math_questions);
    RUN(test_math_levels);
    RUN(test_start_fresh);
    RUN(test_maze_made);
    RUN(test_maze_ball);
    RUN(test_maze_can_be_finished);
    RUN(test_log_ring);
    RUN(test_log_save_load);
    RUN(test_state_save_load);
    RUN(test_sync_build);
    RUN(test_sync_build_small_buffers);
    RUN(test_bonus);
    RUN(test_egg_treat);
    RUN(test_sync_apply);
    RUN(test_cfg_apply_tidy);
    RUN(test_restore_orders);
    RUN(test_cfg_set_json);
    RUN(test_words);
    RUN(test_pedo);
    RUN(test_steps);
    RUN(test_sleep);
    RUN(test_timetable_countdowns);
    RUN(test_rand);

    printf("\n%d tests, %d failed; %d checks, %d failed\n", g_tests, g_failed_tests, g_checks,
           g_failed_checks);
    printf("sizeof: w_cfg_t %zu, w_state_t %zu, state blob %zu, log ring %d x 20 = %d bytes, "
           "log blob max %d\n",
           sizeof(w_cfg_t), sizeof(w_state_t), (size_t)W_STATE_BLOB_SIZE, W_LOG_CAP, W_LOG_CAP * 20,
           W_LOG_BLOB_MAX);
    return g_failed_checks ? 1 : 0;
}

/* SPDX-License-Identifier: Apache-2.0 */
/* Civil time without time.h: days and dates (proleptic Gregorian), ISO weeks,
 * and the model's clock. */
#include "w_priv.h"

/* Days from 1970-01-01 to y-m-d. */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = y - era * 400;                                  /* 0 .. 399 */
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; /* 0 .. 365 */
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;          /* 0 .. 146096 */
    return (int64_t)era * 146097 + doe - 719468;
}

static void civil_from_days(int64_t z, int *y, int *m, int *d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int doe = (int)(z - era * 146097);
    const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp < 10 ? mp + 3 : mp - 9;
    *y = yoe + (int)era * 400 + (*m <= 2);
}

static int64_t days_of_ymd(uint32_t ymd)
{
    return days_from_civil((int)(ymd / 10000u), (int)((ymd / 100u) % 100u), (int)(ymd % 100u));
}

void w_time_from_epoch(int64_t utc, int32_t off_s, w_time_t *out)
{
    const int64_t local = utc + off_s;
    int64_t days = local / 86400;
    int sod = (int)(local % 86400);
    if (sod < 0) {
        sod += 86400;
        days--;
    }
    civil_from_days(days, &out->year, &out->month, &out->day);
    out->hour = sod / 3600;
    out->min = (sod / 60) % 60;
    out->sec = sod % 60;
    out->minute_of_day = sod / 60;
    /* 1970-01-01 was a Thursday (3). */
    out->wday = (int)(((days % 7) + 7 + 3) % 7);
    out->ymd = (uint32_t)(out->year * 10000 + out->month * 100 + out->day);
    /* The ISO week belongs to the year of its Thursday. */
    const int64_t thu = days - out->wday + 3;
    int ty, tm, td;
    civil_from_days(thu, &ty, &tm, &td);
    const int week = (int)((thu - days_from_civil(ty, 1, 1)) / 7) + 1;
    out->yyyyww = (uint32_t)(ty * 100 + week);
}

int64_t w_time_to_epoch(uint32_t ymd, int minute_of_day, int32_t off_s)
{
    return days_of_ymd(ymd) * 86400 + (int64_t)minute_of_day * 60 - off_s;
}

int w_days_between(uint32_t a, uint32_t b)
{
    return (int)(days_of_ymd(b) - days_of_ymd(a));
}

static int norm_minute(int m)
{
    m %= 1440;
    return m < 0 ? m + 1440 : m;
}

const char *w_fmt_clock(int minute_of_day, char *buf, size_t n)
{
    const int m = norm_minute(minute_of_day);
    const int h = (m / 60) % 12;
    if (n > 0) {
        snprintf(buf, n, "%d:%02d", h == 0 ? 12 : h, m % 60);
    }
    return buf;
}

const char *w_fmt_clock_ampm(int minute_of_day, char *buf, size_t n)
{
    const int m = norm_minute(minute_of_day);
    const int h = (m / 60) % 12;
    if (n > 0) {
        snprintf(buf, n, "%d:%02d %s", h == 0 ? 12 : h, m % 60, m < 720 ? "AM" : "PM");
    }
    return buf;
}

/* ---- the clock ----------------------------------------------------------- */
static int64_t s_utc;
static int32_t s_off;
static bool s_valid;
static int64_t s_dst_at;
static int32_t s_dst_off;

void w_clock_set(int64_t utc, int32_t off_s)
{
    s_utc = utc;
    s_off = off_s;
    s_valid = utc > 0;
}

void w_clock_set_dst(int64_t at, int32_t new_off_s)
{
    s_dst_at = at > 0 ? at : 0;
    s_dst_off = at > 0 ? new_off_s : 0;
}

bool w_clock_get_dst(int64_t *at, int32_t *new_off_s)
{
    if (at) {
        *at = s_dst_at;
    }
    if (new_off_s) {
        *new_off_s = s_dst_off;
    }
    return s_dst_at != 0;
}

int64_t w_clock_utc(void)
{
    return s_utc;
}

int32_t w_clock_off(void)
{
    return (s_dst_at != 0 && s_utc >= s_dst_at) ? s_dst_off : s_off;
}

void w_clock_now(w_time_t *out)
{
    w_time_from_epoch(s_utc, w_clock_off(), out);
}

bool w_clock_valid(void)
{
    return s_valid;
}

int w__wday(void)
{
    if (!s_valid) {
        return -1;
    }
    w_time_t t;
    w_clock_now(&t);
    return t.wday;
}

bool w__in_range(int m, int start, int end)
{
    if (start < 0 || end < 0 || start == end) {
        return false;
    }
    if (start < end) {
        return m >= start && m < end;
    }
    return m >= start || m < end;
}

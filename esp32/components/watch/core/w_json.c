/* SPDX-License-Identifier: Apache-2.0 */
/* A small JSON reader over a byte range. It never reads at or past `end`,
 * never allocates and never recurses: nesting is tracked on a fixed stack of
 * W__JSON_DEPTH brackets, and anything deeper is refused. */
#include "w_priv.h"

#define W__JSON_DEPTH 12

static const char *skip_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) {
        p++;
    }
    return p;
}

/* p is at the opening quote. Returns the byte after the closing one. */
static const char *skip_string(const char *p, const char *end)
{
    p++;
    while (p < end) {
        if (*p == '\\') {
            if (end - p < 2) {
                return NULL;
            }
            p += 2;
        } else if (*p == '"') {
            return p + 1;
        } else {
            p++;
        }
    }
    return NULL;
}

static bool scalar_char(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '-' || c == '+' || c == '.' ||
           c == 'E';
}

/* Returns the byte after the value that starts at p (after white space), or
 * NULL when it is cut short, nested too deep or its brackets do not match. */
static const char *skip_value(const char *p, const char *end)
{
    p = skip_ws(p, end);
    if (p >= end) {
        return NULL;
    }
    if (*p == '"') {
        return skip_string(p, end);
    }
    if (*p == '{' || *p == '[') {
        char stack[W__JSON_DEPTH];
        int depth = 0;
        while (p < end) {
            const char c = *p;
            if (c == '"') {
                p = skip_string(p, end);
                if (!p) {
                    return NULL;
                }
                continue;
            }
            if (c == '{' || c == '[') {
                if (depth == W__JSON_DEPTH) {
                    return NULL;
                }
                stack[depth++] = c;
            } else if (c == '}' || c == ']') {
                if (depth == 0 || stack[depth - 1] != (c == '}' ? '{' : '[')) {
                    return NULL;
                }
                if (--depth == 0) {
                    return p + 1;
                }
            }
            p++;
        }
        return NULL;
    }
    const char *q = p;
    while (q < end && scalar_char(*q)) {
        q++;
    }
    return q > p ? q : NULL;
}

bool w__json_starts(const w_json_t *v, char c)
{
    if (!v || !v->p) {
        return false;
    }
    const char *p = skip_ws(v->p, v->end);
    return p < v->end && *p == c;
}

bool w__json_doc(const char *json, size_t len, bool want_obj, w_json_t *out)
{
    if (!json || len == 0) {
        return false;
    }
    const char *end = json + len;
    const char *p = skip_ws(json, end);
    if (p >= end || (want_obj && *p != '{')) {
        return false;
    }
    const char *ve = skip_value(p, end);
    if (!ve) {
        return false;
    }
    /* Nothing but white space (or a terminator the caller counted) after it. */
    const char *rest = skip_ws(ve, end);
    while (rest < end && *rest == '\0') {
        rest++;
    }
    if (rest != end) {
        return false;
    }
    out->p = p;
    out->end = ve;
    return true;
}

bool w_json_find(const w_json_t *obj, const char *key, w_json_t *val)
{
    if (!obj || !obj->p || !key || !val) {
        return false;
    }
    const char *end = obj->end;
    const char *p = skip_ws(obj->p, end);
    if (p >= end || *p != '{') {
        return false;
    }
    p++;
    const size_t klen = strlen(key);
    for (;;) {
        p = skip_ws(p, end);
        if (p >= end || *p == '}') {
            return false;
        }
        if (*p == ',') {
            p++;
            continue;
        }
        if (*p != '"') {
            return false;
        }
        const char *ks = p + 1;
        const char *ke = skip_string(p, end);
        if (!ke) {
            return false;
        }
        p = skip_ws(ke, end);
        if (p >= end || *p != ':') {
            return false;
        }
        p = skip_ws(p + 1, end);
        const char *ve = skip_value(p, end);
        if (!ve) {
            return false;
        }
        if ((size_t)(ke - 1 - ks) == klen && memcmp(ks, key, klen) == 0) {
            val->p = p;
            val->end = ve;
            return true;
        }
        p = ve;
    }
}

bool w_json_next(const w_json_t *arr, w_json_t *it, w_json_t *item)
{
    if (!arr || !arr->p || !it || !item) {
        return false;
    }
    const char *end = arr->end;
    const char *p;
    if (it->p == NULL) {
        p = skip_ws(arr->p, end);
        if (p >= end || *p != '[') {
            return false;
        }
        p++;
    } else {
        p = it->p;
        if (p < arr->p || p > end) {
            return false;
        }
    }
    it->end = end;
    p = skip_ws(p, end);
    if (p < end && *p == ',') {
        p = skip_ws(p + 1, end);
    }
    if (p >= end || *p == ']') {
        it->p = p < end ? p : end;
        return false;
    }
    const char *ve = skip_value(p, end);
    if (!ve) {
        it->p = end;
        return false;
    }
    item->p = p;
    item->end = ve;
    it->p = ve;
    return true;
}

bool w_json_i64(const w_json_t *val, int64_t *out)
{
    if (!val || !val->p || !out) {
        return false;
    }
    const char *end = val->end;
    const char *p = skip_ws(val->p, end);
    if (p >= end) {
        return false;
    }
    /* true and false read as 1 and 0, for a server that sends booleans. */
    if (end - p >= 4 && memcmp(p, "true", 4) == 0) {
        *out = 1;
        return true;
    }
    if (end - p >= 5 && memcmp(p, "false", 5) == 0) {
        *out = 0;
        return true;
    }
    bool neg = false;
    if (*p == '-') {
        neg = true;
        p++;
    }
    if (p >= end || *p < '0' || *p > '9') {
        return false;
    }
    uint64_t v = 0;
    const uint64_t limit = (uint64_t)INT64_MAX + (neg ? 1u : 0u);
    while (p < end && *p >= '0' && *p <= '9') {
        const uint64_t digit = (uint64_t)(*p - '0');
        if (v > (limit - digit) / 10u) {
            return false;
        }
        v = v * 10u + digit;
        p++;
    }
    /* A fraction is dropped (1.0 reads as 1); an exponent is refused. */
    if (p < end && *p == '.') {
        p++;
        while (p < end && *p >= '0' && *p <= '9') {
            p++;
        }
    }
    if (p < end && scalar_char(*p)) {
        return false;
    }
    if (neg) {
        *out = v == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)v;
    } else {
        *out = (int64_t)v;
    }
    return true;
}

bool w_json_int(const w_json_t *val, int32_t *out)
{
    int64_t v;
    if (!out || !w_json_i64(val, &v) || v < INT32_MIN || v > INT32_MAX) {
        return false;
    }
    *out = (int32_t)v;
    return true;
}

static int hex4(const char *p, const char *end, uint32_t *out)
{
    if (end - p < 4) {
        return 0;
    }
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        const char c = p[i];
        uint32_t d;
        if (c >= '0' && c <= '9') {
            d = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = (uint32_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            d = (uint32_t)(c - 'A' + 10);
        } else {
            return 0;
        }
        v = (v << 4) | d;
    }
    *out = v;
    return 1;
}

static size_t utf8_put(uint32_t cp, char *o)
{
    if (cp < 0x80u) {
        o[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        o[0] = (char)(0xC0u | (cp >> 6));
        o[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        o[0] = (char)(0xE0u | (cp >> 12));
        o[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        o[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    o[0] = (char)(0xF0u | (cp >> 18));
    o[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    o[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    o[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

/* Length of the UTF-8 sequence that starts at p, 1 for a stray byte. */
static size_t utf8_len(const char *p, const char *end)
{
    const unsigned char c = (unsigned char)*p;
    size_t n = c >= 0xF0u ? 4 : c >= 0xE0u ? 3 : c >= 0xC0u ? 2 : 1;
    if ((size_t)(end - p) < n) {
        return 1;
    }
    for (size_t i = 1; i < n; i++) {
        if (((unsigned char)p[i] & 0xC0u) != 0x80u) {
            return 1;
        }
    }
    return n;
}

bool w_json_str(const w_json_t *val, char *out, size_t n)
{
    if (!out || n == 0) {
        return false;
    }
    out[0] = '\0';
    if (!val || !val->p) {
        return false;
    }
    const char *end = val->end;
    const char *p = skip_ws(val->p, end);
    if (p >= end || *p != '"') {
        return false;
    }
    p++;
    size_t o = 0;
    bool full = false;
    while (p < end && *p != '"') {
        char tmp[4];
        size_t tl;
        if (*p == '\\') {
            p++;
            if (p >= end) {
                break;
            }
            const char e = *p++;
            uint32_t cp;
            switch (e) {
            case 'n': cp = '\n'; break;
            case 't': cp = '\t'; break;
            case 'r': cp = '\r'; break;
            case 'b': cp = '\b'; break;
            case 'f': cp = '\f'; break;
            case 'u':
                if (!hex4(p, end, &cp)) {
                    out[o] = '\0';
                    return false;
                }
                p += 4;
                if (cp >= 0xD800u && cp <= 0xDBFFu) {
                    uint32_t lo;
                    if (end - p >= 6 && p[0] == '\\' && p[1] == 'u' && hex4(p + 2, end, &lo) &&
                        lo >= 0xDC00u && lo <= 0xDFFFu) {
                        cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                        p += 6;
                    } else {
                        cp = 0xFFFDu;
                    }
                } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                    cp = 0xFFFDu;
                }
                if (cp == 0) {
                    cp = 0xFFFDu; /* never a terminator inside the text */
                }
                break;
            default: cp = (unsigned char)e; break; /* \" \\ \/ and anything else */
            }
            tl = utf8_put(cp, tmp);
        } else {
            tl = utf8_len(p, end);
            memcpy(tmp, p, tl);
            p += tl;
        }
        if (!full) {
            if (o + tl < n) {
                memcpy(out + o, tmp, tl);
                o += tl;
            } else {
                full = true; /* cut here, at a character boundary */
            }
        }
    }
    out[o] = '\0';
    return p < end; /* the closing quote was there */
}

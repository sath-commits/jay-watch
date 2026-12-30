/* SPDX-License-Identifier: Apache-2.0 */
/* Word of the day: the "words" object of a sync response. A set of words is
 * taken whole or not at all, and the ones held stay on a parse failure. */
#include "w_priv.h"

W_BIG_BSS static w_word_t s_words[W_MAX_WORDS];
static int s_n_words;

int w_words_count(void)
{
    return s_n_words;
}

const w_word_t *w_word(int i)
{
    return (i >= 0 && i < s_n_words) ? &s_words[i] : NULL;
}

static bool opt_str(const w_json_t *obj, const char *key, char *out, size_t n)
{
    w_json_t val;
    out[0] = '\0';
    if (!w_json_find(obj, key, &val)) {
        return true;
    }
    return w__json_starts(&val, '"') && w_json_str(&val, out, n);
}

static bool parse_word(const w_json_t *row, w_word_t *w)
{
    w_json_t val, it = { NULL, NULL }, opt;
    int32_t iw = 0, ih = 0, answer = 0;
    memset(w, 0, sizeof *w);
    if (!w__json_starts(row, '{') || !w_json_find(row, "w", &val) || !w__json_starts(&val, '"') ||
        !w_json_str(&val, w->word, sizeof w->word) || w->word[0] == '\0') {
        return false;
    }
    if (!opt_str(row, "l", w->lang, sizeof w->lang) || !opt_str(row, "r", w->roman, sizeof w->roman) ||
        !opt_str(row, "img", w->img, sizeof w->img)) {
        return false;
    }
    if (w->lang[0] == '\0') {
        memcpy(w->lang, "en", 3);
    }
    if (w_json_find(row, "iw", &val) && !w_json_int(&val, &iw)) {
        return false;
    }
    if (w_json_find(row, "ih", &val) && !w_json_int(&val, &ih)) {
        return false;
    }
    w->iw = (uint16_t)(iw < 0 ? 0 : iw > 65535 ? 65535 : iw);
    w->ih = (uint16_t)(ih < 0 ? 0 : ih > 65535 ? 65535 : ih);
    /* Exactly the three meanings the screen has buttons for. */
    if (!w_json_find(row, "o", &val) || !w__json_starts(&val, '[')) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        if (!w_json_next(&val, &it, &opt) || !w__json_starts(&opt, '"') ||
            !w_json_str(&opt, w->opt[i], sizeof w->opt[i]) || w->opt[i][0] == '\0') {
            return false;
        }
    }
    if (!w_json_find(row, "a", &val) || !w_json_int(&val, &answer) || answer < 0 || answer > 2) {
        return false;
    }
    w->answer = (uint8_t)answer;
    return true;
}

bool w_words_parse(const char *json, size_t len)
{
    w_json_t doc, val, it = { NULL, NULL }, row;
    char day[sizeof(((w_state_t *)0)->words_day)];
    if (!w__json_doc(json, len, true, &doc)) {
        return false;
    }
    if (!w_json_find(&doc, "day", &val) || !w__json_starts(&val, '"') ||
        !w_json_str(&val, day, sizeof day) || day[0] == '\0') {
        return false;
    }
    if (!w_json_find(&doc, "w", &val) || !w__json_starts(&val, '[')) {
        return false;
    }
    /* First check every word, then read them into place: no second copy of
     * the words, and the ones held stay whole when the new set is bad. */
    int n = 0;
    while (n < W_MAX_WORDS && w_json_next(&val, &it, &row)) {
        w_word_t check;
        if (!parse_word(&row, &check)) {
            return false;
        }
        n++;
    }
    it.p = NULL;
    memset(s_words, 0, sizeof s_words);
    for (int i = 0; i < n; i++) {
        if (!w_json_next(&val, &it, &row) || !parse_word(&row, &s_words[i])) {
            n = i; /* cannot happen after the check */
            break;
        }
    }
    s_n_words = n;
    w_state_t *st = w_state();
    memset(st->words_day, 0, sizeof st->words_day);
    memcpy(st->words_day, day, strlen(day));
    w__dirty();
    return true;
}

void w_word_answered(int i, bool right)
{
    w_log("wrd", i, right ? 1 : 0, 0);
}

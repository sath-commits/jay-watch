/* SPDX-License-Identifier: Apache-2.0 */
/*
 * wsim: the watch's real screens and core logic on a desktop, drawn into
 * memory at 410x502 and saved as PNG. No window: it is driven by a script, so
 * the same run always gives the same pictures (docs/screens/ comes from it).
 *
 *   wsim script.txt        (or commands on stdin)
 *
 * Commands, one per line (# starts a comment):
 *   time 2026-12-19 16:12[:30]    local time (the offset stays as set by `zone`)
 *   zone -480                     minutes east of UTC
 *   demo                          a lived-in state: ticks, peanuts, steps, words
 *   reset                         factory-fresh state
 *   init                          start the UI (after time and demo)
 *   open NAME [ARG]               clock apps today timer jay nest week tickets ticket
 *                                 math words snake steps school countdown messages
 *                                 muse card settings torch
 *   run MS                        let MS milliseconds pass
 *   tap X Y | down X Y | move X Y | up | swipe X1 Y1 X2 Y2 MS
 *   key boot|pwr down|up
 *   shot FILE.png
 *   set NAME VALUE                peanuts steps active battery charging muse quiet
 *                                 wifi sync hat face treasures
 *   say TEXT                      Muse's caption
 *   stats                         frames, pixels pushed to the panel, since the last stats
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lvgl.h"
#include "w_core.h"
#include "w_jay.h"
#include "w_screens.h"
#include "w_theme.h"
#include "w_ui.h"

#define HOR 410
#define VER 502
#define BAND 126 /* the watch's draw buffer is four bands of 126 lines */

static uint16_t s_fb[HOR * VER];
static uint16_t s_band[HOR * BAND];
static uint32_t s_ms;
static int64_t s_utc0 = 1797725520; /* set by `time` */
static int32_t s_off = -8 * 3600;
static bool s_touch;
static lv_point_t s_pt;
static uint64_t s_px, s_flushes, s_frames;
static bool s_frame_open;

/* port state */
static int s_bat = 82, s_bat_state, s_muse, s_muse_level = 40, s_sync = W_SYNC_OK;
static char s_caption[200] = "";
static char s_wifi[33] = "Home";
static bool s_screen_off_asked;
static int s_buzzes, s_sounds;

static uint32_t tick_cb(void)
{
    return s_ms;
}

static void flush_cb(lv_display_t *d, const lv_area_t *a, uint8_t *px)
{
    int w = a->x2 - a->x1 + 1, h = a->y2 - a->y1 + 1;
    const uint16_t *src = (const uint16_t *)px;
    for (int y = 0; y < h; y++)
        memcpy(&s_fb[(a->y1 + y) * HOR + a->x1], src + y * w, (size_t)w * 2);
    s_px += (uint64_t)w * (uint64_t)h;
    s_flushes++;
    if (!s_frame_open) {
        s_frame_open = true;
        s_frames++;
    }
    if (lv_display_flush_is_last(d))
        s_frame_open = false;
    lv_display_flush_ready(d);
}

static void touch_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point = s_pt;
    data->state = s_touch ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void run_ms(uint32_t ms)
{
    while (ms) {
        uint32_t step = ms < 5 ? ms : 5;
        s_ms += step;
        ms -= step;
        lv_timer_handler();
    }
}

/* ---- PNG (stored deflate: no library needed) -------------------------------- */

static uint32_t s_crc_table[256];
static void crc_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        s_crc_table[n] = c;
    }
}
static uint32_t crc_add(uint32_t c, const uint8_t *p, size_t n)
{
    while (n--)
        c = s_crc_table[(c ^ *p++) & 0xFF] ^ (c >> 8);
    return c;
}
static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static void chunk(FILE *f, const char *type, const uint8_t *data, uint32_t n)
{
    uint8_t hdr[8];
    be32(hdr, n);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (n)
        fwrite(data, 1, n, f);
    uint32_t c = crc_add(0xFFFFFFFFu, hdr + 4, 4);
    c = crc_add(c, data, n) ^ 0xFFFFFFFFu;
    uint8_t tail[4];
    be32(tail, c);
    fwrite(tail, 1, 4, f);
}

static bool save_png(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    size_t raw_n = (size_t)VER * (1 + HOR * 3);
    uint8_t *raw = malloc(raw_n);
    uint8_t *z = malloc(raw_n + raw_n / 65535 * 5 + 64);
    size_t o = 0;
    for (int y = 0; y < VER; y++) {
        raw[o++] = 0;
        for (int x = 0; x < HOR; x++) {
            uint16_t c = s_fb[y * HOR + x];
            int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
            raw[o++] = (uint8_t)((r * 527 + 23) >> 6);
            raw[o++] = (uint8_t)((g * 259 + 33) >> 6);
            raw[o++] = (uint8_t)((b * 527 + 23) >> 6);
        }
    }
    size_t zn = 0;
    z[zn++] = 0x78;
    z[zn++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < raw_n; i++) {
        a = (a + raw[i]) % 65521;
        b = (b + a) % 65521;
    }
    for (size_t pos = 0; pos < raw_n;) {
        size_t n = raw_n - pos > 65535 ? 65535 : raw_n - pos;
        z[zn++] = pos + n == raw_n;
        z[zn++] = (uint8_t)n;
        z[zn++] = (uint8_t)(n >> 8);
        z[zn++] = (uint8_t)~n;
        z[zn++] = (uint8_t)(~n >> 8);
        memcpy(z + zn, raw + pos, n);
        zn += n;
        pos += n;
    }
    be32(z + zn, (b << 16) | a);
    zn += 4;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    fwrite(sig, 1, 8, f);
    uint8_t ihdr[13];
    be32(ihdr, HOR);
    be32(ihdr + 4, VER);
    ihdr[8] = 8;
    ihdr[9] = 2;
    ihdr[10] = ihdr[11] = ihdr[12] = 0;
    chunk(f, "IHDR", ihdr, 13);
    chunk(f, "IDAT", z, (uint32_t)zn);
    chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
    return true;
}

/* ---- the port ---------------------------------------------------------------- */

static int64_t p_utc(void)
{
    return s_utc0 + s_ms / 1000;
}
static void p_buzz(int pattern)
{
    (void)pattern;
    s_buzzes++;
}
static void p_sound(int id)
{
    (void)id;
    s_sounds++;
}
static void p_brightness(int level)
{
    (void)level;
}
static bool s_dimmed;
static void p_dim(bool on)
{
    s_dimmed = on;
}
static void p_screen_off(void)
{
    s_screen_off_asked = true;
}
static void p_talk(int action)
{
    if (action == 1)
        s_muse = W_MUSE_LISTEN;
    else if (action == 0)
        s_muse = W_MUSE_THINK;
    else
        s_muse = W_MUSE_IDLE;
}
static int p_muse(char *caption, size_t n, int *level)
{
    if (caption && n)
        snprintf(caption, n, "%s", s_caption);
    if (level)
        *level = s_muse == W_MUSE_SPEAK ? 30 + (int)(40 * (1 + sin(s_ms / 90.0))) / 2 : s_muse_level;
    return s_muse;
}
static void p_sync_now(void)
{
}
static int p_sync_state(void)
{
    return s_sync;
}
static bool p_vm_record(int to, int action)
{
    (void)to;
    (void)action;
    return true;
}
static int s_vm_n = 1;
static int p_vm_list(w_vm_t *out, int max)
{
    if (max < 1 || s_vm_n < 1)
        return 0;
    out[0].id = 7;
    out[0].from = 1;
    out[0].t = (uint32_t)(p_utc() - 32 * 60);
    out[0].secs = 8;
    out[0].unheard = true;
    return 1;
}
static bool p_vm_play(uint32_t id)
{
    (void)id;
    return true;
}
static uint8_t *s_word_img;
static int s_word_w, s_word_h;
static const uint8_t *p_word_picture(int i, int *w, int *h)
{
    (void)i;
    if (!s_word_img)
        return NULL;
    *w = s_word_w;
    *h = s_word_h;
    return s_word_img;
}
static void p_battery(int *pct, int *mv, int *state)
{
    if (pct)
        *pct = s_bat;
    if (mv)
        *mv = 3300 + s_bat * 9;
    if (state)
        *state = s_bat_state;
}
static const char *p_wifi_name(void)
{
    return s_wifi;
}
static void p_wifi_setup(void)
{
}

static int s_vol = 70;
static int p_volume(int set)
{
    if (set >= 0)
        s_vol = set;
    return s_vol;
}
static uint32_t p_last_sync(void)
{
    return (uint32_t)(p_utc() - 7 * 60);
}
static const char *p_version(void)
{
    return "0.1.12";
}
static void p_update(bool ask, char *msg, size_t n)
{
    (void)ask;
    if (n)
        msg[0] = 0;
}
static void p_restart(void)
{
}
static void p_torch(bool on)
{
    (void)on;
}
/* The pretend motion sensor sits turned in the case, as the real one may:
 * its first axis grows when the screen's bottom edge dips, its second shrinks
 * when the right edge dips. `tilt X Y` is in the screen's own directions. */
static int s_tilt_x, s_tilt_y, s_prefs[W_PREF_COUNT];
static bool s_no_tilt;
static bool p_tilt(int mg[3])
{
    if (s_no_tilt)
        return false;
    mg[0] = s_tilt_y + 35;
    mg[1] = -s_tilt_x - 20;
    mg[2] = 985;
    return true;
}
static int p_pref(int key, int set)
{
    if (key < 0 || key >= W_PREF_COUNT)
        return 0;
    if (set >= 0)
        s_prefs[key] = set;
    return s_prefs[key];
}

/* Made-up networks. A join takes a second; `set join ok|wrong` says how it ends. */
static bool s_join_ok = true;
static uint32_t s_look_ms, s_join_ms, s_synced;
static int p_wifi_list(w_wifi_t *out, int max, bool fresh, bool *busy)
{
    static const w_wifi_t NETS[] = {{"Home", -48, true, true}, {"Neighbour 2.4", -58, false, false},
                                    {"NETGEAR47", -70, false, false}, {"xfinity-8821-guest-network-long", -82, false, false},
                                    {"Grandma", 0, true, false}};
    if (fresh)
        s_look_ms = s_ms;
    *busy = s_ms - s_look_ms < 2000;
    int n = *busy ? 1 : 5;
    n = n < max ? n : max;
    memcpy(out, NETS, (size_t)n * sizeof(*out));
    return n;
}
static bool p_wifi_join(const char *ssid, const char *pass)
{
    printf("join \"%s\" \"%s\"\n", ssid, pass);
    s_join_ms = s_ms;
    return true;
}
static int p_wifi_join_state(char *why, size_t n)
{
    if (s_ms - s_join_ms < 1000)
        return W_WIFI_BUSY;
    snprintf(why, n, "Wrong password?");
    s_synced = s_join_ok;
    return s_join_ok ? W_WIFI_OK : W_WIFI_FAIL;
}
static void p_wifi_forget(const char *ssid)
{
    printf("forget \"%s\"\n", ssid);
}

static const w_port_t PORT = {
    .utc = p_utc,
    .buzz = p_buzz,
    .sound = p_sound,
    .brightness = p_brightness,
    .dim = p_dim,
    .screen_off = p_screen_off,
    .talk = p_talk,
    .muse = p_muse,
    .sync_now = p_sync_now,
    .sync_state = p_sync_state,
    .vm_record = p_vm_record,
    .vm_list = p_vm_list,
    .vm_play = p_vm_play,
    .word_picture = p_word_picture,
    .battery = p_battery,
    .wifi_name = p_wifi_name,
    .wifi_setup = p_wifi_setup,
    .volume = p_volume,
    .last_sync = p_last_sync,
    .version = p_version,
    .update = p_update,
    .restart = p_restart,
    .torch = p_torch,
    .tilt = p_tilt,
    .pref = p_pref,
    .wifi_list = p_wifi_list,
    .wifi_join = p_wifi_join,
    .wifi_join_state = p_wifi_join_state,
    .wifi_forget = p_wifi_forget,
};

/* ---- script ------------------------------------------------------------------ */

static uint16_t act_id(const char *name)
{
    const w_cfg_t *c = w_cfg();
    for (int i = 0; i < c->n_act; i++)
        if (strcmp(c->act[i].name, name) == 0)
            return c->act[i].id;
    fprintf(stderr, "wsim: no activity \"%s\"\n", name);
    return 0;
}

/* The W8 picture format of docs/protocol.md. */
static void load_w8(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "wsim: cannot open %s\n", path);
        return;
    }
    uint8_t h[8];
    if (fread(h, 1, 8, f) == 8 && h[0] == 'W' && h[1] == '8') {
        s_word_w = h[2] | (h[3] << 8);
        s_word_h = h[4] | (h[5] << 8);
        free(s_word_img);
        s_word_img = malloc((size_t)(s_word_w * s_word_h));
        if (fread(s_word_img, 1, (size_t)(s_word_w * s_word_h), f) != (size_t)(s_word_w * s_word_h))
            fprintf(stderr, "wsim: short picture %s\n", path);
    }
    fclose(f);
}

static void demo(void)
{
    w_state_reset();
    w_cfg_t cfg;
    w_cfg_defaults(&cfg);
    /* The Sheet starts with no timetable and no countdowns: give the pictures some. */
    static const struct {
        uint16_t start;
        const char *name;
    } DAY[] = {{8 * 60 + 55, "Morning meeting"}, {9 * 60 + 30, "Math"}, {10 * 60 + 45, "Recess"},
               {11 * 60, "Reading"}, {12 * 60 + 15, "Lunch"}, {13 * 60, "Science"}, {14 * 60 + 10, "Art"}};
    cfg.n_tt = 0;
    for (int d = 0; d < 5; d++) {
        for (unsigned i = 0; i < sizeof(DAY) / sizeof(DAY[0]); i++) {
            w_tt_t *t = &cfg.tt[cfg.n_tt++];
            t->day = (uint8_t)d;
            t->start = DAY[i].start;
            snprintf(t->name, sizeof(t->name), "%s", DAY[i].name);
        }
    }
    cfg.n_cd = 2;
    snprintf(cfg.cd[0].name, sizeof(cfg.cd[0].name), "your birthday");
    cfg.cd[0].ymd = 20270501;
    snprintf(cfg.cd[1].name, sizeof(cfg.cd[1].name), "summer break");
    cfg.cd[1].ymd = 20270611;
    cfg.n_treat = 1;
    cfg.treat[0].id = 301;
    snprintf(cfg.treat[0].name, sizeof(cfg.treat[0].name), "Chocolate");
    w_cfg_apply(&cfg);
    w_clock_set(p_utc(), s_off);
    w_tick();
    w_today_tick(act_id("Homework"));
    w_today_tick(act_id("Put toys away"));
    w_state_t *s = w_state();
    s->peanuts = 3;
    s->steps = 3240;
    s->active_min = 42;
    s->read_min = 25;
    s->treasures = 0x7F;
    static const char WORDS[] =
        "{\"day\":\"2026-12-19\",\"w\":["
        "{\"l\":\"en\",\"w\":\"curious\",\"r\":\"\",\"img\":\"\",\"iw\":0,\"ih\":0,"
        "\"o\":[\"Wanting to know more\",\"Very sleepy\",\"Loud and noisy\"],\"a\":0}]}";
    if (!w_words_parse(WORDS, sizeof(WORDS) - 1))
        fprintf(stderr, "wsim: demo words did not parse\n");
    w_state_mark_dirty();
}

static int screen_id(const char *name)
{
    static const char *const NAMES[W_SCR_COUNT] = {
        "clock", "apps", "today", "timer", "jay", "nest", "week", "tickets", "ticket", "math",
        "words", "snake", "steps", "school", "countdown", "messages", "muse", "card", "settings", "torch", "maze",
        "wifi", "wifikey"};
    for (int i = 0; i < W_SCR_COUNT; i++)
        if (strcmp(NAMES[i], name) == 0)
            return i;
    return -1;
}

static bool s_inited;

static void do_line(char *line)
{
    char *hash = strchr(line, '#');
    if (hash)
        *hash = 0;
    char cmd[32] = "", a1[256] = "", a2[64] = "";
    int n = sscanf(line, "%31s %255s %63s", cmd, a1, a2);
    if (n < 1)
        return;
    if (!strcmp(cmd, "time")) {
        int Y, M, D, h, m, sec = 0;
        if (sscanf(line, "%*s %d-%d-%d %d:%d:%d", &Y, &M, &D, &h, &m, &sec) >= 5) {
            uint32_t ymd = (uint32_t)(Y * 10000 + M * 100 + D);
            s_utc0 = w_time_to_epoch(ymd, h * 60 + m, s_off) + sec - s_ms / 1000;
            w_clock_set(p_utc(), s_off);
            if (s_inited)
                w_ui_tick();
        }
    } else if (!strcmp(cmd, "zone")) {
        s_off = atoi(a1) * 60;
        w_clock_set(p_utc(), s_off);
    } else if (!strcmp(cmd, "demo")) {
        demo();
    } else if (!strcmp(cmd, "reset")) {
        w_state_reset();
    } else if (!strcmp(cmd, "init")) {
        w_clock_set(p_utc(), s_off);
        w_ui_init(&PORT);
        s_inited = true;
        run_ms(40);
    } else if (!strcmp(cmd, "open")) {
        int id = screen_id(a1);
        if (id < 0) {
            fprintf(stderr, "wsim: no screen \"%s\"\n", a1);
            return;
        }
        w_ui_open(id, (int)strtol(a2, NULL, 0));
        run_ms(40);
    } else if (!strcmp(cmd, "home")) {
        w_ui_home();
        run_ms(40);
    } else if (!strcmp(cmd, "run")) {
        run_ms((uint32_t)atoi(a1));
    } else if (!strcmp(cmd, "tap")) {
        s_pt.x = atoi(a1);
        s_pt.y = atoi(a2);
        s_touch = true;
        run_ms(60);
        s_touch = false;
        run_ms(60);
    } else if (!strcmp(cmd, "down") || !strcmp(cmd, "move")) {
        s_pt.x = atoi(a1);
        s_pt.y = atoi(a2);
        s_touch = true;
        run_ms(35);
    } else if (!strcmp(cmd, "up")) {
        s_touch = false;
        run_ms(60);
    } else if (!strcmp(cmd, "swipe")) {
        int x1, y1, x2, y2, ms = 200;
        if (sscanf(line, "%*s %d %d %d %d %d", &x1, &y1, &x2, &y2, &ms) >= 4) {
            int steps = ms / 20 < 2 ? 2 : ms / 20;
            for (int i = 0; i <= steps; i++) {
                s_pt.x = x1 + (x2 - x1) * i / steps;
                s_pt.y = y1 + (y2 - y1) * i / steps;
                s_touch = true;
                run_ms(20);
            }
            s_touch = false;
            run_ms(60);
        }
    } else if (!strcmp(cmd, "key")) {
        w_ui_key(!strcmp(a1, "pwr") ? W_KEY_PWR : W_KEY_BOOT, !strcmp(a2, "down"));
        run_ms(20);
    } else if (!strcmp(cmd, "sleep")) {
        /* the screen goes dark, as the watch's timeout or PWR on the clock does */
        w_ui_sleep();
        run_ms(20);
    } else if (!strcmp(cmd, "wake")) {
        /* a button lights it again: wake [boot|pwr] */
        w_ui_wake(!strcmp(a1, "boot") ? W_KEY_BOOT : !strcmp(a1, "pwr") ? W_KEY_PWR : -1);
        lv_obj_invalidate(lv_screen_active());
        run_ms(40);
    } else if (!strcmp(cmd, "tilt")) {
        /* tilt X Y: the watch tipped, thousandths of g, right and down; `tilt none` takes the sensor away */
        s_no_tilt = !strcmp(a1, "none");
        s_tilt_x = atoi(a1);
        s_tilt_y = atoi(a2);
    } else if (!strcmp(cmd, "pref")) {
        /* pref KEY VALUE: 0 the maze's tilt directions (0 = not set up), 1 its level */
        p_pref(atoi(a1), atoi(a2));
    } else if (!strcmp(cmd, "where")) {
        printf("where: %d%s%s\n", w_ui_current(), s_dimmed ? " dim" : "", s_screen_off_asked ? " off asked" : "");
    } else if (!strcmp(cmd, "shot")) {
        run_ms(40);
        if (!save_png(a1))
            fprintf(stderr, "wsim: cannot write %s\n", a1);
    } else if (!strcmp(cmd, "say")) {
        const char *p = strstr(line, "say");
        p += 3;
        while (*p == ' ')
            p++;
        snprintf(s_caption, sizeof(s_caption), "%s", p);
        size_t len = strlen(s_caption);
        while (len && (s_caption[len - 1] == '\n' || s_caption[len - 1] == '\r'))
            s_caption[--len] = 0;
    } else if (!strcmp(cmd, "picture")) {
        load_w8(a1);
    } else if (!strcmp(cmd, "tick")) {
        w_today_tick(act_id(strchr(line, ' ') + 1 + strspn(strchr(line, ' ') + 1, " ")));
        if (s_inited)
            w_ui_refresh();
    } else if (!strcmp(cmd, "set")) {
        int v = atoi(a2);
        w_state_t *s = w_state();
        if (!strcmp(a1, "peanuts"))
            s->peanuts = (int16_t)v;
        else if (!strcmp(a1, "steps"))
            s->steps = (uint32_t)v;
        else if (!strcmp(a1, "active"))
            s->active_min = (uint16_t)v;
        else if (!strcmp(a1, "battery"))
            s_bat = v;
        else if (!strcmp(a1, "charging"))
            s_bat_state = v;
        else if (!strcmp(a1, "muse"))
            s_muse = v;
        else if (!strcmp(a1, "quiet"))
            s->quiet_toggle = (uint8_t)v;
        else if (!strcmp(a1, "wifi"))
            snprintf(s_wifi, sizeof(s_wifi), "%s", strcmp(a2, "none") ? a2 : "");
        else if (!strcmp(a1, "bedtime")) { /* set bedtime none: no quiet hours in the Sheet */
            static w_cfg_t c;
            c = *w_cfg();
            c.set.qb_start = c.set.qb_end = -1;
            w_cfg_apply(&c);
        }
        else if (!strcmp(a1, "join"))
            s_join_ok = !strcmp(a2, "ok");
        else if (!strcmp(a1, "sync"))
            s_sync = v;
        else if (!strcmp(a1, "egg"))
            s->egg_hatched = (uint8_t)v;
        else if (!strcmp(a1, "hat"))
            s->hat = (uint8_t)v;
        else if (!strcmp(a1, "face"))
            s->face_theme = (uint8_t)v;
        else if (!strcmp(a1, "treasures"))
            s->treasures = (uint16_t)strtol(a2, NULL, 0);
        else if (!strcmp(a1, "unlocks"))
            s->unlocks = (uint32_t)strtol(a2, NULL, 0);
        else if (!strcmp(a1, "snake"))
            s->snake_s = (uint16_t)v;
        else if (!strcmp(a1, "math"))
            s->math_level = (uint8_t)v; /* the Auto level, 1-5 */
        else if (!strcmp(a1, "messages"))
            s_vm_n = v;
        else
            fprintf(stderr, "wsim: cannot set \"%s\"\n", a1);
        w_state_mark_dirty();
        if (s_inited)
            w_ui_refresh();
    } else if (!strcmp(cmd, "sync")) {
        /* sync {JSON}: applies a sync response, as the platform does */
        w_sync_result_t res;
        const char *json = strchr(line, '{');
        w_sync_apply(json ? json : "", json ? strlen(json) : 0, &res);
        printf("sync %s\n", res.ok ? "ok" : "bad");
        w_ui_refresh();
    } else if (!strcmp(cmd, "stats")) {
        uint32_t jf, jp;
        w_jay_stats(&jf, &jp);
        printf("stats %s: frames %llu, flushes %llu, pixels %llu (%.2f screens), jay frames %u, buzz %d, sound %d%s\n", a1,
               (unsigned long long)s_frames, (unsigned long long)s_flushes, (unsigned long long)s_px,
               (double)s_px / (HOR * VER), jf, s_buzzes, s_sounds, s_screen_off_asked ? ", screen off asked" : "");
        s_frames = s_flushes = s_px = 0;
        s_screen_off_asked = false;
    } else {
        fprintf(stderr, "wsim: unknown command \"%s\"\n", cmd);
    }
}

int main(int argc, char **argv)
{
    crc_init();
    lv_init();
    lv_tick_set_cb(tick_cb);
    lv_display_t *d = lv_display_create(HOR, VER);
    lv_display_set_buffers(d, s_band, NULL, sizeof(s_band), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(d, flush_cb);
    lv_indev_t *in = lv_indev_create();
    lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(in, touch_cb);
    w_state_reset();

    FILE *f = stdin;
    if (argc > 1) {
        f = fopen(argv[1], "r");
        if (!f) {
            fprintf(stderr, "wsim: cannot open %s\n", argv[1]);
            return 1;
        }
    }
    char line[512];
    while (fgets(line, sizeof(line), f))
        do_line(line);
    return 0;
}

/* SPDX-License-Identifier: Apache-2.0 */
/* Adding a Wi-Fi network on the watch itself: Settings > Wi-Fi.
 *
 * Two screens. The list: the networks around, the one in use first, and the
 * saved ones. The keyboard: the password, then how the join went. Wi-Fi is on
 * only while the list is open or a join runs (the port sees to that).
 *
 * The keys are a drawn 7-column grid in ABC order: a phone's ten columns
 * would be 3 mm wide here, and a password has no autocorrect. The key under
 * the finger shows large at the top and counts on release, so a slip can be
 * slid right. Everything typed stays visible, for the same reason.
 *
 * The password is wiped when the screen closes and is never logged. */
#include <stdio.h>
#include <string.h>

#include "w_screens.h"
#include "w_theme.h"

#define PASS_MIN 8 /* WPA's shortest */
#define PASS_MAX 63

static char s_ssid[33]; /* the network the keyboard is for */

/* ---- the list --------------------------------------------------------------- */

#define ROWS 16

static lv_obj_t *s_root, *s_list, *s_foot, *s_sheet;
static lv_timer_t *s_tick;
static w_wifi_t s_nets[ROWS];
static int s_n;
static bool s_busy, s_built;

static void pick(lv_event_t *e);
static void again(lv_event_t *e);
#ifdef W_FEAT_MUSE
static void muse_app(lv_event_t *e);
#endif

static void row(int y, int i)
{
    const w_wifi_t *n = &s_nets[i];
    lv_obj_t *c = w_card(s_list, W_MX, y, W_CW, 72, 22);
    if (!n->on)
        w_click(c, pick, (void *)(intptr_t)i);
    uint32_t tint = n->on ? W_GREEN : n->saved ? W_BLUE : W_TEXT2;
    lv_obj_t *d = w_icon_disc(c, 44, w_tint(tint, 24), &w_icon_20, W_I_WIFI, tint);
    lv_obj_set_pos(d, 14, 14);
    lv_obj_t *l = w_text(c, &w_font_18, W_WHITE, n->ssid);
    w_dots(l);
    lv_obj_set_width(l, W_CW - 72 - 14);
    lv_obj_set_pos(l, 72, 12);
    const char *how = n->rssi == 0 ? "" : n->rssi > -65 ? "Strong signal" : n->rssi > -76 ? "OK signal" : "Weak signal";
    char sub[40];
    if (n->on)
        snprintf(sub, sizeof(sub), "Connected");
    else if (n->saved)
        snprintf(sub, sizeof(sub), "Saved, %s", n->rssi == 0 ? "not nearby" : "joins by itself");
    else
        snprintf(sub, sizeof(sub), "%s", how);
    l = w_text(c, &w_font_15, W_TEXT2, sub);
    lv_obj_set_pos(l, 72, 38);
}

static void build(void)
{
    int scroll = lv_obj_get_scroll_y(s_list);
    lv_obj_clean(s_list);
    int y = 4;
    for (int i = 0; i < s_n; i++, y += 80)
        row(y, i);
    s_foot = w_text_box(s_list, &w_font_15, W_TEXT2, "", W_MX + 6, y + 6, W_CW - 12, true);
    if (s_busy) {
        lv_label_set_text(s_foot, "Looking for Wi-Fi...");
        y += 44;
    } else {
        lv_label_set_text(s_foot, "Not here? The watch can only see 2.4 GHz Wi-Fi with a password.");
        y += 56;
        w_pill(s_list, W_MX, y, W_CW, 56, W_CARD, W_WHITE, "Look again", again, NULL);
        y += 64;
#ifdef W_FEAT_MUSE
        w_pill(s_list, W_MX, y, W_CW, 56, W_CARD, W_TEXT2, "Use the Muse app", muse_app, NULL);
        y += 64;
#endif
    }
    w_box(s_list, 0, y, 10, W_MY);
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, scroll, LV_ANIM_OFF);
}

static void look(bool fresh)
{
    static w_wifi_t now[ROWS];
    bool busy = false;
    memset(now, 0, sizeof(now)); /* compared whole */
    int n = w_port() && w_port()->wifi_list ? w_port()->wifi_list(now, ROWS, fresh, &busy) : 0;
    /* The signal moves all the time: only a change she can see redraws. */
    bool same = s_built && n == s_n && busy == s_busy;
    for (int i = 0; same && i < n; i++)
        same = !strcmp(now[i].ssid, s_nets[i].ssid) && now[i].on == s_nets[i].on && now[i].saved == s_nets[i].saved &&
               (now[i].rssi == 0) == (s_nets[i].rssi == 0);
    if (same || s_sheet)
        return;
    memcpy(s_nets, now, sizeof(s_nets));
    s_n = n;
    s_busy = busy;
    s_built = true;
    build();
}

static void list_tick(lv_timer_t *t)
{
    (void)t;
    look(false);
}

static void again(lv_event_t *e)
{
    (void)e;
    look(true);
}

#ifdef W_FEAT_MUSE
static void muse_app(lv_event_t *e)
{
    (void)e;
    if (w_port() && w_port()->wifi_setup)
        w_port()->wifi_setup();
}
#endif

static void sheet_close(lv_event_t *e)
{
    (void)e;
    if (s_sheet)
        lv_obj_delete_async(s_sheet); /* from its own button's handler */
    s_sheet = NULL;
}

static void sheet_type(lv_event_t *e)
{
    (void)e;
    w_ui_open(W_SCR_WIFI_KEY, 0);
}

static void sheet_forget(lv_event_t *e)
{
    w_ui_buzz(W_BUZZ_DONE);
    if (w_port() && w_port()->wifi_forget)
        w_port()->wifi_forget(s_ssid);
    sheet_close(e);
    look(false);
}

static void pick(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= s_n || s_sheet)
        return;
    snprintf(s_ssid, sizeof(s_ssid), "%s", s_nets[i].ssid);
    if (!s_nets[i].saved) {
        w_ui_open(W_SCR_WIFI_KEY, 0);
        return;
    }
    s_sheet = w_card(s_root, 0, 0, W_W, W_H, 0);
    lv_obj_set_style_bg_color(s_sheet, lv_color_black(), 0);
    w_click(s_sheet, NULL, NULL); /* nothing under it can be touched */
    w_text_box(s_sheet, &w_font_22, W_WHITE, s_ssid, W_MX + 6, 80, W_CW - 12, true);
    w_text_box(s_sheet, &w_font_18, W_TEXT2, "The watch joins this one by itself when it is near.", W_MX + 6, 150,
               W_CW - 12, true);
    w_pill(s_sheet, W_MX, 248, W_CW, 56, W_BLUE, W_INK, "New password", sheet_type, NULL);
    lv_obj_t *f = w_pill(s_sheet, W_MX, 316, W_CW, 56, W_CORAL, W_INK, "Hold to forget", NULL, NULL);
    lv_obj_add_event_cb(f, sheet_forget, LV_EVENT_LONG_PRESSED, NULL);
    w_pill(s_sheet, W_MX, 384, W_CW, 56, W_CARD, W_WHITE, "Cancel", sheet_close, NULL);
}

static void list_open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_root = root;
    s_sheet = NULL;
    s_built = false;
    s_list = w_box(root, 0, 72, W_W, W_H - 72);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_t *bar = w_card(root, 0, 0, W_W, 72, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    w_ui_header(root, "Wi-Fi");
    look(true);
    s_tick = lv_timer_create(list_tick, 1000, NULL);
}

static void tick_stop(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
}

/* Dark: no looking around, so Wi-Fi goes off again. */
static void tick_dark(bool on)
{
    if (!s_tick)
        return;
    if (on)
        lv_timer_pause(s_tick);
    else
        lv_timer_resume(s_tick);
}

const w_screen_t w_scr_wifi = {.name = "wifi", .open = list_open, .close = tick_stop, .dark = tick_dark,
                               .flags = W_SCRF_THINK};

/* ---- the keyboard ------------------------------------------------------------ */

#define COLS 7
#define ROWS_K 5
#define KEYS_X 12
#define KEYS_Y 146
#define KEY_W 55
#define KEY_H 66
#define N_CHARS 26 /* keys 0-25; then page, delete, and the bottom row */

enum { K_SHIFT = 26, K_DEL, K_PAGE, K_SPACE, K_JOIN, K_COUNT };

/* 26 to a page. Page 1 has the digits, for the passwords on most routers. */
static const char *const PAGE[3] = {"abcdefghijklmnopqrstuvwxyz", "1234567890-_.!@#$%&*+=?/:;", "()[]{}<>^~`'\"\\|,"};

static lv_obj_t *s_keys, *s_field, *s_big, *s_hint, *s_over;
static char s_pass[PASS_MAX + 1];
static int s_len, s_page, s_shift; /* shift: 1 for one letter, 2 until tapped again */
static int s_down;                 /* the key under the finger, or -1 */

/* How a join is going. */
enum { J_NONE, J_JOINING, J_CHECKING, J_DONE };
static int s_join;
static uint32_t s_check_ms, s_sync_was;
static bool s_sync_ran;

static void key_area(int k, lv_area_t *a)
{
    /* The bottom row is inset: the screen's corners are round. */
    static const short LAST[3][2] = {{40, 78}, {124, 144}, {274, 96}};
    if (k < K_PAGE) {
        a->x1 = KEYS_X + (k % COLS) * KEY_W + 2;
        a->x2 = a->x1 + KEY_W - 5;
        a->y1 = KEYS_Y + (k / COLS) * KEY_H + 2;
    } else {
        a->x1 = LAST[k - K_PAGE][0];
        a->x2 = a->x1 + LAST[k - K_PAGE][1] - 1;
        a->y1 = KEYS_Y + (ROWS_K - 1) * KEY_H + 2;
    }
    a->y2 = a->y1 + KEY_H - 5;
}

/* The character on a key now, 0 for none. */
static char key_char(int k)
{
    if (k == K_SPACE)
        return ' ';
    if (k < 0 || k >= N_CHARS || k >= (int)strlen(PAGE[s_page]))
        return 0;
    char c = PAGE[s_page][k];
    return s_page == 0 && s_shift ? (char)(c - 'a' + 'A') : c;
}

static const char *key_label(int k, char buf[2])
{
    switch (k) {
    case K_SHIFT: return s_page == 0 ? (s_shift == 2 ? "ABC" : "Aa") : s_page == 1 ? "more" : "123";
    case K_DEL: return "Del";
    case K_PAGE: return s_page == 0 ? "123" : "abc";
    case K_SPACE: return "space";
    case K_JOIN: return "Join";
    default:
        buf[0] = key_char(k);
        buf[1] = 0;
        return buf;
    }
}

static void keys_draw(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t o;
    lv_obj_get_coords(s_keys, &o);
    for (int k = 0; k < K_COUNT; k++) {
        char buf[2];
        const char *txt = key_label(k, buf);
        if (!txt[0])
            continue;
        lv_area_t a;
        key_area(k, &a);
        lv_area_move(&a, o.x1, o.y1);
        const lv_area_t *c = &layer->_clip_area;
        if (a.x1 > c->x2 || a.x2 < c->x1 || a.y1 > c->y2 || a.y2 < c->y1)
            continue;
        bool ok = k == K_JOIN && s_len >= PASS_MIN;
        bool lit = k == K_SHIFT && s_page == 0 && s_shift;
        lv_draw_rect_dsc_t r;
        lv_draw_rect_dsc_init(&r);
        r.radius = 14;
        r.bg_color = lv_color_hex(k == s_down ? W_BLUE : ok ? W_GREEN : lit ? W_AMBER : k < N_CHARS ? W_CARD2 : W_CARD);
        lv_draw_rect(layer, &r, &a);
        lv_draw_label_dsc_t t;
        lv_draw_label_dsc_init(&t);
        t.font = k < N_CHARS ? &w_font_28 : &w_font_18;
        t.color = lv_color_hex(k == s_down || ok || lit ? W_INK : k == K_JOIN ? W_TEXT2 : W_WHITE);
        t.align = LV_TEXT_ALIGN_CENTER;
        t.text = txt;
        t.text_local = 1; /* a letter's text is on this stack */
        int h = lv_font_get_line_height(t.font);
        a.y1 += (lv_area_get_height(&a) - h) / 2;
        a.y2 = a.y1 + h;
        lv_draw_label(layer, &t, &a);
    }
}

static void key_redraw(int k)
{
    if (k < 0)
        return;
    lv_area_t a, o;
    key_area(k, &a);
    lv_obj_get_coords(s_keys, &o);
    lv_area_move(&a, o.x1, o.y1);
    lv_obj_invalidate_area(s_keys, &a);
}

/* The end of what was typed always shows, and a space shows as a dot: one
 * typed by accident looks like nothing and fails like a wrong password. */
static void field(void)
{
    char buf[2 * PASS_MAX + 1];
    int n = 0;
    for (int i = 0; i < s_len; i++) {
        if (s_pass[i] == ' ')
            buf[n++] = '\xC2';
        buf[n++] = s_pass[i] == ' ' ? '\xB7' : s_pass[i];
    }
    buf[n] = 0;
    const char *p = buf;
    lv_point_t sz;
    for (;; p += *p == '\xC2' ? 2 : 1) {
        lv_text_get_size(&sz, p, &w_font_22, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (sz.x <= W_CW - 32 || !*p)
            break;
    }
    lv_label_set_text(s_field, s_len ? p : "Type the password");
    memset(buf, 0, sizeof(buf));
    lv_obj_set_style_text_color(s_field, lv_color_hex(s_len ? W_WHITE : W_TEXT2), 0);
}

static int key_at(const lv_point_t *p)
{
    for (int k = 0; k < K_COUNT; k++) {
        lv_area_t a;
        key_area(k, &a);
        /* The gaps belong to the keys, and so does the edge of the glass. */
        lv_area_increase(&a, k >= K_PAGE ? 4 : 2, 2);
        if (k == K_PAGE)
            a.x1 = 0;
        if (k == K_JOIN)
            a.x2 = W_W;
        if (p->x >= a.x1 && p->x <= a.x2 && p->y >= a.y1 && p->y <= a.y2)
            return k < N_CHARS && !key_char(k) ? -1 : k;
    }
    return -1;
}

static void put(char c)
{
    if (s_len >= PASS_MAX)
        return;
    s_pass[s_len++] = c;
    s_pass[s_len] = 0;
    field();
    if (s_len == PASS_MIN)
        key_redraw(K_JOIN);
    if (s_shift == 1 && s_page == 0) {
        s_shift = 0;
        lv_obj_invalidate(s_keys);
    }
}

static void del(void)
{
    if (!s_len)
        return;
    s_pass[--s_len] = 0;
    field();
    if (s_len == PASS_MIN - 1)
        key_redraw(K_JOIN);
}

static void join_start(void);

static void key_do(int k)
{
    char c = key_char(k);
    if (c) {
        put(c);
    } else if (k == K_SHIFT) {
        if (s_page == 0)
            s_shift = (s_shift + 1) % 3;
        else
            s_page = 3 - s_page;
        lv_obj_invalidate(s_keys);
    } else if (k == K_PAGE) {
        s_page = s_page == 0 ? 1 : 0;
        s_shift = 0;
        lv_obj_invalidate(s_keys);
    } else if (k == K_JOIN) {
        if (s_len >= PASS_MIN)
            join_start();
        else
            lv_label_set_text(s_hint, "At least 8 characters");
    }
}

static void press_show(int k)
{
    if (k == s_down)
        return;
    key_redraw(s_down);
    s_down = k;
    key_redraw(k);
    char c = k == K_SPACE ? 0 : key_char(k);
    char buf[2] = {c, 0};
    lv_label_set_text(s_big, buf);
    if (c)
        lv_obj_remove_flag(lv_obj_get_parent(s_big), LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(lv_obj_get_parent(s_big), LV_OBJ_FLAG_HIDDEN);
}

static void keys_touch(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_active();
    lv_point_t p = {0, 0};
    lv_area_t o;
    if (in)
        lv_indev_get_point(in, &p);
    lv_obj_get_coords(s_keys, &o);
    p.x -= o.x1;
    p.y -= o.y1;
    if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING) {
        press_show(key_at(&p));
    } else if (code == LV_EVENT_LONG_PRESSED_REPEAT) {
        if (s_down == K_DEL)
            del();
    } else if (code == LV_EVENT_RELEASED) {
        int k = s_down;
        press_show(-1);
        if (k == K_DEL)
            del();
        else if (k >= 0)
            key_do(k);
    } else if (code == LV_EVENT_PRESS_LOST) {
        press_show(-1);
    }
}

/* ---- joining */

static void over(const char *title, uint32_t colour, const char *text, const char *yes, lv_event_cb_t yes_cb,
                 const char *no, lv_event_cb_t no_cb)
{
    if (!s_over) {
        s_over = w_card(s_root, 0, 0, W_W, W_H, 0);
        lv_obj_set_style_bg_color(s_over, lv_color_black(), 0);
        w_click(s_over, NULL, NULL);
    }
    lv_obj_clean(s_over);
    lv_obj_t *d = w_icon_disc(s_over, 76, w_tint(colour, 24), &w_icon_30, W_I_WIFI, colour);
    lv_obj_align(d, LV_ALIGN_TOP_MID, 0, 62);
    w_text_box(s_over, &w_font_28, W_WHITE, title, W_MX, 156, W_CW, true);
    w_text_box(s_over, &w_font_18, W_TEXT2, text, W_MX + 6, 204, W_CW - 12, true);
    if (yes)
        w_pill(s_over, W_MX, no ? 316 : 384, W_CW, 56, W_BLUE, W_INK, yes, yes_cb, NULL);
    if (no)
        w_pill(s_over, W_MX, 384, W_CW, 56, W_CARD, W_WHITE, no, no_cb, NULL);
}

static void leave(lv_event_t *e)
{
    (void)e;
    w_ui_back();
}

static void fix(lv_event_t *e)
{
    (void)e;
    if (s_over)
        lv_obj_delete_async(s_over); /* from its own button's handler */
    s_over = NULL;
    s_join = J_NONE;
}

static void join_failed(const char *why)
{
    char buf[120];
    s_join = J_DONE;
    snprintf(buf, sizeof(buf), "%s\n%s", s_ssid, why);
    over("Didn't connect", W_CORAL, buf, "Try again", fix, "Cancel", leave);
    w_ui_buzz(W_BUZZ_TAP);
}

static void join_tick(lv_timer_t *t)
{
    (void)t;
    const w_port_t *p = w_port();
    char buf[120], why[48] = "";
    if (s_join == J_JOINING) {
        int st = p->wifi_join_state ? p->wifi_join_state(why, sizeof(why)) : W_WIFI_FAIL;
        if (st == W_WIFI_FAIL) {
            join_failed(why[0] ? why : "Something went wrong");
        } else if (st == W_WIFI_OK) {
            /* A sync shows whether there is internet behind it. */
            s_join = J_CHECKING;
            s_check_ms = lv_tick_get();
            s_sync_ran = false;
            s_sync_was = p->last_sync ? p->last_sync() : 0;
            if (p->sync_now)
                p->sync_now();
            snprintf(buf, sizeof(buf), "%s\nTrying the internet...", s_ssid);
            over("Connected", W_GREEN, buf, NULL, NULL, NULL, NULL);
        }
    } else if (s_join == J_CHECKING) {
        int st = p->sync_state ? p->sync_state() : W_SYNC_OK;
        uint32_t ms = lv_tick_elaps(s_check_ms);
        s_sync_ran = s_sync_ran || st == W_SYNC_BUSY;
        if (p->last_sync && p->last_sync() != s_sync_was) {
            s_join = J_DONE;
            snprintf(buf, sizeof(buf), "%s works. The watch will join it by itself from now on.", s_ssid);
            over("All set", W_GREEN, buf, "Done", leave, NULL, NULL);
            w_ui_buzz(W_BUZZ_DONE);
        } else if ((s_sync_ran && st == W_SYNC_FAIL) || ms > 60000) {
            s_join = J_DONE;
            snprintf(buf, sizeof(buf), "%s is saved, but messages didn't get through. It may need a login page.", s_ssid);
            over("No internet yet", W_AMBER, buf, "OK", leave, NULL, NULL);
        }
    }
}

static void join_start(void)
{
    const w_port_t *p = w_port();
    if (!p || !p->wifi_join)
        return;
    if (!p->wifi_join(s_ssid, s_pass)) {
        lv_label_set_text(s_hint, "8 saved: forget one first");
        return;
    }
    s_join = J_JOINING;
    over("Joining...", W_BLUE, s_ssid, NULL, NULL, NULL, NULL);
}

static void key_open(lv_obj_t *root, int arg)
{
    (void)arg;
    s_root = root;
    s_over = NULL;
    s_len = s_page = s_shift = 0;
    s_pass[0] = 0;
    s_down = -1;
    s_join = J_NONE;
    lv_obj_t *l = w_text(root, &w_font_18, W_WHITE, s_ssid);
    w_dots(l);
    lv_obj_set_width(l, 210);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 26);
    s_hint = w_text(root, &w_font_15, W_TEXT2, "Capitals matter");
    lv_obj_align(s_hint, LV_ALIGN_TOP_MID, 0, 50);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);

    lv_obj_t *f = w_card(root, W_MX, 80, W_CW, 54, 18);
    s_field = w_text(f, &w_font_22, W_TEXT2, "");
    lv_label_set_long_mode(s_field, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_align(s_field, LV_ALIGN_LEFT_MID, 16, 0);
    field();

    s_keys = w_box(root, 0, 0, W_W, W_H);
    lv_obj_add_flag(s_keys, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_keys, keys_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_keys, keys_touch, LV_EVENT_ALL, NULL);

    lv_obj_t *b = w_card(root, W_W - W_MX - 62, 22, 56, 54, 16);
    lv_obj_set_style_bg_color(b, lv_color_hex(W_BLUE), 0);
    s_big = w_text(b, &w_font_28, W_INK, "");
    lv_obj_center(s_big);
    lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    s_tick = lv_timer_create(join_tick, 300, NULL);
}

static void key_close(void)
{
    tick_stop();
    memset(s_pass, 0, sizeof(s_pass));
    s_len = 0;
}

static bool key_busy(void)
{
    return s_join == J_JOINING || s_join == J_CHECKING;
}

const w_screen_t w_scr_wifi_key = {.name = "wifikey", .open = key_open, .close = key_close, .busy = key_busy,
                                   .dark = tick_dark, .flags = W_SCRF_THINK | W_SCRF_NOSWIPE};

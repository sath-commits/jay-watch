/* SPDX-License-Identifier: Apache-2.0 */
/* This week: the weekly quest. Finishing every row
 * hatches Jay's egg, which unlocks a trick, a hat, a face colour or a Snake
 * colour. Progress is a count for the week, not a streak. */
#include <stdio.h>

#include "w_screens.h"
#include "w_shape.h"
#include "w_theme.h"

static const uint32_t ROW_COLOUR[4] = {W_AMBER, W_PINK, W_BLUE, W_GREEN};

static void egg_marks(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = lv_color_hex(0x9A7B3C);
    l.width = 3;
    l.round_start = l.round_end = 1;
    static const int8_t Z[6][2] = {{12, 50}, {22, 43}, {32, 52}, {42, 43}, {52, 52}, {62, 45}};
    for (int i = 0; i < 5; i++) {
        l.p1.x = a.x1 + Z[i][0];
        l.p1.y = a.y1 + Z[i][1];
        l.p2.x = a.x1 + Z[i + 1][0];
        l.p2.y = a.y1 + Z[i + 1][1];
        lv_draw_line(layer, &l);
    }
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = lv_color_hex(0xD9BE85);
    r.radius = LV_RADIUS_CIRCLE;
    static const int8_t S[3][3] = {{20, 22, 4}, {52, 70, 4}, {18, 72, 3}};
    for (int i = 0; i < 3; i++) {
        lv_area_t c = {a.x1 + S[i][0] - S[i][2], a.y1 + S[i][1] - S[i][2], a.x1 + S[i][0] + S[i][2],
                       a.y1 + S[i][1] + S[i][2]};
        lv_draw_rect(layer, &r, &c);
    }
}

static void hatch(lv_event_t *e)
{
    (void)e;
    int unlock = w_quest_hatch();
    if (unlock >= 0) {
        w_ui_buzz(W_BUZZ_DONE);
        w_ui_sound(W_SND_TREASURE);
        w_ui_open(W_SCR_CARD, W_CARD_ARG(W_CARD_HATCH, unlock));
    }
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    char buf[64];
    int days = w_quest_days_left();
    snprintf(buf, sizeof(buf), days == 1 ? "last day" : "%d days left", days);
    w_header(root, "This week", buf);

    w_quest_row_t rows[4];
    int n = w_quest_rows(rows, 4);
    bool hatched = w_state()->egg_hatched;
    bool complete = n > 0 && w_quest_complete();

    lv_obj_t *egg = w_oval(root, 74, 78, 74, 96, 0xF6E7C1);
    lv_obj_add_event_cb(egg, egg_marks, LV_EVENT_DRAW_MAIN_END, NULL);
    lv_obj_t *t = w_text(root, &w_font_22, W_WHITE, hatched ? "It hatched!" : "Jay's egg");
    lv_obj_set_pos(t, 176, 84);
    static const char *const COUNT[5] = {"", "Finish it to hatch it", "Finish both to hatch it",
                                         "Finish all three to hatch it", "Finish all four to hatch it"};
    const char *sub = hatched ? "A new egg comes on Monday" : complete ? "It is ready to hatch!" : COUNT[n];
    w_text_box(root, &w_font_15, W_TEXT2, n ? sub : "Nothing to finish this week", 176, 114, 206, false);
    if (n && !hatched) {
        /* what kind of thing is inside; which one stays a surprise */
        static const char *const INSIDE[4] = {"a hat for Jay", "a new Snake colour", "a new clock colour",
                                              "a new Jay trick"};
        snprintf(buf, sizeof(buf), w_cfg()->n_treat ? "Inside: a treat for you and %s" : "Inside: %s",
                 INSIDE[w_quest_next_unlock() % 4]);
        w_text_box(root, &w_font_15, W_AMBER, buf, 176, 138, 206, false);
    }
    const w_treat_t *treat = w_quest_treat();
    if (treat) { /* still here after the card, so it is not forgotten */
        snprintf(buf, sizeof(buf), "You won: %s", treat->name);
        w_text_box(root, &w_font_15, W_AMBER, buf, 176, 138, 206, false);
    }

    int y = 192;
    for (int i = 0; i < n; i++) {
        lv_obj_t *c = w_card(root, W_MX, y, W_CW, 62, 20);
        lv_obj_t *name = w_text(c, &w_font_18, W_WHITE, rows[i].name);
        w_dots(name);
        lv_obj_set_width(name, W_CW - 110);
        lv_obj_set_pos(name, 16, 10);
        snprintf(buf, sizeof(buf), "%d of %d", rows[i].have, rows[i].want);
        lv_obj_t *cnt = w_text(c, &w_font_18, W_TEXT2, buf);
        lv_obj_align(cnt, LV_ALIGN_TOP_RIGHT, -16, 10);
        w_segments(c, 16, 40, W_CW - 32, 10, rows[i].want, rows[i].have, ROW_COLOUR[rows[i].colour & 3]);
        y += n >= 4 ? 66 : 72;
    }
    if (complete && !hatched) {
        w_pill(root, W_MX, LV_MIN(y + 2, 412), W_CW, 54, W_AMBER, W_INK, "Hatch the egg", hatch, NULL);
    } else {
        int rest = w_quest_rest_left();
        if (rest == 1)
            snprintf(buf, sizeof(buf), "You can miss 1 more day of must-dos");
        else if (rest > 1)
            snprintf(buf, sizeof(buf), "You can miss %d more days of must-dos", rest);
        else
            snprintf(buf, sizeof(buf), "Do every must-do, every day left");
        lv_obj_t *f = w_text(root, &w_font_15, W_TEXT2, buf);
        lv_obj_align(f, LV_ALIGN_TOP_MID, 0, LV_MIN(y + 6, 446));
    }
}

const w_screen_t w_scr_week = {.name = "week", .open = open};

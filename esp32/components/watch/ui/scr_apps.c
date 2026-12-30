/* SPDX-License-Identifier: Apache-2.0 */
/* The Apps grid. The prompt wins over the PNG here: the
 * grid opens every screen, so its tiles are the screens of this build (Today
 * and Timer in place of the PNG's Chores, Piano and Reading). A feature that
 * is switched off has no tile. */
#include "w_screens.h"
#include "w_theme.h"

typedef struct {
    uint8_t scr;
    const char *name;
    const char *icon;
    uint32_t colour;
} tile_t;

static const tile_t TILES[] = {
    {W_SCR_JAY, "Jay", W_I_BIRD, 0x2F7BE8},
    {W_SCR_MUSE, "Talk", W_I_MIC, 0x7C5CE6},
    {W_SCR_MESSAGES, "Messages", W_I_CHAT, 0xD9408F},
    {W_SCR_TODAY, "Today", W_I_CHECK, 0x1F9D55},
    {W_SCR_TIMER, "Timer", W_I_TIMER, 0xC97A0A},
    {W_SCR_WEEK, "This week", W_I_EGG, 0x12909A},
    {W_SCR_TICKETS, "Prizes", W_I_GIFT, 0x2F7BE8},
    {W_SCR_NEST, "Nest", W_I_GEM, 0xE8553D},
    {W_SCR_SNAKE, "Snake", W_I_SNAKE, 0x1F9D55},
    {W_SCR_MAZE, "Maze", W_I_MAZE, 0xE8553D},
    {W_SCR_MATH, "Math", W_I_MATH, 0x7C5CE6},
    {W_SCR_WORDS, "Words", W_I_WORDS, 0xD9408F},
    {W_SCR_STEPS, "Steps", W_I_ACTIVITY, 0x12909A},
    {W_SCR_SCHOOL, "School", W_I_CALENDAR, 0x2F7BE8},
    {W_SCR_COUNTDOWN, "Countdown", W_I_STAR, 0xE8553D},
    {W_SCR_TORCH, "Light", W_I_TORCH, 0xC97A0A},
    {W_SCR_SETTINGS, "Settings", W_I_SETTINGS, 0x5B6475},
};

static void tap(lv_event_t *e)
{
    w_ui_open((int)(intptr_t)lv_event_get_user_data(e), 0);
}

static void open(lv_obj_t *root, int arg)
{
    (void)arg;
    /* The grid scrolls under a fixed header when there are more than 12 tiles. */
    lv_obj_t *grid = w_box(root, 0, 66, W_W, W_H - 66);
    lv_obj_add_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(grid, LV_SCROLLBAR_MODE_OFF);
    int n = 0;
    for (unsigned i = 0; i < sizeof(TILES) / sizeof(TILES[0]); i++) {
        const tile_t *t = &TILES[i];
        if (!w_ui_has(t->scr))
            continue;
        int col = n % 3, row = n / 3;
        n++;
        lv_obj_t *cell = w_box(grid, 22 + col * 122, 4 + row * 95, 122, 93);
        lv_obj_add_flag(cell, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(cell, tap, LV_EVENT_CLICKED, (void *)(intptr_t)t->scr);
        lv_obj_t *sq = w_card(cell, 30, 6, 62, 62, 20);
        lv_obj_set_style_bg_color(sq, lv_color_hex(t->colour), 0);
        lv_obj_add_flag(sq, LV_OBJ_FLAG_EVENT_BUBBLE);
        w_click(sq, NULL, NULL);
        lv_obj_t *ic = w_icon(sq, &w_icon_30, t->icon, W_WHITE);
        lv_obj_center(ic);
        lv_obj_t *l = w_text(cell, &w_font_15, W_WHITE, t->name);
        lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 72);
    }
    /* room to scroll the last row clear of the rounded corners */
    int rows = (n + 2) / 3;
    lv_obj_t *pad = w_box(grid, 0, 4 + rows * 95, 10, W_MY - 12);
    (void)pad;
    /* the header sits on top of the grid, on black */
    lv_obj_t *bar = w_card(root, 0, 0, W_W, 68, 0);
    lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
    w_ui_header(root, "Apps");
}

const w_screen_t w_scr_apps = {.name = "apps", .open = open};

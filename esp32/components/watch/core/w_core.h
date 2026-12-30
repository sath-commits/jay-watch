/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The watch's logic, with no ESP-IDF and no LVGL in it, so all of it runs in
 * host tests (tests/) and in the desktop harness (sim/). The UI (ui/) reads
 * and changes the model only through these calls; the platform (plat/) saves
 * and restores it and feeds it time, steps and sync data.
 *
 * Rules that hold everywhere:
 *  - Times of day are minutes after local midnight. Dates are yyyymmdd.
 *    Weekdays are 0 Monday to 6 Sunday. Day sets are bit masks, bit 0 Monday.
 *  - Nothing here allocates. The model is one static struct.
 *  - Every change that the server should hear about appends an event to the
 *    log (w_log_*), so the watch works offline and syncs later.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- limits (docs/protocol.md) ------------------------------------------ */
#define W_MAX_ACT 24
#define W_MAX_REW 12
#define W_MAX_TT 60
#define W_MAX_CD 8
#define W_MAX_TREAT 12
#define W_NAME_LEN 29 /* 28 characters and the terminator */
#define W_TREASURES 12
#define W_MATH_QUESTIONS 10

/* ---- civil time --------------------------------------------------------- */
typedef struct {
    int year, month, day; /* month 1-12, day 1-31 */
    int hour, min, sec;
    int wday;             /* 0 Monday .. 6 Sunday */
    uint32_t ymd;         /* yyyymmdd */
    uint32_t yyyyww;      /* ISO week: year * 100 + week */
    int minute_of_day;
} w_time_t;

/* Local time for a UTC second count and an offset in seconds. */
void w_time_from_epoch(int64_t utc, int32_t off_s, w_time_t *out);
/* UTC seconds of local midnight of ymd plus minute_of_day. */
int64_t w_time_to_epoch(uint32_t ymd, int minute_of_day, int32_t off_s);
/* Whole days from ymd a to ymd b (b later is positive). */
int w_days_between(uint32_t a, uint32_t b);
/* "4:12" style (12-hour, no leading zero, no AM/PM). Returns buf. */
const char *w_fmt_clock(int minute_of_day, char *buf, size_t n);
/* "5:00 PM" style. */
const char *w_fmt_clock_ampm(int minute_of_day, char *buf, size_t n);

/* The clock the model uses. The platform sets it from the RTC chip and at each
 * sync; tests set it directly. */
void w_clock_set(int64_t utc, int32_t off_s);
/* A change of offset that takes effect at utc `at` (0 for none). */
void w_clock_set_dst(int64_t at, int32_t new_off_s);
int64_t w_clock_utc(void);
int32_t w_clock_off(void);
void w_clock_now(w_time_t *out);
bool w_clock_valid(void); /* false until first set */
/* (added by core) The pending change given to w_clock_set_dst(), so the
 * platform can keep it across deep sleep. False (and 0, 0) when none is set.
 * w_clock_off() already includes a change whose time has passed. */
bool w_clock_get_dst(int64_t *at, int32_t *new_off_s);

/* ---- config (from the Sheet, through the server) ------------------------ */
enum { W_GRP_MUST = 0, W_GRP_PRACTICE = 1, W_GRP_TRACK = 2 };
enum { W_KIND_TICK = 0, W_KIND_TIMER = 1 };

typedef struct {
    uint16_t id;
    char name[W_NAME_LEN];
    uint8_t group, kind, minutes, days;
    int16_t remind_at; /* -1 none */
    uint8_t weekly;    /* weekly target, 0 none */
} w_act_t;

typedef struct {
    uint16_t id;
    char name[W_NAME_LEN];
    uint8_t peanuts, weekend_only, max_week, snake_min;
} w_rew_t;

typedef struct {
    uint8_t day; /* 0 Monday .. 6 Sunday (the wire has 1-7) */
    uint16_t start;
    char name[W_NAME_LEN];
} w_tt_t;

typedef struct {
    char name[W_NAME_LEN];
    uint32_t ymd;
} w_cd_t;

/* A real treat an egg can hold (the Sheet's Eggs tab). */
typedef struct {
    uint16_t id;
    char name[W_NAME_LEN];
    uint8_t snake_min;
} w_treat_t;

typedef struct {
    int16_t qs_start, qs_end; /* school quiet hours, -1 off */
    uint8_t qs_days;
    int16_t qb_start, qb_end; /* bedtime quiet hours, may wrap midnight */
    int16_t wake, bed, deadline; /* -1 off */
    uint8_t rest_days, brightness, screen_s, snake_min, math_level;
    uint8_t muse_side; /* 1: her talks with Muse go to a side chat */
} w_set_t;

typedef struct {
    char rev[12];
    uint8_t n_act, n_rew, n_tt, n_cd, n_treat;
    w_act_t act[W_MAX_ACT];
    w_rew_t rew[W_MAX_REW];
    w_tt_t tt[W_MAX_TT];
    w_cd_t cd[W_MAX_CD];
    w_treat_t treat[W_MAX_TREAT];
    w_set_t set;
} w_cfg_t;

/* The config in use. Starts as the built-in defaults (the Sheet's starting
 * rows) until one is loaded. */
const w_cfg_t *w_cfg(void);
void w_cfg_defaults(w_cfg_t *out);
/* Parses the "cfg" object of a sync response. Returns false and leaves *out
 * untouched in meaning (it may be scribbled) on malformed input. Unknown keys
 * are ignored, extra rows beyond the limits are dropped. */
bool w_cfg_parse(const char *json, size_t len, w_cfg_t *out);
/* Makes cfg the config in use and tidies state that named things it dropped. */
void w_cfg_apply(const w_cfg_t *cfg);
const w_act_t *w_cfg_act(uint16_t id);
const w_rew_t *w_cfg_rew(uint16_t id);
/* (added by core) Parses a "cfg" object straight into the config in use and
 * tidies state, as w_cfg_parse() + w_cfg_apply() would but with no second
 * w_cfg_t (3.7 KB). Returns false and leaves the one in use untouched on
 * malformed input. For the platform to restore a saved config at boot; the
 * sync response is applied this way too. */
bool w_cfg_set_json(const char *json, size_t len);

/* ---- event log (docs/protocol.md, Events) ------------------------------- */
typedef struct {
    uint32_t t;      /* UTC seconds */
    char kind[4];    /* "done", "pn", ... without the terminator if 4 long */
    int32_t a, b, c;
    uint8_t n_list;  /* for "dl": ids in list */
    uint16_t list[8];
} w_event_t;

#define W_LOG_CAP 600 /* events held; the oldest unsent are dropped when full */

/* Appends, stamped with the clock. Urgent kinds ("tkt", "dl") set the urgent
 * flag for the power manager to see. */
void w_log(const char *kind, int32_t a, int32_t b, int32_t c);
void w_log_list(const char *kind, int32_t a, const uint16_t *ids, int n);
uint32_t w_log_first_seq(void); /* sequence number of the oldest held event */
uint32_t w_log_count(void);
bool w_log_get(uint32_t index, w_event_t *out); /* 0 is the oldest */
/* Drops everything below seq (the server's "ack"). */
void w_log_ack(uint32_t seq);
bool w_log_urgent(void);       /* an urgent event is waiting to be sent */
void w_log_clear_urgent(void);
/* (added by core) The log lives in RAM, so a deep sleep loses it unless the
 * platform keeps it: a blob of the held events (12 bytes + 20 per event + 52),
 * with a checksum. w_log_save returns bytes written, 0 if n is too small.
 * w_log_load returns false and leaves the log as it was on a damaged blob.
 * Either order with w_state_load() works: the event numbers are reconciled so
 * that numbering never goes backwards. */
#define W_LOG_BLOB_MAX (W_LOG_CAP * 20 + 64)
size_t w_log_save(uint8_t *buf, size_t n);
bool w_log_load(const uint8_t *buf, size_t n);

/* ---- persistent state ---------------------------------------------------- */
typedef struct {
    uint16_t id;
    uint32_t t;        /* UTC seconds it was finished */
    uint8_t by_timer;
} w_done_t;

typedef struct {
    uint16_t id;
    uint8_t count;
} w_count_t;

typedef struct {
    uint8_t active;     /* 0 none, 1 running, 2 paused */
    uint16_t act_id;
    uint16_t total_s;
    uint32_t end_utc;   /* while running */
    uint16_t left_s;    /* while paused */
} w_timer_t;

typedef struct {
    uint16_t version;
    /* today */
    uint32_t day;                 /* the local date these belong to */
    uint8_t n_done;
    w_done_t done[W_MAX_ACT];
    uint16_t read_min;            /* Track only minutes today */
    uint16_t snake_s;             /* Snake seconds played today */
    uint16_t snake_bonus_s;       /* extra Snake seconds bought today */
    uint8_t deadline_done;        /* the deadline check ran today */
    uint8_t chore_day_counted;    /* today is already in chore_days */
    uint8_t rem_stage[W_MAX_ACT + 2]; /* per reminder: 0 waiting, 1 fired once, 2 finished; last two are wake, bed */
    uint16_t rem_again_at[W_MAX_ACT + 2]; /* minute of day of the second buzz */
    uint32_t steps;               /* today */
    uint16_t active_min;          /* today */
    /* this week */
    uint32_t week;                /* yyyyww */
    uint8_t n_wk;
    w_count_t wk[W_MAX_ACT];      /* days each activity was finished */
    uint8_t chore_days;
    uint8_t n_tkt;
    w_count_t tkt[W_MAX_REW];     /* tickets bought */
    uint8_t egg_hatched;          /* 0 no, 1 yes, 2 + n yes with treat n of the config */
    /* for good */
    int16_t peanuts;
    uint8_t albums;               /* finished albums */
    uint16_t treasures;           /* bit set of the current album */
    uint8_t feeds_dry;            /* feeds since the last treasure */
    uint32_t unlocks;             /* bit set of W_UNLOCK_* */
    uint8_t face_theme, snake_colour, hat; /* chosen looks */
    uint8_t math_level;           /* the Auto level, 1-5 */
    uint8_t brightness;           /* parent setting 0-2; 255 follows the Sheet */
    uint8_t quiet_toggle;         /* parent toggle */
    uint16_t bonus_seq;           /* the last bonus from the Sheet she was given. It sits in what was
                                   * padding, so a state saved by an older version still loads */
    uint32_t first_day;           /* first day anything was logged */
    uint32_t sleep_start, sleep_end; /* last night's, UTC seconds */
    uint32_t rng;
    uint32_t log_next_seq;
    uint32_t msg_last;            /* highest voice message stored */
    char words_day[12];
    w_timer_t timer;
    /* (added by core; internal bookkeeping that must survive deep sleep) */
    uint16_t rem_id[W_MAX_ACT];   /* the activity id each rem_stage slot belongs to */
    uint32_t steps_chip;          /* the motion chip's count at the last w_steps_report() */
    uint32_t steps_logged;        /* today's steps already sent in "stp" events */
    uint16_t active_logged;       /* today's active minutes already sent in "stp" */
    uint32_t steps_min_t;         /* UTC seconds of the last w_steps_minute() */
    uint32_t hour_mark;           /* local hour count last seen, for W_DUE_HOUR */
    uint32_t slp_last;            /* UTC seconds of the last w_sleep_report() */
    uint32_t slp_run_start;       /* start of the still stretch in progress, 0 none */
    uint32_t slp_best_start, slp_best_end; /* longest still stretch tonight so far */
} w_state_t;

/* A new size makes the watch drop its saved state, peanuts and all. */
_Static_assert(sizeof(w_state_t) == 708, "changing w_state_t wipes her progress at the update");

#define W_STATE_VERSION 1

w_state_t *w_state(void);
void w_state_reset(void);                       /* factory fresh */
/* A parent's "Start fresh": peanuts, ticks, tickets, treasures, levels and
 * the rest of her progress go back to nothing. The motion chip's own step
 * count is kept, so steps already walked are not counted again as today's.
 * The lists, the clock and anything stored outside the state stay. Logs
 * "sys" 11. */
void w_state_fresh(void);
/* Blob for the platform to save; size is sizeof(w_state_t) plus a checksum.
 * Returns bytes written, 0 if n is too small. */
size_t w_state_save(uint8_t *buf, size_t n);
/* False (and a reset state) when the blob is missing, damaged or of another
 * version. */
bool w_state_load(const uint8_t *buf, size_t n);
/* Set whenever state changed since the last w_state_clear_dirty(), so the
 * platform writes flash only when needed. */
bool w_state_dirty(void);
void w_state_clear_dirty(void);
/* (added by core) For the UI and platform after they write a field through
 * w_state() themselves (face_theme, hat, brightness, quiet_toggle, msg_last). */
void w_state_mark_dirty(void);
/* (added by core) The size w_state_save() writes. */
#define W_STATE_BLOB_SIZE (sizeof(w_state_t) + 4)

/* Call at least once a minute while awake, and on every wake: rolls the day
 * and the week over (clearing today's and the week's parts), and returns what
 * became due. Safe to call often. */
enum {
    W_DUE_NONE = 0,
    W_DUE_REMINDER = 1 << 0, /* w_remind_current() has the card to show */
    W_DUE_TIMER = 1 << 1,    /* the running timer finished */
    W_DUE_DEADLINE = 1 << 2, /* the must-do deadline passed with items open (already logged) */
    W_DUE_DAY = 1 << 3,      /* a new day started */
    W_DUE_HOUR = 1 << 4,     /* a new hour started: log steps */
};
unsigned w_tick(void);

/* ---- today list ---------------------------------------------------------- */
/* Fills ids with today's activities of one group in Sheet order; returns the
 * count. Track only items are in W_GRP_TRACK. */
int w_today_list(int group, uint16_t *ids, int max);
bool w_today_is_done(uint16_t id);
int w_today_must_total(void);
int w_today_must_done(void);
bool w_today_musts_done(void);     /* true when there are none, too */
int w_today_total(void);           /* must do and practice */
int w_today_done(void);
int w_today_peanuts_earned(void);  /* today */
/* Ticks a Tick item: +1 peanut, logs "done" and "pn". False if it is not a
 * Tick item of today, or already done. */
bool w_today_tick(uint16_t id);
/* Takes a tick back the same day when a peanut is left to give back. */
bool w_today_untick(uint16_t id);

/* ---- timer --------------------------------------------------------------- */
/* Starts act's timer (its Sheet minutes). Replaces a running one. */
bool w_timer_start(uint16_t act_id);
void w_timer_pause(void);
void w_timer_resume(void);
void w_timer_cancel(void);
const w_timer_t *w_timer(void);
int w_timer_left_s(void); /* 0 when none */
/* Called by w_tick() when the end passes, and may be called by the platform
 * right at the wake: finishes the activity. Must do / Practice: marks it done
 * for today, +1 peanut. Track only: adds its minutes to read_min, no peanut.
 * Returns the activity id, 0 if no timer was due. */
uint16_t w_timer_finish_if_due(void);

/* ---- peanuts, Jay, nest -------------------------------------------------- */
int w_peanuts(void);
/* Spends one peanut. *treasure is set to the index 0-11 Jay brought back, or
 * -1. False when there are no peanuts. A treasure comes with chance 1 in 3
 * and always by the 4th feed without one; never a repeat inside an album; the
 * 12th completes the album, which then starts over. */
bool w_jay_feed(int *treasure);
int w_nest_count(void);            /* treasures in the current album */
bool w_nest_has(int index);

/* Peanuts a parent gave from the Sheet's Bonus tab. A sync adds them at once;
 * this is the queue of cards that tell her, in RAM only. With n = 0 it is a
 * free treat ("30 more minutes with friends"): just the card, and the time
 * itself when it is for the games ("30 more minutes of games"). */
typedef struct {
    uint8_t n;
    char why[48];
} w_bonus_t;
bool w_bonus_waiting(void);
bool w_bonus_take(w_bonus_t *out); /* the oldest one, off the queue */

/* ---- tickets ------------------------------------------------------------- */
enum {
    W_TKT_OK = 0,
    W_TKT_LOCKED,     /* today's must-dos are not done */
    W_TKT_WEEKEND,    /* weekend-only ticket on a weekday */
    W_TKT_MAX,        /* bought its most for this week */
    W_TKT_PEANUTS,    /* not enough peanuts */
    W_TKT_UNKNOWN,
};
int w_ticket_check(uint16_t rew_id);
/* Buys it when w_ticket_check() says OK: spends the peanuts, counts it for
 * the week, adds Snake minutes for a Snake ticket, logs "pn" and the urgent
 * "tkt". Returns the same codes. */
int w_ticket_buy(uint16_t rew_id);

/* ---- weekly quest -------------------------------------------------------- */
typedef struct {
    char name[W_NAME_LEN];
    uint8_t have, want;
    uint8_t colour; /* 0 amber, 1 pink, 2 blue, 3 green (chore days) */
} w_quest_row_t;
/* The quest's rows: the activities with a weekly target, then "All must-dos done"
 * (want = 7 minus rest days) when there is at least one Must do in the Sheet.
 * Returns the count (0-4). */
int w_quest_rows(w_quest_row_t *rows, int max);
bool w_quest_complete(void);
int w_quest_days_left(void);       /* days left in the week, today included */
int w_quest_rest_left(void);       /* rest days still unused this week */
/* When the quest is complete and the egg not yet hatched this week: hatches
 * it, picks the next unlock and this week's treat (the list in turn), logs "egg" and returns the W_UNLOCK_* (>= 0).
 * Otherwise -1. */
int w_quest_hatch(void);
int w_quest_next_unlock(void); /* the W_UNLOCK_* the next egg holds */
/* The treat this week's hatched egg held, NULL when there was none. */
const w_treat_t *w_quest_treat(void);

/* Unlocks, in the order eggs give them (one of each kind in turn). */
enum {
    W_UNLOCK_HAT_PARTY, W_UNLOCK_SNAKE_PINK, W_UNLOCK_FACE_GREEN, W_UNLOCK_TRICK_FLIP,
    W_UNLOCK_HAT_CROWN, W_UNLOCK_SNAKE_BLUE, W_UNLOCK_FACE_PURPLE, W_UNLOCK_TRICK_SPIN,
    W_UNLOCK_HAT_BEANIE, W_UNLOCK_SNAKE_AMBER, W_UNLOCK_FACE_CORAL, W_UNLOCK_TRICK_WAVE,
    W_UNLOCK_COUNT
};
bool w_unlocked(int unlock);
const char *w_unlock_name(int unlock); /* "Party hat", "Pink snake", ... */

/* ---- reminders and alarms ------------------------------------------------ */
typedef struct {
    int16_t slot;        /* index into state rem_stage */
    int16_t act_id;      /* activity id, -1 wake-up alarm, -2 bedtime alarm */
    char title[40];      /* "Time for piano", "Good morning", "Bedtime" */
    char detail[40];     /* "5:00 PM, 20 minutes" */
    bool earns_peanut;
    bool is_timer;       /* Start opens the timer */
    bool sound;          /* false: vibration only (quiet mode); the wake-up alarm always sounds */
    bool second;         /* this is the second and last buzz */
} w_reminder_t;

/* The reminder w_tick() reported, valid until it is answered. */
const w_reminder_t *w_remind_current(void);
/* Answers: 1 Start (for a Timer item the timer starts), 2 In 10 minutes, 3
 * the card timed out unanswered. After the first buzz, 2 and 3 arm one more
 * buzz 10 minutes later; after the second, the reminder is finished. Logs
 * "rem". */
void w_remind_answer(int action);
/* The next thing the clock face shows as "Next up": the next reminder or
 * timetable-independent alarm still to come today. False when none. */
bool w_remind_next(char *name, size_t n, int *minute_of_day);
/* Seconds until the model next needs w_tick() (a reminder, a second buzz, the
 * timer's end, the deadline, midnight, the top of the hour), for the power
 * manager's wake timer. Never more than 3600. */
int w_next_wake_s(void);

/* ---- modes --------------------------------------------------------------- */
bool w_quiet_now(void);   /* vibration only: school or bedtime quiet hours, or the parent toggle */
bool w_night_now(void);   /* the bedtime quiet hours; the alarms have no part in it */
bool w_school_now(void);  /* inside school quiet hours */
int w_brightness(void);   /* 0-2: lowest at night, else the parent setting, else the Sheet's */
int w_screen_timeout_s(bool in_game); /* the Sheet's seconds, 15 in a game */
/* May the radio come up for a scheduled sync now? Not at night or in school
 * quiet hours. */
bool w_sync_allowed_now(void);

/* ---- Snake allowance ----------------------------------------------------- */
int w_snake_left_s(void);          /* today's allowance left, bonus included */
void w_snake_played(int seconds);  /* adds play time; logs "snk" */
/* When Snake is back: tomorrow, so the screen says "Back tomorrow". Returns
 * that text or "" while time is left. */
const char *w_snake_back_text(void);

/* ---- Snake game ---------------------------------------------------------- */
#define W_SNAKE_W 15
#define W_SNAKE_H 15
#define W_SNAKE_MAX (W_SNAKE_W * W_SNAKE_H)
enum { W_DIR_UP, W_DIR_RIGHT, W_DIR_DOWN, W_DIR_LEFT };
typedef struct {
    uint8_t x[W_SNAKE_MAX], y[W_SNAKE_MAX]; /* [0] is the head */
    uint16_t len;
    uint8_t dir, next_dir;
    uint8_t food_x, food_y;
    uint8_t grew;     /* set by the last step when a peanut was eaten */
    uint8_t bumped;   /* set by the last step when it bit itself (it was shortened to 3) */
    uint32_t rng;
} w_snake_t;
void w_snake_init(w_snake_t *s, uint32_t seed);
/* A turn for the next step. A reverse (straight back into itself) is ignored. */
void w_snake_turn(w_snake_t *s, int dir);
/* One cell forward. Walls wrap around. Biting itself never ends the game: the
 * snake drops back to 3 long and carries on. */
void w_snake_step(w_snake_t *s);

/* ---- tilt maze ----------------------------------------------------------- */
#define W_MAZE_MAX 7          /* cells per side at most */
#define W_MAZE_ONE 1024       /* one cell */
#define W_MAZE_HOLES 8
#define W_MAZE_BALL_R 225     /* in W_MAZE_ONE units, as are the rest */
#define W_MAZE_WALL_H 51      /* half a wall's thickness */
#define W_MAZE_HOLE_R 250     /* as drawn */
#define W_MAZE_HOLE_CATCH 160 /* the ball's middle this close to a hole's falls in */
#define W_MAZE_GOAL_CATCH 370 /* the ball's middle this far into the goal's square, each way, has arrived */
typedef struct {
    uint8_t n;                               /* cells per side */
    uint8_t wall[W_MAZE_MAX][W_MAZE_MAX];    /* [y][x]: bit 0 a wall on the cell's right, bit 1 one below it */
    uint8_t n_holes;
    uint8_t hole_x[W_MAZE_HOLES], hole_y[W_MAZE_HOLES]; /* the cell each hole is in the middle of */
    uint8_t goal_x, goal_y;
    int32_t x, y;                            /* the ball's middle; the start is the middle of cell 0,0 */
    int32_t vx, vy;                          /* units per second */
    uint8_t fell;                            /* set by a step: the hole it fell into, plus 1 */
    uint8_t won;                             /* set by a step: it reached the goal */
    uint8_t hit;                             /* set by the last step when it struck a wall hard */
    uint32_t rng;
} w_maze_t;
/* Cells per side and holes for a level (1 is the first; they grow to level 8,
 * and stay there).
 * A maze with no room for all its holes has fewer. */
int w_maze_cells(int level);
int w_maze_hole_count(int level);
/* A fresh maze: every cell can be reached, the goal is the cell furthest from
 * the start, and from level 4 some holes sit on the way and must be rolled
 * round. The same seed makes the same maze. */
void w_maze_init(w_maze_t *m, int level, uint32_t seed);
/* The ball back at the start, still. */
void w_maze_start(w_maze_t *m);
/* Rolls the ball for dt_ms with the watch tipped by ax, ay (thousandths of g,
 * right and down the screen positive). Nothing moves once fell or won is set. */
void w_maze_step(w_maze_t *m, int ax_mg, int ay_mg, int dt_ms);
/* Whether the ball may pass from cell x,y to its neighbour in W_DIR_*. */
bool w_maze_open(const w_maze_t *m, int x, int y, int dir);
/* The shortest way from the start to the goal as cell numbers (y * n + x);
 * returns its length, 0 when it does not fit max. */
int w_maze_path(const w_maze_t *m, uint8_t *cells, int max);

/* ---- math game ----------------------------------------------------------- */
typedef struct {
    int a, b;
    char op;        /* '+', '-', 'x', '/' */
    int options[3];
    int answer;     /* index into options */
} w_math_q_t;
/* The level in use: the Sheet's, or the Auto level from state. */
int w_math_level(void);
/* A question for a level, all of them for the head, not paper:
 *   1  two-digit sums and differences within 100, the upper tables (4 to 9 times 6 to 12)
 *   2  the same to 200, the harder tables and dividing by them
 *   3  three-digit sums and differences, 34 x 7, 252 / 7
 *   4  478 + 365, 213 x 4, 36 x 25, 738 / 6, 900 / 25
 *   5  four-digit sums and differences, 23 x 47, 487 x 6, 2472 / 8, 1564 / 23
 * Options are distinct, non-negative, slips she could make, in random order. */
void w_math_make(int level, w_math_q_t *q);
/* Ends a round: logs "mth" and, on Auto, moves the level (9 or 10 right: up;
 * 5 or fewer: down). */
void w_math_round_done(int level, int correct, int seconds);

/* ---- words --------------------------------------------------------------- */
typedef struct {
    char lang[3];       /* "ta" or "en" */
    char word[64];      /* UTF-8 */
    char roman[32];
    char img[24];       /* picture name, "" for none */
    uint16_t iw, ih;
    char opt[3][40];
    uint8_t answer;
} w_word_t;
#define W_MAX_WORDS 2
int w_words_count(void);
const w_word_t *w_word(int i);
/* Parses the "words" object of a sync response and keeps it. */
bool w_words_parse(const char *json, size_t len);
void w_word_answered(int i, bool right); /* logs "wrd" */

/* ---- steps and sleep ----------------------------------------------------- */

/* Counts steps in raw acceleration (thousandths of g, about 20 samples a
 * second, dt_ms since the last one). Says how many steps to add: mostly 0 or
 * 1, several when a walk is first believed. No clock, no model: any one task.
 * Reset after a gap in the samples. */
int w_pedo_sample(int x, int y, int z, int dt_ms);
void w_pedo_reset(void);
/* The platform reports the motion chip's running step count (it resets when
 * the chip does) whenever it reads it; the model keeps today's total. */
void w_steps_report(uint32_t chip_total);
/* Minutes with at least 60 steps count as active. The platform calls this
 * once a minute while awake, or with the steps since the last call on wake. */
void w_steps_minute(uint32_t steps_in_minute);
/* On W_DUE_HOUR: logs "stp" for the hour that ended. */
void w_steps_log_hour(void);
/* Movement-based sleep: the platform reports each hourly wake at night
 * whether the wrist moved since the last report. The model finds the long
 * still stretch and logs "slp" when the bedtime quiet hours end. */
void w_sleep_report(bool moved);
/* True from the 14th day of logging: the Steps screen may show targets. */
bool w_health_targets_on(void);

/* ---- timetable and countdowns ------------------------------------------- */
/* Today's timetable rows in order; *now_index is the row in progress or -1. */
int w_timetable_today(const w_tt_t **rows, int max, int *now_index);
/* The nearest countdown still to come: false when none. */
bool w_countdown_next(char *name, size_t n, int *days);

/* ---- sync ---------------------------------------------------------------- */
typedef struct {
    const char *fw;      /* running version */
    int bat_mv, bat_pct, bat_state;
    bool ota_check;      /* this sync asks for an update */
    const char *power;   /* how it spent its time on battery, for the server's log; NULL or "" for none */
} w_sync_req_t;

/* Writes the POST /v1/sync body. Events are included oldest first until the
 * buffer is nearly full. Returns the length, 0 if n is too small for even an
 * empty body. */
size_t w_sync_build(const w_sync_req_t *req, char *buf, size_t n);

typedef struct {
    bool ok;
    bool cfg_changed, words_changed;
    int n_msgs;
    struct { uint32_t id; uint8_t from; uint32_t t; uint16_t s; uint32_t n; } msgs[5];
    bool ota;
    char ota_ver[16];
    uint32_t ota_size;
    char ota_sha[65];
} w_sync_result_t;

/* Applies a sync response: sets the clock and the DST change, acks the log,
 * applies a new config and new words. Messages and the update offer are
 * returned for the platform to fetch. */
void w_sync_apply(const char *json, size_t len, w_sync_result_t *out);

/* ---- small JSON reader (used by the parsers; exposed for tests) ---------- */
typedef struct {
    const char *p, *end;
} w_json_t;
/* Finds key in the object at *obj and points *val at its value (object,
 * array, string, number). */
bool w_json_find(const w_json_t *obj, const char *key, w_json_t *val);
/* Iterates an array: start with it.p = NULL; each call points *item at the
 * next element. */
bool w_json_next(const w_json_t *arr, w_json_t *it, w_json_t *item);
bool w_json_int(const w_json_t *val, int32_t *out);
bool w_json_i64(const w_json_t *val, int64_t *out);
/* Copies a string value, decoding escapes (\uXXXX to UTF-8), always
 * terminated, cut at a character boundary. */
bool w_json_str(const w_json_t *val, char *out, size_t n);

/* ---- random -------------------------------------------------------------- */
uint32_t w_rand(void);            /* xorshift on state rng, seeded by w_rand_seed */
void w_rand_seed(uint32_t seed);

#ifdef __cplusplus
}
#endif

/* SPDX-License-Identifier: Apache-2.0 */
/* The screen manager and the two-button rules. Portable: it runs the same on
 * the watch (plat/ supplies the port) and in the desktop harness (sim/).
 *
 * One screen is in memory at a time. Opening a screen frees the one before it
 * and builds the new one; a change is an instant cut. Nothing here runs on a
 * regular tick: the only timers are a one-shot for the top of each minute and
 * a one-shot for the screen timeout, so with a still screen the chip can nap.
 *
 * The screen going dark does not lose her place: for W_RESUME_S after it,
 * a button brings back the screen she was on, as she left it (a game is
 * paused meanwhile). Later than that the clock is what she wants.
 *
 * Buttons:
 *   BOOT  hold: talk to Muse (recording starts at the press, from any screen)
 *         short: clock -> Apps, anywhere else -> back
 *   PWR   short: any screen -> clock; on the clock -> screen off
 *   both held 3 s: settings (also a tile in Apps)
 * Touch: swipe right goes back (not in Snake). On the clock each swipe opens
 * the screen on that side: up her list, down messages and the next class,
 * right steps, left Apps.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"
#include "w_core.h"
#include "w_features.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    W_SCR_CLOCK,
    W_SCR_APPS,
    W_SCR_TODAY,
    W_SCR_TIMER,     /* arg: activity id to offer, 0 for the running one */
    W_SCR_JAY,
    W_SCR_NEST,
    W_SCR_WEEK,
    W_SCR_TICKETS,
    W_SCR_TICKET,    /* arg: reward id just bought */
    W_SCR_MATH,
    W_SCR_WORDS,
    W_SCR_SNAKE,
    W_SCR_STEPS,
    W_SCR_SCHOOL,
    W_SCR_COUNTDOWN,
    W_SCR_MESSAGES,
    W_SCR_MUSE,
    W_SCR_CARD,      /* arg: W_CARD_* */
    W_SCR_SETTINGS,
    W_SCR_TORCH,
    W_SCR_MAZE,
    W_SCR_WIFI,      /* the networks around */
    W_SCR_WIFI_KEY,  /* the password of the one picked there */
    W_SCR_COUNT
};

/* Full-screen cards. The low byte is the kind, the rest its detail. */
enum {
    W_CARD_REMINDER = 1, /* w_remind_current() */
    W_CARD_TIMER_DONE,   /* detail: activity id */
    W_CARD_MESSAGE,      /* detail: 0 Dad, 1 Mom */
    W_CARD_HATCH,        /* detail: W_UNLOCK_* */
    W_CARD_TREASURE,     /* detail: treasure 0-11 */
    W_CARD_BONUS,        /* w_bonus_take() */
};
#define W_CARD_ARG(kind, detail) ((kind) | ((int)(detail) << 8))

#define W_RESUME_S 120   /* how long a dark screen keeps her place */

#define W_SCRF_GAME 1    /* the screen timeout is 15 s */
#define W_SCRF_STAY 2    /* the screen stays on until this screen leaves */
#define W_SCRF_NOSWIPE 4 /* a swipe right is not "back" */
#define W_SCRF_THINK 8   /* she is working something out: the screen waits W_THINK_S */
#define W_THINK_S 45

typedef struct {
    const char *name;
    void (*open)(lv_obj_t *root, int arg);
    void (*close)(void);      /* free timers and private state; may be NULL */
    void (*refresh)(void);    /* the minute turned or the model changed; may be NULL */
    bool (*key)(int key);     /* a short press; true when the screen used it; may be NULL */
    bool (*busy)(void);       /* true while the screen must stay on (Muse talking); may be NULL */
    void (*dark)(bool dark);  /* the screen went dark with this screen kept, or came back: stop and
                               * start whatever runs on a timer (a game's clock); may be NULL */
    uint8_t flags;
} w_screen_t;

enum { W_KEY_BOOT, W_KEY_PWR };
/* port->pref keys: the maze's tilt directions, its level, Jay's colour. Stored
 * in this order, so new ones go at the end. */
enum { W_PREF_TILT, W_PREF_MAZE, W_PREF_JAY, W_PREF_COUNT };

/* Vibration patterns: every pulse is 300 ms or shorter. */
enum { W_BUZZ_TAP, W_BUZZ_DONE, W_BUZZ_REMIND, W_BUZZ_ALARM, W_BUZZ_MESSAGE };
enum { W_SND_STOP, W_SND_REMIND, W_SND_ALARM, W_SND_DONE, W_SND_TREASURE };
enum { W_MUSE_IDLE, W_MUSE_LISTEN, W_MUSE_THINK, W_MUSE_SPEAK, W_MUSE_ERROR };
enum { W_SYNC_IDLE, W_SYNC_BUSY, W_SYNC_OK, W_SYNC_FAIL };
enum { W_BAT_USING, W_BAT_CHARGING, W_BAT_FULL };
enum { W_WIFI_IDLE, W_WIFI_BUSY, W_WIFI_OK, W_WIFI_FAIL };

typedef struct {
    char ssid[33];
    int8_t rssi;     /* 0 when it is saved but not around */
    bool saved, on;  /* on: the one in use */
} w_wifi_t;

typedef struct {
    uint32_t id;
    uint8_t from;    /* 0 Dad, 1 Mom */
    uint32_t t;      /* UTC seconds */
    uint16_t secs;
    bool unheard;
} w_vm_t;

/* What the screens need from the machine under them. */
typedef struct {
    int64_t (*utc)(void);
    void (*buzz)(int pattern);
    void (*sound)(int id);
    void (*brightness)(int level);          /* 0-2 */
    void (*dim)(bool on);                   /* half as bright while she only looks at the clock; may be NULL */
    void (*screen_off)(void);               /* the timeout passed or PWR was pressed on the clock */
    void (*talk)(int action);               /* Muse: 1 pressed (start recording), 0 released (send), -1 cancel */
    int (*muse)(char *caption, size_t n, int *level); /* W_MUSE_*, what it said, loudness 0-100 */
    void (*sync_now)(void);                 /* Messages was opened */
    int (*sync_state)(void);                /* W_SYNC_* */
    bool (*vm_record)(int to, int action);  /* voice message: 1 start, 0 stop and send, -1 cancel */
    int (*vm_list)(w_vm_t *out, int max);   /* newest first */
    bool (*vm_play)(uint32_t id);
    const uint8_t *(*word_picture)(int i, int *w, int *h); /* coverage bytes of a Tamil word, or NULL */
    void (*battery)(int *pct, int *mv, int *state);
    const char *(*wifi_name)(void);         /* "" when none is set up */
    void (*wifi_setup)(void);               /* parent settings: start pairing */
    void *(*big_alloc)(size_t n);           /* large, rarely touched memory (PSRAM on the watch) */
    void (*big_free)(void *p);
    /* Settings and the flashlight. Any of these may be NULL. */
    int (*volume)(int set);                 /* 0-100 sets it, -1 only reads; returns the level now */
    uint32_t (*last_sync)(void);            /* UTC seconds of the last good sync, 0 for never */
    const char *(*version)(void);           /* this firmware, "0.1.12" */
    void (*update)(bool ask, char *msg, size_t n); /* ask: check for an update now. msg: where it stands, "" for nothing to say */
    void (*restart)(void);
    void (*torch)(bool on);                 /* the panel at full brightness; off puts the level back */
    /* The tilt maze. Either may be NULL. */
    bool (*tilt)(int mg[3]);                /* the motion sensor's three axes now, in thousandths of g, as the
                                             * chip sits: which one is "down the screen" is the game's to find */
    int (*pref)(int key, int set);          /* a small number the machine keeps: set >= 0 stores it, -1 only
                                             * reads; returns the value now, 0 when never set */
    /* Adding a Wi-Fi network on the watch. Any may be NULL. */
    int (*wifi_list)(w_wifi_t *out, int max, bool fresh, bool *busy); /* called each second while the list shows,
                                             * which keeps Wi-Fi on; fresh: look again. busy: still looking */
    bool (*wifi_join)(const char *ssid, const char *pass); /* saves and joins; false when no room is left */
    int (*wifi_join_state)(char *why, size_t n); /* W_WIFI_*; why: what went wrong. A new network that
                                             * fails is forgotten again */
    void (*wifi_forget)(const char *ssid);
} w_port_t;

void w_ui_init(const w_port_t *port);
const w_port_t *w_port(void);

/* Screen changes happen at the end of the current LVGL pass, so a screen may
 * ask for one from inside its own tap handler. */
void w_ui_open(int id, int arg);     /* go deeper: back returns here */
void w_ui_replace(int id, int arg);  /* take this screen's place */
void w_ui_back(void);
void w_ui_home(void);
int w_ui_current(void);
void w_ui_refresh(void);

/* Raw button edges, from the platform. */
void w_ui_key(int key, bool down);
/* Sets the model's clock from the port, runs w_tick() and shows whatever came
 * due (a reminder, a finished timer). True when a card was opened, which is
 * the platform's cue to turn the screen on. */
bool w_ui_tick(void);
/* The screen was turned on by a button (key, or -1 for another cause). */
void w_ui_wake(int key);
/* The screen went off. */
void w_ui_sleep(void);
/* A voice message came in at a sync. */
void w_ui_message(int from);
/* True while the screen must not time out (Muse talking, a recording). */
bool w_ui_keep_on(void);
bool w_ui_in_game(void);

/* Helpers for screens. */
void w_ui_now(w_time_t *out);                       /* syncs the clock first */
lv_obj_t *w_ui_header(lv_obj_t *root, const char *title); /* header with the time, kept current */
void *w_ui_big_alloc(size_t n);
void w_ui_big_free(void *p);
void w_ui_buzz(int pattern);
void w_ui_sound(int id);                            /* silent in quiet mode, except W_SND_ALARM when asked */
/* Colour of the chosen clock face theme. */
uint32_t w_ui_face_colour(void);
/* Faces 0-5 are colours. 6 is the wizard face: gold, and Jay dresses up. */
#define W_FACE_WIZARD 6
#define W_FACE_COUNT 7
/* What Jay wears: her chosen hat, or the wizard's outfit on that face. */
int w_ui_jay_hat(void);

#ifdef __cplusplus
}
#endif

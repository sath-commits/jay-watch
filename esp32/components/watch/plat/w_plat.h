/* SPDX-License-Identifier: Apache-2.0 */
/* The watch's platform layer on the Waveshare ESP32-S3-Touch-AMOLED-2.06,
 * inside the Muse gadget SDK. This header is private to plat/: one section
 * per module. docs/plat-notes.md says how the pieces fit.
 *
 * Threads, and the one rule between them: the display lock is also the
 * model's lock. core/ and ui/ are single-threaded, so every call into either
 * from a task other than LVGL's happens between w_plat_lock() and
 * w_plat_unlock(). Flash is never touched on the LVGL task or the voice task
 * (their stacks may be in PSRAM); the plat, net and audio tasks do it.
 *
 * Nothing here has run on the board: it was written against the SDK's code,
 * the vendor's examples and the chips' data sheets, and compiled. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sdkconfig.h"
#include "w_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- w_plat.c: start-up, the port, the two service loops ---------------- */
bool w_plat_lock(void);            /* waits; false only if the display never started */
void w_plat_unlock(void);
void w_plat_kick(void);            /* wake the plat task now */
uint32_t w_plat_uptime_s(void);
int w_plat_status(char *out, size_t n);   /* one line of JSON for the ">watch" console command */
void w_plat_ui_refresh(void);      /* any task: redraw the current screen soon */
void w_plat_ui_message(int from);  /* any task: a voice message came in (0 Dad, 1 Mom) */
bool w_plat_ui_started(void);      /* display up and w_ui_init() done */
void *w_big_alloc(size_t n);       /* PSRAM */
void w_big_free(void *p);

/* ---- w_buttons.c: BOOT and PWR edges ------------------------------------ */
void w_buttons_drain(void);        /* LVGL task: queued edges into w_ui_key() */
void w_buttons_forget(void);       /* drop queued edges (the screen went off) */
void w_buttons_listen(void);       /* the screen is on: edges go to the UI again */
uint32_t w_buttons_presses(void);  /* presses seen since boot */

/* ---- w_screen.c: on, off, brightness ------------------------------------ */
void w_screen_init(bool lit);      /* display locked; lit false: a dark start (see w_plat.c) */
void w_screen_brightness(int level);   /* 0-2 */
void w_screen_try_pct(int pct);    /* display locked: 1-100 until the screen next comes on */
void w_screen_dim(bool on);         /* half as bright: the clock, untouched for a while */
void w_screen_torch(bool on);      /* display locked: the flashlight, full brightness until off */
void w_screen_off(void);           /* the UI asked (timeout, or PWR on the clock) */
void w_screen_on(int key);         /* any task: wake, with the key that did it or -1 */
bool w_screen_is_on(void);
uint32_t w_screen_dark_s(void);    /* seconds since it went off, 0 while on */
void w_screen_service(void);       /* LVGL task: follows what was asked */
uint32_t w_screen_awake_s(void);   /* total seconds the screen has been on */

/* ---- w_pair.c: the Muse app's pairing prompts --------------------------- */
void w_pair_setup(void);           /* parent settings: open phone setup */
void w_pair_service(void);         /* LVGL task */
bool w_pair_wants_boot(void);      /* a BOOT press now confirms a pairing */
const char *w_pair_wifi_name(void);

/* ---- w_wifi.c: adding a Wi-Fi network from the watch (LVGL task) --------- */
int w_wifi_list(w_wifi_t *out, int max, bool fresh, bool *busy);
bool w_wifi_join(const char *ssid, const char *pass);
int w_wifi_join_state(char *why, size_t n);
void w_wifi_service(void);

/* ---- w_power.c: rails, and when the chip may sleep ---------------------- */
void w_power_init(void);
void w_power_rail(int aldo, bool on);  /* serialised AXP2101 ALDO switch */
void w_power_service(void);        /* plat task: deep sleep when its time comes */
void w_power_restart(const char *why); /* saves everything, then restarts */
void w_power_hold(bool on);        /* a task has work that must not be cut by deep sleep */
void w_power_load(void);           /* after the store is up: the stay-awake flag */
void w_power_set_awake(bool on);   /* console: keep the chip awake for the USB console (kept in NVS) */
bool w_power_awake_flag(void);
bool w_power_woke_quietly(void);   /* a deep sleep ended on its timer: nobody pressed a button */

/* ---- w_buzz.c: vibration ------------------------------------------------- */
void w_buzz_init(void);
void w_buzz(int pattern);          /* W_BUZZ_*; returns at once */
void w_buzz_service(void);         /* plat task: motor rail off after a pattern */
bool w_buzz_busy(void);

/* ---- w_sound.c: tones and voice-message playback ------------------------ */
void w_sound_init(void);
void w_sound(int id);              /* W_SND_*; returns at once */
bool w_sound_play_file(uint32_t msg_id);   /* a stored voice message */
bool w_sound_busy(void);
bool w_sound_talking(void);        /* a voice message is playing: keep the screen on */
void w_sound_service(void);        /* plat task: starts what was asked for */

/* ---- w_clock.c: wall time ------------------------------------------------ */
void w_rtc_init(void);             /* reads the RTC; before the model is used */
int64_t w_rtc_utc(void);           /* UTC seconds */
/* A sync set the time: keep it, write the RTC chip, save the offset. */
void w_rtc_adopt(int64_t utc, int32_t off_s, int64_t dst_at, int32_t dst_off_s);
bool w_rtc_valid(void);           /* the RTC held a valid time at boot */

/* ---- w_motion.c: steps and stillness ------------------------------------ */
void w_motion_init(void);
void w_motion_service(void);       /* plat task: fetches what the chip collected, when it is time */
int w_motion_next_s(void);         /* seconds until that is next worth doing, at least 1 */
void w_motion_minute(void);        /* plat task, model locked by the callee */
bool w_motion_ok(void);
bool w_motion_axes(int mg[3]);     /* any task: the axes now, thousandths of g */

/* ---- w_store.c: flash ----------------------------------------------------- */
void w_store_init(void);           /* NVS namespace and the file system */
bool w_store_files_ok(void);
void w_store_restore(void);        /* state, log, config, words: model locked by the callee */
void w_store_service(bool force);  /* plat task: saves what changed (debounced) */
void w_store_save_now(void);       /* before a restart or deep sleep */
bool w_store_get_str(const char *key, char *out, size_t n);
bool w_store_set_str(const char *key, const char *value);
bool w_store_get_blob(const char *key, void *out, size_t n);
bool w_store_set_blob(const char *key, const void *data, size_t n);
bool w_store_write_file(const char *path, const void *data, size_t n);   /* through a temporary name */
void *w_store_read_file(const char *path, size_t *n, size_t max);        /* w_big_free() it; one spare zero byte */
#define W_FS "/w"

/* ---- w_net.c: the radio and the sync ------------------------------------ */
void w_net_init(void);
void w_net_sync_now(void);         /* any task */
int w_net_sync_state(void);        /* W_SYNC_* */
void w_net_want_wifi(int seconds);  /* keep Wi-Fi on for this long */
void w_net_muse_soon(void);         /* BOOT was pressed: join now, Muse may be next */
void w_net_service(void);          /* plat task: is a sync due? */
bool w_net_synced_once(void);      /* since boot */
uint32_t w_net_last_sync(void);    /* UTC seconds of the last good sync, 0 for none */
bool w_net_have_server(void);
void w_net_reload_server(void);    /* the console changed the URL or key */
int w_net_next_sync_s(void);       /* seconds until the next scheduled sync */
bool w_net_wifi_seen(void);        /* Wi-Fi was joined at some point since boot */
/* One HTTPS request to the family server. body may be NULL. The response
 * goes to sink (which may be called many times) or is dropped. Returns the
 * HTTP status, or -1 when the server was not reached. */
typedef bool (*w_net_sink_t)(void *arg, const uint8_t *data, size_t n);
int w_net_request(const char *method, const char *path, const char *ctype,
                  const void *body, size_t body_len, w_net_sink_t sink, void *arg, int64_t *total);

/* ---- w_vm.c: voice messages ---------------------------------------------- */
void w_vm_init(void);
bool w_vm_record(int to, int action);          /* port: 1 start, 0 stop and send, -1 cancel */
int w_vm_list(w_vm_t *out, int max);           /* port: newest first */
bool w_vm_play(uint32_t id);                   /* port */
bool w_vm_recording(void);
void w_vm_service(void);                       /* plat task: a new recording to a file, the index */
bool w_vm_fetch(uint32_t id, int from, uint32_t t, int secs, uint32_t bytes);  /* net task */
void w_vm_upload_pending(void);                /* net task */
bool w_vm_has_pending(void);

/* Word pictures share the net task and the file system. */
void w_pics_load(bool fetch);        /* net task: from files, fetching what is missing */
const uint8_t *w_pics_get(int i, int *w, int *h);   /* port */

/* ---- w_ota.c: updates from the family server ----------------------------- */
void w_ota_boot(void);             /* start the self-test if this firmware is on trial */
bool w_ota_check_due(void);        /* this sync is today's update check */
void w_ota_checked(void);
void w_ota_offer(const char *ver, uint32_t size, const char *sha_hex);   /* net task: remember it */
void w_ota_run(void);              /* net task, end of a session: install if the time is right */
void w_ota_service(void);          /* plat task: self-test verdict, restart at a quiet moment */
bool w_ota_on_trial(void);
void w_ota_check_now(void);        /* console, settings: the next sync asks for an update, whatever the day */
void w_ota_status(char *msg, size_t n);   /* where an update stands, in words; "" when there is none */
const char *w_fw_version(void);

/* ---- w_battery.c ---------------------------------------------------------- */
void w_battery(int *pct, int *mv, int *state);   /* port; any may be NULL */
void w_battery_service(void);      /* plat task: the "bat" event every 10 minutes */
bool w_battery_on_usb(void);

/* ---- w_tts.c: where Muse's replies are spoken --------------------------- */
void w_tts_init(void);             /* after the store is up */
bool w_tts_set(bool key, const char *value);   /* console; applies at the next start */
bool w_tts_ready(void);

/* ---- w_console.c is reached through muse_watch_console() ----------------- */

#ifdef __cplusplus
}
#endif

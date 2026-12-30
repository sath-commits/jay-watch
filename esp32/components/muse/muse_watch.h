/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * The seams between the SDK and the kids' watch (components/watch), all of
 * them under CONFIG_WATCH_APP. With it on, the watch is the screen: it
 * provides muse_ui.h's and muse_menu.h's functions in place of muse_ui.c,
 * owns both buttons, and decides when the screen sleeps.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

#if CONFIG_WATCH_APP

/* ---- the SDK provides ---------------------------------------------------- */

/* The board's I2C bus (PMU, RTC, IMU, touch, codecs), from the board file. */
i2c_master_bus_handle_t muse_watch_i2c(void);

/* Display supply off, or on again with the panel's start-up re-run (board
 * file; CONFIG_WATCH_PANEL_POWER_OFF). */
void muse_watch_panel_power(bool on);

/* True once the touch controller answered on I2C (board file). */
bool muse_watch_touch_ok(void);

/* Breaks the input task out of its button wait, so a wake the watch asked for
 * (a reminder) resumes the display at once (muse_input.c). */
void muse_input_kick(void);

/* A second task's sounds, with a buffer of their own: muse_audio_write()
 * shares one with the voice task. Fails while the codecs are closed
 * (muse_audio.c). */
esp_err_t muse_audio_write_aux(const int16_t *mono, size_t frames);

/* True: the voice note being held is dropped at its release instead of sent.
 * The watch sets it when a BOOT hold turns into something else, and clears it
 * at the next press (muse_voice.c). */
void muse_voice_watch_drop(bool drop);

/* One AXP2101 ALDO (1-4) on or off, and the voltage it is set to (muse_pmu.c). */
esp_err_t muse_pmu_set_aldo(int n, bool on);
int muse_pmu_aldo_mv(int n);

/* ---- the watch provides -------------------------------------------------- */

/* A debounced button edge, on the input task: key 0 BOOT, 1 PWR. */
void muse_watch_button(int key, bool down);

/* On battery: whether something needs Wi-Fi now (a sync, Muse, phone setup).
 * Asked by the input task; when it says no, Wi-Fi is off. */
bool muse_watch_wants_wifi(void);

/* Restarts the watch, tidily and soon: the Wi-Fi radio would not start again.
 * From any task. */
void muse_watch_restart(void);

/* Every chunk the voice task reads from the microphone, on that task. */
void muse_watch_mic(const int16_t *mono, size_t frames);

/* A ">watch_..." console line; true when it was one. */
bool muse_watch_console(const char *line);

/* The Muse side chat her turns go to, as a session id, or "" for the main chat.
 * Lives as long as the firmware runs. From any task. */
const char *muse_watch_chat(void);

/* Muse's voice (CONFIG_MUSE_LOCAL_TTS): the TTS server's address and key, from
 * NVS when the console set them, else the build's. "" when there is none. The
 * strings live for as long as the firmware runs. */
const char *muse_watch_tts_url(void);
const char *muse_watch_tts_key(void);

#endif /* CONFIG_WATCH_APP */

#ifdef __cplusplus
}
#endif

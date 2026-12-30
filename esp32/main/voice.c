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

#include "voice.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include "button.h"
#include "config_store.h"
#include "led_status.h"
#include "muse_chat.h"
#include "voice_board.h"
#include "voice_muse_chat.h"
#include "voice_player.h"
#if CONFIG_MUSE_WAKEWORD_ENABLE
#include "muse_wakeword.h"
#endif
#if CONFIG_MUSE_REALTIME_VOICE
#include "muse_voice_call.h"
#include "muse_voice_call_core.h"
#endif
#if CONFIG_MUSE_OTA_PULL
#include "esp_app_desc.h"
#include "ota.h"
#endif

static const char *TAG = "link.voice";

#define KEY_VOLUME          "voice_volume"
#define DEFAULT_VOLUME      60
// Volume change per detent of the dial.
#define VOLUME_STEP         5
// Store a dialled volume once the dial has rested this long.
#define VOLUME_SAVE_MS      2000
#define DIAL_POLL_MS        20

#define CAPTURE_MAX_MS      15000
#define CAPTURE_MIN_MS      300
#define CAPTURE_CHUNK       (VOICE_MIC_RATE / 50)      // 20 ms
#define CAPTURE_MAX         (VOICE_MIC_RATE * CAPTURE_MAX_MS / 1000)
// Keep listening briefly after release so the last word is not clipped.
#define RELEASE_TAIL_MS     250
#define REPLY_CHUNK         (VOICE_PLAYER_RATE / 50)   // 20 ms

typedef enum { EVT_PRESS, EVT_RELEASE } voice_evt_t;

// The last turn's reply played to the end: a follow-up may come without the wake word.
static bool s_reply_ok;

#if CONFIG_MUSE_WAKEWORD_ENABLE
#define VOICE_TASK_STACK    8192    // the wake word model runs on this task
#else
#define VOICE_TASK_STACK    4096
#endif

static QueueHandle_t s_events;
static atomic_bool s_ready;
// When the speaker last heard a press, a wake word or played a reply: updates
// wait until it has been quiet a while.
static _Atomic int64_t s_active_us;

static void mark_active(void) { atomic_store(&s_active_us, esp_timer_get_time()); }
static atomic_int s_volume;

static int load_volume(void) {
    char buf[8];
    if (!config_get_str(KEY_VOLUME, buf, sizeof(buf)) || !buf[0]) return DEFAULT_VOLUME;
    int v = atoi(buf);
    return v < 0 ? 0 : v > 100 ? 100 : v;
}

static bool store_volume(int volume) {
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", volume);
    return config_set_str(KEY_VOLUME, buf);
}

// Set the speaker volume and show it on the ring.
static void apply_volume(int volume) {
    atomic_store(&s_volume, volume);
    voice_board_set_volume(volume);
    led_status_show_volume(volume);
}

// Turns the volume with the dial. On an internal-RAM stack: storing the volume
// writes NVS.
static void dial_task(void *arg) {
    int64_t save_at = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(DIAL_POLL_MS));
        int steps = voice_board_dial_steps();
        if (steps) {
            int volume = atomic_load(&s_volume) + steps * VOLUME_STEP;
            apply_volume(volume < 0 ? 0 : volume > 100 ? 100 : volume);
            save_at = esp_timer_get_time() + VOLUME_SAVE_MS * 1000LL;
        } else if (save_at && esp_timer_get_time() >= save_at) {
            save_at = 0;
            int volume = atomic_load(&s_volume);
            if (store_volume(volume)) ESP_LOGI(TAG, "volume %d", volume);
            else ESP_LOGW(TAG, "volume could not be stored");
        }
    }
}

// Did a press arrive? Releases are dropped.
static bool pressed_again(TickType_t wait) {
    voice_evt_t evt;
    while (xQueueReceive(s_events, &evt, wait) == pdTRUE) {
        if (evt == EVT_PRESS) return true;
        wait = 0;
    }
    return false;
}

// Stream the microphone into the turn until release (plus a tail) or the
// limit. Returns the number of samples, 0 if the capture failed.
static size_t record(void) {
    static int16_t chunk[CAPTURE_CHUNK];
    if (voice_board_mic_start() != ESP_OK) return 0;
    size_t samples = 0;
    int64_t stop_at = 0;
    while (samples < CAPTURE_MAX) {
        voice_evt_t evt;
        if (!stop_at && xQueueReceive(s_events, &evt, 0) == pdTRUE && evt == EVT_RELEASE) {
            stop_at = esp_timer_get_time() + RELEASE_TAIL_MS * 1000LL;
        }
        if (stop_at && esp_timer_get_time() >= stop_at) break;
        int peak = 0;
        size_t got = voice_board_mic_read(chunk, CAPTURE_CHUNK, &peak);
        if (!got) break;
        muse_hatch_turn_audio(chunk, got);
        samples += got;
        led_status_set_level(peak / 12000.0f);
    }
    voice_board_mic_stop();
    if (samples >= CAPTURE_MAX) ESP_LOGI(TAG, "capture limit reached");
    return samples;
}

static bool fail(const char *why) {
    ESP_LOGW(TAG, "turn failed: %s", why);
    led_status_set_voice(LED_VOICE_ERROR);
    return false;
}

// Play the reply as it arrives. Returns true if a new press interrupted it.
static bool reply(void) {
    mark_active();
    static int16_t pcm[REPLY_CHUNK];
    char text[96];
    char incomplete[sizeof(text)] = "";
    bool done = false;
    size_t played = 0;
    int64_t t0 = esp_timer_get_time();
    voice_player_begin();
    for (;;) {
        if (pressed_again(0)) {
            muse_hatch_turn_cancel();
            voice_player_stop();
            return true;
        }
        muse_hatch_ev_t ev;
        while ((ev = muse_hatch_turn_event(text, sizeof(text))) != MUSE_HATCH_EV_NONE) {
            switch (ev) {
            case MUSE_HATCH_EV_HEARD:
                ESP_LOGI(TAG, "heard: %s", text);
                led_status_set_voice(LED_VOICE_THINKING);
                break;
            case MUSE_HATCH_EV_REPLY:
                if (!voice_player_started()) led_status_set_voice(LED_VOICE_BUFFERING);
                break;
            case MUSE_HATCH_EV_DONE:
                done = true;
                strlcpy(incomplete, text, sizeof(incomplete));
                break;
            case MUSE_HATCH_EV_ERROR:
                voice_player_stop();
                return fail(text);
            default:
                break;
            }
        }
        // After DONE the reply's audio is all decoded; drain what's left.
        size_t n = muse_hatch_turn_read(pcm, REPLY_CHUNK, done ? 0 : 20);
        if (n) {
            voice_player_write(pcm, n);
            played += n;
        } else if (done) {
            break;
        }
        if (voice_player_started()) led_status_set_voice(LED_VOICE_SPEAKING);
    }
    voice_player_end();
    while (!voice_player_wait(0)) {
        if (pressed_again(pdMS_TO_TICKS(40))) {
            voice_player_stop();
            return true;
        }
        if (voice_player_started()) led_status_set_voice(LED_VOICE_SPEAKING);
    }
    ESP_LOGI(TAG, "reply: %.1fs of speech, %.1fs total", (double)played / VOICE_PLAYER_RATE,
             (esp_timer_get_time() - t0) / 1e6);
    if (incomplete[0]) return fail(incomplete);
    led_status_set_voice(LED_VOICE_IDLE);
    s_reply_ok = true;
    mark_active();
    return false;
}

#if CONFIG_MUSE_REALTIME_VOICE
// How far the speaker runs behind the player's buffer (DMA), and how long the
// mic stays shut after Muse's voice stops when the call is half duplex.
#define CALL_SPEAKER_LAG_US 80000
#define CALL_TAIL_US        300000
#define CALL_END_WAIT_US    (20LL * 1000000)

// Full duplex only where the XMOS confirms echo cancellation; otherwise the
// mic is shut while Muse is audibly talking.
static bool call_full_duplex(void) {
#if CONFIG_MUSE_REALTIME_VOICE_AEC_DUPLEX
    return voice_board_echo_cancelled();
#else
    return false;
#endif
}

// A realtime call, from a tap until it ends; a press (or the mute switch)
// hangs up. The mic read paces the loop; the player's own task drains the
// reply to the speaker.
static void run_call(void) {
    static int16_t chunk[CAPTURE_CHUNK];
    static int16_t pcm[REPLY_CHUNK];
    char text[96] = "";
    muse_vc_gate_t gate;
    bool duplex = call_full_duplex();
    muse_vc_gate_init(&gate, duplex, CALL_TAIL_US);
    bool live = false, hung_up = false, ended = false;
    int64_t give_up = 0;
    voice_player_stop();
    led_status_set_level(0);
    led_status_set_voice(LED_VOICE_THINKING);
    if (voice_board_mic_start() != ESP_OK) {
        fail("microphone unavailable");
        return;
    }
    voice_player_begin();
    muse_voice_call_start();
    ESP_LOGI(TAG, "call: started (%s duplex)", duplex ? "full" : "half");
    while (!ended) {
        int peak = 0;
        size_t got = voice_board_mic_read(chunk, CAPTURE_CHUNK, &peak);
        int64_t now = esp_timer_get_time();
        // The mute switch is read after the capture and before anything is
        // handed on: a chunk captured while the switch went on is dropped.
        bool muted = voice_board_muted();
        if (got && !muted && live && !hung_up && muse_vc_gate_mic_open(&gate, now)) {
            muse_voice_call_audio(chunk, got);
            led_status_set_level(peak / 12000.0f);
        }
        muse_voice_call_ev_t ev;
        while (!ended && (ev = muse_voice_call_event(text, sizeof(text))) != MUSE_VOICE_CALL_EV_NONE) {
            switch (ev) {
            case MUSE_VOICE_CALL_EV_READY:
                live = true;
                led_status_set_voice(LED_VOICE_LISTENING);
                break;
            case MUSE_VOICE_CALL_EV_ENDED:
                ESP_LOGI(TAG, "call: %s", text);
                ended = true;
                break;
            default:
                break;
            }
        }
        if (ended) break;
        bool press = false;
        voice_evt_t evt;
        while (xQueueReceive(s_events, &evt, 0) == pdTRUE) press |= evt == EVT_PRESS;
        if (!hung_up && (press || muted || !got)) {
            ESP_LOGI(TAG, "call: hanging up (%s)", press ? "press" : muted ? "muted" : "microphone failed");
            hung_up = true;
            give_up = now + CALL_END_WAIT_US;
            muse_voice_call_end();
            voice_player_stop();
            led_status_set_voice(LED_VOICE_THINKING);
        }
        if (hung_up) {
            if (now > give_up) {
                ESP_LOGW(TAG, "call: no word that it ended");
                break;
            }
            if (!got) vTaskDelay(pdMS_TO_TICKS(20));   // no mic to pace the loop
            continue;
        }
        // Move what has arrived to the player (up to 200 ms per pass).
        for (int i = 0; i < 10; i++) {
            bool flushed = false;
            size_t n = muse_voice_call_read(pcm, REPLY_CHUNK, &flushed);
            if (flushed) {
                // The caller barged in: drop what the player still holds.
                voice_player_begin();
                muse_vc_gate_flush(&gate, now);
            }
            if (!n) break;
            int64_t queued = (int64_t)voice_player_queued() * 1000000 / VOICE_PLAYER_RATE;
            muse_vc_gate_playout(&gate, pcm, n, now, queued + CALL_SPEAKER_LAG_US);
            voice_player_write(pcm, n);
        }
        if (live) {
            led_status_set_voice(muse_vc_gate_mic_open(&gate, now) ? LED_VOICE_LISTENING : LED_VOICE_SPEAKING);
        }
    }
    voice_board_mic_stop();
    led_status_set_level(0);
    if (ended && !hung_up) {
        // Muse ended it (a goodbye, say): let what it already said finish.
        bool flushed;
        size_t n;
        while ((n = muse_voice_call_read(pcm, REPLY_CHUNK, &flushed)) > 0) voice_player_write(pcm, n);
        voice_player_end();
        while (!voice_player_wait(0)) {
            if (pressed_again(pdMS_TO_TICKS(40))) break;
        }
    }
    voice_player_stop();
    led_status_set_voice(LED_VOICE_IDLE);
}
#endif

// Returns true if a new press interrupted the turn.
static bool run_turn(void) {
    s_reply_ok = false;
    voice_player_stop();
    led_status_set_level(0);
    led_status_set_voice(LED_VOICE_LISTENING);
    muse_hatch_turn_begin();
    size_t samples = record();
    if (samples < VOICE_MIC_RATE * CAPTURE_MIN_MS / 1000) {
        muse_hatch_turn_cancel();
        if (!samples) return fail("microphone unavailable");
#if CONFIG_MUSE_REALTIME_VOICE
        // A tap: a call, beside holding for a note.
        if (muse_voice_call_ready()) {
            run_call();
            return false;
        }
#endif
        ESP_LOGI(TAG, "press too short");
        led_status_set_voice(LED_VOICE_IDLE);
        return false;
    }
    ESP_LOGI(TAG, "recorded %.1fs", (double)samples / VOICE_MIC_RATE);
    led_status_set_voice(LED_VOICE_TRANSCRIBING);
    muse_hatch_turn_end();
    return reply();
}

#if CONFIG_MUSE_WAKEWORD_ENABLE
// Hands-free turns: "Hey Muse" starts the same voice note as holding the
// button. The voice task owns the mic, so it listens between turns itself:
// each 20 ms chunk goes to the runner (the wake word model), the session core
// (wake, then speech, then silence ends the note) and a 1 s pre-roll ring, so
// the note starts with the wake word. Nothing is listened for while a reply
// plays, so Muse never wakes itself, and the hardware mute switch stops it.
#define WAKE_PRE_FRAMES     VOICE_MIC_RATE              // 1 s of pre-roll
#define WAKE_RECHECK_CHUNKS 50                          // readiness, once a second
// End of speech is judged by loudness against the room's own noise floor: the
// XMOS output's quiet level varies with the room and its gain, and a fixed
// -36 dBFS cutoff sat below it here, so a note ran to its 15 s cap.
#define WAKE_FLOOR_START    300.0f                      // RMS, until the room is measured
#define WAKE_VOICED_RATIO   2.5f                        // about 8 dB over the floor
#define WAKE_VOICED_MAX     4000                        // never so high that speech can't count

static float s_ww_floor = WAKE_FLOOR_START;

static int chunk_rms(const int16_t *pcm, size_t n) {
    if (!n) return 0;
    int64_t sum = 0;
    for (size_t i = 0; i < n; i++) sum += (int32_t)pcm[i] * pcm[i];
    return (int)sqrtf((float)sum / n);
}

// Follows the quiet between words fast and noise that rises slowly (about 4 s).
static void floor_update(int rms) {
    if (rms < s_ww_floor) s_ww_floor = 0.8f * s_ww_floor + 0.2f * rms;
    else s_ww_floor = 0.995f * s_ww_floor + 0.005f * rms;
}

static int voiced_threshold(void) {
    int t = (int)(s_ww_floor * WAKE_VOICED_RATIO);
    if (t < MUSE_WAKEWORD_ENERGY_RMS_DEFAULT) t = MUSE_WAKEWORD_ENERGY_RMS_DEFAULT;
    if (t > WAKE_VOICED_MAX) t = WAKE_VOICED_MAX;
    return t;
}

static ww_runner_t *s_ww;
static muse_wakeword_core_t s_ww_core;
static muse_ww_ring_t s_ww_pre;
static int16_t *s_ww_snap;

// A rising two-note chime when "Hey Muse" is heard, so you know to talk even
// with the ring out of sight. Its own sound is never taken for your speech.
#define CHIME_NOTE_MS       90
#define CHIME_GUARD_MS      250                         // after it, the room settles
#define CHIME_FRAMES        (VOICE_PLAYER_RATE * CHIME_NOTE_MS * 2 / 1000)
#define CHIME_AMPLITUDE     7000.0f

// After a reply, a follow-up can be asked without the wake word for this long.
// Off: loudness alone can't tell a follow-up from other people talking in the
// room or a TV, so in a lived-in kitchen it answered conversations nobody
// meant for it, one after another. Every question starts with "Hey Muse".
#define FOLLOW_UP_ENABLED   0
#define FOLLOW_UP_MS        5000
// The tail of the reply and the room's echo of it: not listened to.
#define FOLLOW_GUARD_MS     800
// A hands-free note with less speech than this is noise (an echo, a clatter):
// it's dropped unsent, and listening goes back to "Hey Muse".
#define MIN_SPEECH_CHUNKS   20                          // 0.4 s of 20 ms chunks

static int16_t *s_chime;
static int64_t s_chime_until_us;
static muse_wakeword_config_t s_ww_cfg, s_ww_follow_cfg;

static void chime_make(void) {
    s_chime = heap_caps_malloc(CHIME_FRAMES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!s_chime) return;
    const int note = CHIME_FRAMES / 2;
    const int fade = VOICE_PLAYER_RATE / 200;           // 5 ms in and out of each note
    for (int i = 0; i < CHIME_FRAMES; i++) {
        int k = i % note;
        float hz = i < note ? 784.0f : 1175.0f;         // G5, then D6
        float env = 1.0f;
        if (k < fade) env = (float)k / fade;
        else if (k > note - fade) env = (float)(note - k) / fade;
        s_chime[i] = (int16_t)(CHIME_AMPLITUDE * env * sinf(2.0f * (float)M_PI * hz * i / VOICE_PLAYER_RATE));
    }
}

static void chime_play(void) {
    if (!s_chime) return;
    voice_player_begin();
    voice_player_write(s_chime, CHIME_FRAMES);
    voice_player_end();                                 // plays on its own; the mic carries on
    s_chime_until_us = esp_timer_get_time() + (CHIME_NOTE_MS * 2 + CHIME_GUARD_MS) * 1000LL;
}

// A second check on each wake: the detector fires as soon as its 5-inference
// mean of the model's wake probabilities crosses the sensitivity cutoff
// (0.22 by default). A real "Hey Muse" keeps climbing past that; TV and room
// talk tend to graze it. So a wake only counts if, within WAKE_CONFIRM_MS of
// firing, that mean reaches WAKE_CONFIRM_SCORE. Every wake logs its score,
// accepted or not, so the bar can be tuned from real use.
#define WAKE_CONFIRM_MS     240
#define WAKE_CONFIRM_SCORE  0.35f
#define WAKE_MEAN_N         5

static float s_ww_probs[WAKE_MEAN_N];
static int s_ww_nprobs, s_ww_head;
static float s_ww_peak;   // highest mean since it was last cleared

// After every inference (30 ms), on this task: track the detector's mean.
static void wake_score(void *ctx, float probability) {
    (void)ctx;
    s_ww_probs[s_ww_head] = probability;
    s_ww_head = (s_ww_head + 1) % WAKE_MEAN_N;
    if (s_ww_nprobs < WAKE_MEAN_N) s_ww_nprobs++;
    if (s_ww_nprobs < WAKE_MEAN_N) return;
    float mean = 0.0f;
    for (int i = 0; i < WAKE_MEAN_N; i++) mean += s_ww_probs[i];
    mean /= WAKE_MEAN_N;
    if (mean > s_ww_peak) s_ww_peak = mean;
}

static void wake_score_reset(void) {
    s_ww_nprobs = s_ww_head = 0;
    s_ww_peak = 0.0f;
}

static bool wake_init(void) {
    int16_t *pre = heap_caps_malloc(WAKE_PRE_FRAMES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    s_ww_snap = heap_caps_malloc(WAKE_PRE_FRAMES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    ww_config_t cfg = {
        .sample_rate_hz = VOICE_MIC_RATE,
#if CONFIG_MUSE_WAKEWORD_SENSITIVITY_LOW
        .sensitivity = WW_SENSITIVITY_LOW,
#elif CONFIG_MUSE_WAKEWORD_SENSITIVITY_HIGH
        .sensitivity = WW_SENSITIVITY_HIGH,
#else
        .sensitivity = WW_SENSITIVITY_DEFAULT,
#endif
        .vad = WW_VAD_ENERGY,
    };
    if (pre && s_ww_snap) s_ww = ww_runner_create(&cfg);
    if (!s_ww) {
        free(pre);
        free(s_ww_snap);
        s_ww_snap = NULL;
        ESP_LOGE(TAG, "no memory for the wake word; push-to-talk only");
        return false;
    }
    muse_ww_ring_init(&s_ww_pre, pre, WAKE_PRE_FRAMES);
    ww_runner_set_score_hook(s_ww, wake_score, NULL);
    s_ww_cfg = (muse_wakeword_config_t){
        .start_timeout_chunks = muse_wakeword_ms_to_chunks(CONFIG_MUSE_WAKEWORD_START_TIMEOUT_MS),
        .end_silence_chunks = muse_wakeword_ms_to_chunks(CONFIG_MUSE_WAKEWORD_END_SILENCE_MS),
        .max_capture_chunks = muse_wakeword_ms_to_chunks(CONFIG_MUSE_WAKEWORD_MAX_CAPTURE_MS),
        .energy_endpointing = true,
    };
    s_ww_follow_cfg = s_ww_cfg;
    s_ww_follow_cfg.start_timeout_chunks = muse_wakeword_ms_to_chunks(FOLLOW_UP_MS);
    muse_wakeword_core_init(&s_ww_core, &s_ww_cfg);
    chime_make();
    ww_runner_set_listening(s_ww, true);
    ESP_LOGI(TAG, "wake word ready: say \"Hey Muse\"");
    return true;
}

// Listens for "Hey Muse" between turns. Returns true once a turn has run
// (hands-free or from the button), false when it can't listen right now (the
// mic is muted, Muse isn't set up or online, or the mic failed).
static bool wake_listen(bool follow_up) {
    static int16_t chunk[CAPTURE_CHUNK];
    s_reply_ok = false;
    if (voice_board_muted() || !muse_hatch_ready()) return false;
    if (voice_board_mic_start() != ESP_OK) return false;
    ww_runner_reset(s_ww);
    wake_score_reset();
    muse_ww_ring_clear(&s_ww_pre);
    // A follow-up starts as if the wake word had just been heard, with longer
    // to begin speaking; once it lapses, listening goes back to "Hey Muse".
    bool following = follow_up;
    muse_wakeword_core_init(&s_ww_core, following ? &s_ww_follow_cfg : &s_ww_cfg);
    if (following) {
        s_chime_until_us = esp_timer_get_time() + FOLLOW_GUARD_MS * 1000LL;
        muse_wakeword_input_t armed = { .event = WW_EVENT_WAKE, .enabled = true };
        muse_wakeword_core_tick(&s_ww_core, &armed);
        ESP_LOGI(TAG, "listening %d s for a follow-up", FOLLOW_UP_MS / 1000);
        led_status_set_level(0);
        led_status_set_voice(LED_VOICE_LISTENING);
    }
    bool capturing = false;
    size_t captured = 0;
    unsigned voiced_chunks = 0;
    unsigned since_check = 0;
    int64_t confirm_until = 0;   // a wake waiting on its score check
    float wake_score_seen = 0.0f;
    for (;;) {
        voice_evt_t evt;
        if (xQueueReceive(s_events, &evt, 0) == pdTRUE && evt == EVT_PRESS) {
            // The button wins: drop any hands-free note and run a normal turn.
            voice_board_mic_stop();
            if (capturing) muse_hatch_turn_cancel();
            while (run_turn()) {
            }
            return true;
        }
        if (!capturing && muse_wakeword_core_state(&s_ww_core) == MUSE_WW_IDLE
            && ++since_check >= WAKE_RECHECK_CHUNKS) {
            since_check = 0;
            if (voice_board_muted() || !muse_hatch_ready()) {
                voice_board_mic_stop();
                led_status_set_voice(LED_VOICE_IDLE);
                return false;
            }
        }
        int peak = 0;
        size_t got = voice_board_mic_read(chunk, CAPTURE_CHUNK, &peak);
        if (!got) {
            voice_board_mic_stop();
            if (capturing) muse_hatch_turn_cancel();
            return false;
        }
        int rms = chunk_rms(chunk, got);
        bool idle = !capturing && muse_wakeword_core_state(&s_ww_core) == MUSE_WW_IDLE;
        if (idle) floor_update(rms);   // measured only between turns, never on the speech itself
        if (idle && !confirm_until) s_ww_peak = 0.0f;   // the peak of this chunk's inferences only
        ww_event_t event = ww_runner_feed(s_ww, chunk, got);
        int64_t now_us = esp_timer_get_time();
        if (event == WW_EVENT_WAKE) {
            // Held back until its score is checked; a second fire meanwhile is the same wake.
            if (idle && !confirm_until) confirm_until = now_us + WAKE_CONFIRM_MS * 1000LL;
            event = WW_EVENT_NONE;
        } else if (confirm_until && now_us >= confirm_until) {
            confirm_until = 0;
            wake_score_seen = s_ww_peak;
            if (wake_score_seen >= WAKE_CONFIRM_SCORE && idle) {
                event = WW_EVENT_WAKE;
            } else {
                ESP_LOGI(TAG, "wake rejected: score %.2f under %.2f", (double)wake_score_seen,
                         (double)WAKE_CONFIRM_SCORE);
            }
        }
        muse_wakeword_input_t in = {
            .event = event,
            .voiced = rms >= voiced_threshold() && esp_timer_get_time() >= s_chime_until_us,
            .enabled = true,
        };
        bool guarded = esp_timer_get_time() < s_chime_until_us;
        if (!capturing && !guarded) muse_ww_ring_push(&s_ww_pre, chunk, got);   // no echo in the pre-roll
        muse_ww_state_t before = muse_wakeword_core_state(&s_ww_core);
        uint32_t act = muse_wakeword_core_tick(&s_ww_core, &in);
        if (before == MUSE_WW_IDLE && muse_wakeword_core_state(&s_ww_core) == MUSE_WW_ARMED) {
            mark_active();
            ESP_LOGI(TAG, "\"Hey Muse\" heard (score %.2f), waiting for speech (room %d, speech over %d)",
                     (double)wake_score_seen, (int)s_ww_floor, voiced_threshold());
            led_status_set_level(0);
            led_status_set_voice(LED_VOICE_LISTENING);
            chime_play();
        }
        if (act & MUSE_WW_ACTION_POST_PTT_DOWN) {
            // Speech followed the wake word: open the turn with the pre-roll,
            // which already holds this chunk.
            if (!muse_hatch_ready()) {
                muse_wakeword_core_abort(&s_ww_core);
                led_status_set_voice(LED_VOICE_IDLE);
                continue;
            }
            captured = muse_ww_ring_snapshot(&s_ww_pre, s_ww_snap, WAKE_PRE_FRAMES);
            muse_hatch_turn_begin();
            muse_hatch_turn_audio(s_ww_snap, captured);
            capturing = true;
            voiced_chunks = 1;
        } else if (capturing) {
            muse_hatch_turn_audio(chunk, got);
            captured += got;
            if (in.voiced) voiced_chunks++;
            led_status_set_level(peak / 12000.0f);
        }
        if (act & MUSE_WW_ACTION_CANCELLED) {
            if (capturing) muse_hatch_turn_cancel();
            capturing = false;
            ESP_LOGI(TAG, "%s", following ? "no follow-up; listening for \"Hey Muse\"" : "wake ignored (no speech followed)");
            led_status_set_voice(LED_VOICE_IDLE);
            muse_ww_ring_clear(&s_ww_pre);
            if (following) {
                following = false;
                muse_wakeword_core_init(&s_ww_core, &s_ww_cfg);
            }
            continue;
        }
        if ((act & MUSE_WW_ACTION_POST_PTT_UP) && capturing && voiced_chunks < MIN_SPEECH_CHUNKS) {
            muse_hatch_turn_cancel();
            capturing = false;
            ESP_LOGI(TAG, "hands-free note dropped: %.1fs of speech is too little; listening for \"Hey Muse\"",
                     voiced_chunks * (double)CAPTURE_CHUNK / VOICE_MIC_RATE);
            led_status_set_voice(LED_VOICE_IDLE);
            muse_ww_ring_clear(&s_ww_pre);
            following = false;
            muse_wakeword_core_init(&s_ww_core, &s_ww_cfg);
            continue;
        }
        if ((act & MUSE_WW_ACTION_POST_PTT_UP) && capturing) {
            voice_board_mic_stop();
            bool capped = captured >= (size_t)VOICE_MIC_RATE * CONFIG_MUSE_WAKEWORD_MAX_CAPTURE_MS / 1000;
            ESP_LOGI(TAG, "hands-free note: %.1fs (%.1fs of speech), ended by %s", (double)captured / VOICE_MIC_RATE,
                     voiced_chunks * (double)CAPTURE_CHUNK / VOICE_MIC_RATE,
                     capped ? "the time limit (silence not heard)" : "silence");
            led_status_set_voice(LED_VOICE_TRANSCRIBING);
            muse_hatch_turn_end();
            if (reply()) {
                while (run_turn()) {
                }
            }
            return true;
        }
    }
}
#endif

// Runs on the button task. Claims the press only when a turn can run, so the
// button keeps its setup role otherwise.
static bool on_press(bool pressed) {
    if (pressed) {
        if (!atomic_load(&s_ready) || voice_board_muted()) return false;
        voice_hatch_refresh();
        if (!muse_hatch_ready()) return false;
    }
    mark_active();
    voice_evt_t evt = pressed ? EVT_PRESS : EVT_RELEASE;
    xQueueSend(s_events, &evt, 0);
    return true;
}

#if CONFIG_MUSE_OTA_PULL
// Over-the-air updates from the TTS server (see ota_pull_check): a first look
// a couple of minutes after boot, then hourly, each only once the speaker has
// been quiet for OTA_IDLE_MS, as installing ends in a reboot.
#define OTA_FIRST_MS    (2 * 60 * 1000)
#define OTA_EVERY_MS    (60 * 60 * 1000)
#define OTA_IDLE_MS     (2 * 60 * 1000)
#define OTA_RETRY_MS    (30 * 1000)

static void ota_checked(const ota_event_t *ev, void *user) {
    (void)user;
    if (ev->result == OTA_RESULT_FAILED) {
        ESP_LOGW(TAG, "update check failed: %s", ev->detail ? ev->detail : "unknown");
    } else if (ev->result == OTA_RESULT_SKIPPED) {
        ESP_LOGI(TAG, "firmware %s is up to date (server has %s)",
                 ev->running_version ? ev->running_version : "?",
                 ev->new_version ? ev->new_version : "none");
    }
}

static void ota_pull_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "firmware %s; checking for updates hourly",
             esp_app_get_description()->version);
    vTaskDelay(pdMS_TO_TICKS(OTA_FIRST_MS));
    for (;;) {
        int64_t quiet_ms = (esp_timer_get_time() - atomic_load(&s_active_us)) / 1000;
        if (quiet_ms < OTA_IDLE_MS || !muse_hatch_ready()) {
            vTaskDelay(pdMS_TO_TICKS(OTA_RETRY_MS));
            continue;
        }
        ota_pull_check(ota_checked, NULL);
        vTaskDelay(pdMS_TO_TICKS(OTA_EVERY_MS));
    }
}
#endif

static void voice_task(void *arg) {
    if (voice_board_init() != ESP_OK || voice_player_init() != ESP_OK) {
        ESP_LOGE(TAG, "audio hardware unavailable; voice chat disabled");
        vTaskSuspend(NULL);
        return;
    }
    voice_board_set_volume(atomic_load(&s_volume));
    atomic_store(&s_ready, true);
    if (xTaskCreate(dial_task, "dial", 3072, NULL, 3, NULL) != pdPASS) {
        ESP_LOGW(TAG, "no memory for the dial");
    }
    ESP_LOGI(TAG, "ready");

#if CONFIG_MUSE_WAKEWORD_ENABLE
    bool wake = wake_init();
    bool follow_up = false;
#else
    bool wake = false;
#endif
    for (;;) {
#if CONFIG_MUSE_WAKEWORD_ENABLE
        // Between turns, listen for "Hey Muse"; when that can't run (muted,
        // offline), wait for the button and try listening again shortly.
        if (wake && wake_listen(follow_up)) {
            follow_up = FOLLOW_UP_ENABLED && s_reply_ok;   // the reply played through: a follow-up needs no wake word
            continue;
        }
        follow_up = false;
#endif
        if (!pressed_again(wake ? pdMS_TO_TICKS(500) : portMAX_DELAY)) continue;
        while (run_turn()) {
        }
#if CONFIG_MUSE_WAKEWORD_ENABLE
        follow_up = FOLLOW_UP_ENABLED && s_reply_ok;
#endif
    }
}

void voice_init(void) {
    s_events = xQueueCreate(8, sizeof(voice_evt_t));
    if (!s_events) {
        ESP_LOGE(TAG, "no memory for voice chat");
        return;
    }
    atomic_store(&s_volume, load_volume());
    voice_hatch_refresh();
    muse_hatch_start();
    // The stack is in PSRAM, so the task must not touch flash (NVS): pairing
    // needs an 8 KB internal block for its TLS task.
    if (xTaskCreateWithCaps(voice_task, "voice", VOICE_TASK_STACK, NULL, 4, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "failed to start voice chat");
        return;
    }
    button_set_press_cb(on_press);
#if CONFIG_MUSE_OTA_PULL
    // Only schedules: ota_pull_check runs the download on a task of its own.
    if (xTaskCreateWithCaps(ota_pull_task, "ota_pull", 3072, NULL, 2, NULL, MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGW(TAG, "no memory for update checks");
    }
#endif
}

cJSON *voice_configure_command(cJSON *params) {
    cJSON *volume = cJSON_GetObjectItem(params, "volume");
    const char *why = NULL;
    if (volume) {
        if (!cJSON_IsNumber(volume) || volume->valueint < 0 || volume->valueint > 100) {
            why = "volume must be 0-100";
        } else {
            if (!store_volume(volume->valueint)) why = "volume could not be stored";
            else if (atomic_load(&s_ready)) apply_volume(volume->valueint);
            else atomic_store(&s_volume, volume->valueint);
        }
    }

    cJSON *result = cJSON_CreateObject();
    if (why) {
        cJSON_AddBoolToObject(result, "ok", false);
        cJSON *error = cJSON_CreateObject();
        cJSON_AddStringToObject(error, "code", "invalid_params");
        cJSON_AddStringToObject(error, "message", why);
        cJSON_AddItemToObject(result, "error", error);
        return result;
    }
    cJSON_AddBoolToObject(result, "ok", true);
    cJSON_AddNumberToObject(result, "volume", atomic_load(&s_volume));
    return result;
}

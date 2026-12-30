/* SPDX-License-Identifier: Apache-2.0 */
/* The watch's own sounds: four short tunes (reminder, alarm, done, treasure)
 * and voice-message playback, through the SDK's speaker path.
 *
 * w_sound() and w_sound_play_file() only leave a request and return. The
 * plat task picks it up (w_sound_service), reads a voice message's file into
 * PSRAM, and starts a short-lived task that plays and then ends itself; it
 * takes 4 KB of internal RAM only while something sounds. A new request, or
 * W_SND_STOP, cuts the one playing. Tunes are worked out as they play: no
 * sample data in flash.
 *
 * The speaker is Muse's first: nothing of ours starts or carries on while a
 * Muse turn is under way (muse_state_mode() is not idle). The samples go out
 * through muse_audio_write_aux(), which has a buffer of its own, so the voice
 * task reading the microphone at the same time is not disturbed.
 *
 * Codecs and amplifier: in stage 1 the SDK keeps them open whenever the watch
 * is awake and closes them when the screen goes off on battery, so they are
 * not "on only while sounding". A sound asked for with the screen off (an
 * alarm) waits up to 1.5 s for them to open, which the wake that comes with
 * the card starts.
 *
 * Unverified: nothing was heard. Loudness follows the SDK's volume setting
 * and its speaker switch (off mutes these too, the alarm included). The
 * tunes' notes were chosen on paper. */
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "muse_audio.h"
#include "muse_state.h"
#include "muse_voice.h"
#include "muse_watch.h"
#include "w_adpcm.h"
#include "w_plat.h"

static const char *TAG = "w_sound";

#define TASK_STACK 4096
#define CODEC_WAIT_MS 1500
#define MSG_MAX_BYTES (1536 * 1024)
#define LEVEL 11000.0f           /* peak, of 32767: the volume setting scales it further */
#define ATTACK 64                /* samples: 4 ms */
#define RELEASE 480              /* samples: 30 ms */
#define TAIL_MS 60               /* silence after the last note, to push it out of the I2S buffers */

typedef struct {
    uint16_t hz;   /* 0: a rest */
    uint16_t ms;   /* 0: the end */
} note_t;

static const note_t TUNE_REMIND[] = { { 880, 150 }, { 0, 50 }, { 1175, 260 }, { 0, 0 } };
static const note_t TUNE_ALARM[] = {
    { 1047, 150 }, { 1319, 150 }, { 0, 110 }, { 1047, 150 }, { 1319, 150 }, { 0, 110 },
    { 1047, 150 }, { 1319, 150 }, { 0, 110 }, { 1047, 150 }, { 1568, 300 }, { 0, 0 },
};
static const note_t TUNE_DONE[] = { { 784, 110 }, { 988, 110 }, { 1319, 240 }, { 0, 0 } };
static const note_t TUNE_TREASURE[] = { { 1319, 90 }, { 1568, 90 }, { 2093, 90 }, { 2637, 280 }, { 0, 0 } };

static atomic_int s_want;          /* a W_SND_* asked for, 0 none */
static atomic_uint s_want_msg;     /* a voice message asked for, 0 none */
static atomic_bool s_abort;
static atomic_bool s_busy;         /* the audio task exists */
static atomic_bool s_talking;      /* and it is playing a voice message */

static struct {
    const note_t *tune;
    uint8_t *wav;                  /* PSRAM; the task frees it */
    w_adpcm_wav_t info;
} s_job;

static bool cut(void)
{
    return atomic_load(&s_abort) || muse_state_mode(NULL) != MUSE_MODE_IDLE;
}

static bool play_silence(int ms)
{
    int16_t buf[MUSE_AUDIO_CHUNK];
    memset(buf, 0, sizeof(buf));
    for (int left = ms * (MUSE_AUDIO_RATE / 1000); left > 0 && !cut(); left -= MUSE_AUDIO_CHUNK) {
        size_t n = left > MUSE_AUDIO_CHUNK ? MUSE_AUDIO_CHUNK : (size_t)left;
        if (muse_audio_write_aux(buf, n) != ESP_OK) {
            return false;
        }
    }
    return true;
}

static void play_tune(const note_t *tune)
{
    int16_t buf[MUSE_AUDIO_CHUNK];
    for (const note_t *note = tune; note->ms && !cut(); note++) {
        if (note->hz == 0) {
            if (!play_silence(note->ms)) {
                return;
            }
            continue;
        }
        int total = note->ms * (MUSE_AUDIO_RATE / 1000);
        float step = 2.0f * (float)M_PI * (float)note->hz / (float)MUSE_AUDIO_RATE;
        float phase = 0;
        for (int at = 0; at < total && !cut();) {
            int n = total - at > MUSE_AUDIO_CHUNK ? MUSE_AUDIO_CHUNK : total - at;
            for (int i = 0; i < n; i++, at++) {
                float env = 1.0f;
                if (at < ATTACK) {
                    env = (float)at / ATTACK;
                } else if (total - at < RELEASE) {
                    env = (float)(total - at) / RELEASE;
                }
                buf[i] = (int16_t)(LEVEL * env * sinf(phase));
                phase += step;
                if (phase > 2.0f * (float)M_PI) {
                    phase -= 2.0f * (float)M_PI;
                }
            }
            if (muse_audio_write_aux(buf, (size_t)n) != ESP_OK) {
                return;
            }
        }
    }
    play_silence(TAIL_MS);
}

static void play_message(const uint8_t *wav, const w_adpcm_wav_t *info)
{
    int16_t *pcm = w_big_alloc(W_ADPCM_BLOCK_SAMPLES * sizeof(int16_t));
    if (!pcm) {
        return;
    }
    size_t left = info->samples;
    for (size_t off = 0; off < info->data_len && left > 0 && !cut(); off += W_ADPCM_BLOCK) {
        size_t bytes = info->data_len - off > W_ADPCM_BLOCK ? W_ADPCM_BLOCK : info->data_len - off;
        size_t n = w_adpcm_decode_block(wav + info->data_off + off, bytes, pcm, W_ADPCM_BLOCK_SAMPLES);
        n = n > left ? left : n;
        left -= n;
        for (size_t at = 0; at < n && !cut(); at += MUSE_AUDIO_CHUNK) {
            size_t chunk = n - at > MUSE_AUDIO_CHUNK ? MUSE_AUDIO_CHUNK : n - at;
            if (muse_audio_write_aux(pcm + at, chunk) != ESP_OK) {
                left = 0;
                break;
            }
        }
    }
    w_big_free(pcm);
    play_silence(TAIL_MS);
}

static void audio_task(void *arg)
{
    (void)arg;
    /* With the screen off on battery the codecs are closed; the wake that
     * comes with a card opens them within a moment. */
    for (int waited = 0; muse_voice_resting() && waited < CODEC_WAIT_MS && !atomic_load(&s_abort); waited += 20) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (!muse_voice_resting() && !cut()) {
        if (s_job.wav) {
            atomic_store(&s_talking, true);
            play_message(s_job.wav, &s_job.info);
        } else if (s_job.tune) {
            play_tune(s_job.tune);
        }
    }
    w_big_free(s_job.wav);
    s_job.wav = NULL;
    s_job.tune = NULL;
    atomic_store(&s_talking, false);
    atomic_store(&s_busy, false);
    w_plat_kick();   /* a request that came meanwhile starts now */
    vTaskDelete(NULL);
}

void w_sound_init(void)
{
}

void w_sound(int id)
{
    if (id == W_SND_STOP) {
        atomic_store(&s_want, 0);
        atomic_store(&s_want_msg, 0);
        atomic_store(&s_abort, true);
        return;
    }
    if (id < W_SND_REMIND || id > W_SND_TREASURE) {
        return;
    }
    atomic_store(&s_want_msg, 0);
    atomic_store(&s_want, id);
    if (atomic_load(&s_busy)) {
        atomic_store(&s_abort, true);   /* the newer sound takes over */
    }
    w_plat_kick();
}

bool w_sound_play_file(uint32_t msg_id)
{
    if (msg_id == 0) {
        return false;
    }
    atomic_store(&s_want, 0);
    atomic_store(&s_want_msg, msg_id);
    if (atomic_load(&s_busy)) {
        atomic_store(&s_abort, true);
    }
    w_plat_kick();
    return true;
}

bool w_sound_busy(void)
{
    return atomic_load(&s_busy) || atomic_load(&s_want) != 0 || atomic_load(&s_want_msg) != 0;
}

bool w_sound_talking(void)
{
    return atomic_load(&s_talking) || atomic_load(&s_want_msg) != 0;
}

void w_sound_service(void)
{
    if (atomic_load(&s_busy)) {
        return;
    }
    /* Cleared before the requests are taken: a stop that lands after this
     * line still cuts what is about to start. */
    atomic_store(&s_abort, false);
    uint32_t msg = atomic_exchange(&s_want_msg, 0);
    int snd = atomic_exchange(&s_want, 0);
    if (msg == 0 && snd == 0) {
        return;
    }
    memset(&s_job, 0, sizeof(s_job));
    if (msg != 0) {
        char path[48];
        size_t len = 0;
        snprintf(path, sizeof(path), W_FS "/vm/%u.wav", (unsigned)msg);
        uint8_t *wav = w_store_read_file(path, &len, MSG_MAX_BYTES);
        if (!wav || !w_adpcm_wav_parse(wav, len, &s_job.info)) {
            ESP_LOGW(TAG, "message %u would not load", (unsigned)msg);
            w_big_free(wav);
            return;
        }
        s_job.wav = wav;
    } else {
        s_job.tune = snd == W_SND_REMIND ? TUNE_REMIND : snd == W_SND_ALARM ? TUNE_ALARM :
                     snd == W_SND_DONE ? TUNE_DONE : TUNE_TREASURE;
    }
    atomic_store(&s_busy, true);
    if (xTaskCreate(audio_task, "w_sound", TASK_STACK, NULL, 5, NULL) != pdPASS) {
        ESP_LOGW(TAG, "no memory to play a sound");
        w_big_free(s_job.wav);
        s_job.wav = NULL;
        atomic_store(&s_busy, false);
    }
}

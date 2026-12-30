/* SPDX-License-Identifier: Apache-2.0 */
/* Voice messages to and from Dad and Mom, and the Tamil word pictures (they
 * share the net task and the file system).
 *
 * Recording: the SDK's voice task is the only reader of the microphone, and
 * it reads all the time the watch is awake. muse_watch_mic() gets every 20 ms
 * chunk on that task; while a recording is on it packs them into IMA ADPCM
 * blocks in a PSRAM buffer (60 s at most: 471 blocks, 482 KB). Nothing on
 * that task touches flash. At the release the buffer gets its WAV header and
 * goes to the outbox; the plat task writes it to /w/out and asks for a sync,
 * and the net task uploads what is in /w/out, oldest first, deleting each
 * file the server took. So a message recorded away from Wi-Fi goes when the
 * watch is home.
 *
 * Arriving: each sync names up to five new messages. The net task fetches
 * each into /w/vm/<id>.wav, adds it to the index (the newest 8 are kept) and
 * tells the UI, which shows the card. Playing is w_sound.c's.
 *
 * Word pictures: fetched by name at the sync that brought the words, kept in
 * /w/pic and held decoded in PSRAM, so the screen never waits for flash.
 *
 * Unverified: none of this ran on the board. The microphone path and its
 * level are the SDK's (the same one Muse's voice notes use); whether a voice
 * is clear at 4 bits a sample through this microphone has to be heard. */
#include <dirent.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "muse_state.h"
#include "muse_voice.h"
#include "muse_watch.h"
#include "w_adpcm.h"
#include "w_plat.h"

static const char *TAG = "w_vm";

#define REC_MAX_S 60
#define REC_MAX_BLOCKS ((REC_MAX_S * W_ADPCM_RATE + W_ADPCM_BLOCK_SAMPLES - 1) / W_ADPCM_BLOCK_SAMPLES)
#define REC_WAV_MAX (W_ADPCM_WAV_HEADER + REC_MAX_BLOCKS * W_ADPCM_BLOCK)
#define REC_PCM_BYTES ((W_ADPCM_BLOCK_SAMPLES + 1) * sizeof(int16_t))
#define REC_MIN_SAMPLES (W_ADPCM_RATE / 2)      /* under half a second is not a message */
#define MSG_MAX_BYTES (1536 * 1024)             /* a parent's message: a little over three minutes */
#define KEEP 8                                  /* arrived messages kept */
#define OUT_DIR W_FS "/out"
#define VM_DIR W_FS "/vm"
#define PIC_DIR W_FS "/pic"
#define INDEX_FILE VM_DIR "/index.bin"
#define INDEX_MAGIC 0x314d5657u                 /* "WVM1" */
#define PIC_MAX_W 354
#define PIC_MAX_H 120
#define PIC_HEADER 8
#define PIC_MAX_BYTES (PIC_HEADER + PIC_MAX_W * PIC_MAX_H)

/* ---- recording ------------------------------------------------------------- */

static SemaphoreHandle_t s_rec_lock;
static atomic_bool s_rec_on;
static struct {
    uint8_t *mem;        /* one PSRAM block: the PCM block being filled, then the WAV */
    int16_t *pcm;
    uint8_t *wav;
    size_t blocks, fill, samples;
    w_adpcm_t coder;
    int to;
} s_rec;

/* The outbox: one finished recording waiting for the plat task (or, with no
 * file system, for the net task). 0 empty, 1 ready, 2 being handled. */
enum { OUT_EMPTY, OUT_READY, OUT_TAKEN };
static atomic_int s_out_state;
static atomic_bool s_out_new;    /* the plat task has not looked at it yet */
static struct {
    uint8_t *mem, *wav;
    size_t len;
    int to, secs;
} s_out;
static atomic_int s_out_files;   /* files waiting in /w/out */

void muse_watch_mic(const int16_t *mono, size_t frames)
{
    if (!atomic_load(&s_rec_on) || xSemaphoreTake(s_rec_lock, 0) != pdTRUE) {
        return;
    }
    if (atomic_load(&s_rec_on)) {
        while (frames && s_rec.blocks < REC_MAX_BLOCKS) {
            size_t n = W_ADPCM_BLOCK_SAMPLES - s_rec.fill;
            n = n > frames ? frames : n;
            memcpy(s_rec.pcm + s_rec.fill, mono, n * sizeof(int16_t));
            s_rec.fill += n;
            s_rec.samples += n;
            mono += n;
            frames -= n;
            if (s_rec.fill == W_ADPCM_BLOCK_SAMPLES) {
                w_adpcm_encode_block(&s_rec.coder, s_rec.pcm,
                                     s_rec.wav + W_ADPCM_WAV_HEADER + s_rec.blocks * W_ADPCM_BLOCK);
                s_rec.blocks++;
                s_rec.fill = 0;
            }
        }
    }
    xSemaphoreGive(s_rec_lock);
}

bool w_vm_recording(void)
{
    return atomic_load(&s_rec_on);
}

static bool rec_start(int to)
{
    /* The microphone is only read while the SDK's voice task idles awake:
     * not during a Muse turn, and not with the codecs closed. */
    if (atomic_load(&s_rec_on) || atomic_load(&s_out_state) != OUT_EMPTY ||
        muse_state_mode(NULL) != MUSE_MODE_IDLE || muse_voice_resting()) {
        return false;
    }
    uint8_t *mem = w_big_alloc(REC_PCM_BYTES + REC_WAV_MAX);
    if (!mem) {
        return false;
    }
    xSemaphoreTake(s_rec_lock, portMAX_DELAY);
    memset(&s_rec, 0, sizeof(s_rec));
    s_rec.mem = mem;
    s_rec.pcm = (int16_t *)mem;
    s_rec.wav = mem + REC_PCM_BYTES;
    s_rec.to = to ? 1 : 0;
    atomic_store(&s_rec_on, true);
    xSemaphoreGive(s_rec_lock);
    return true;
}

static bool rec_stop(bool send)
{
    if (!atomic_load(&s_rec_on)) {
        return false;
    }
    xSemaphoreTake(s_rec_lock, portMAX_DELAY);
    atomic_store(&s_rec_on, false);
    xSemaphoreGive(s_rec_lock);   /* the tap sees it off: s_rec is ours now */

    if (!send || s_rec.samples < REC_MIN_SAMPLES) {
        w_big_free(s_rec.mem);
        s_rec.mem = NULL;
        return false;
    }
    if (s_rec.fill > 0 && s_rec.blocks < REC_MAX_BLOCKS) {
        /* The last, part-filled block: hold its final sample to the end. */
        int16_t last = s_rec.pcm[s_rec.fill - 1];
        for (size_t i = s_rec.fill; i < W_ADPCM_BLOCK_SAMPLES; i++) {
            s_rec.pcm[i] = last;
        }
        w_adpcm_encode_block(&s_rec.coder, s_rec.pcm, s_rec.wav + W_ADPCM_WAV_HEADER + s_rec.blocks * W_ADPCM_BLOCK);
        s_rec.blocks++;
    }
    w_adpcm_wav_header(s_rec.wav, (uint32_t)s_rec.blocks);
    int secs = (int)((s_rec.samples + W_ADPCM_RATE / 2) / W_ADPCM_RATE);
    s_out.mem = s_rec.mem;
    s_out.wav = s_rec.wav;
    s_out.len = W_ADPCM_WAV_HEADER + s_rec.blocks * W_ADPCM_BLOCK;
    s_out.to = s_rec.to;
    s_out.secs = secs < 1 ? 1 : secs;
    s_rec.mem = NULL;
    atomic_store(&s_out_state, OUT_READY);
    atomic_store(&s_out_new, true);
    /* "A voice message was sent" (docs/protocol.md): 1 Dad, 2 Mom. The
     * caller is the UI, which holds the model's lock. */
    w_log("vm", s_out.to + 1, s_out.secs, 0);
    w_plat_kick();
    return true;
}

bool w_vm_record(int to, int action)
{
    if (!s_rec_lock) {
        return false;
    }
    if (action == 1) {
        return rec_start(to);
    }
    return rec_stop(action == 0);
}

/* ---- sending ---------------------------------------------------------------- */

static void out_release(void)
{
    w_big_free(s_out.mem);
    s_out.mem = NULL;
    atomic_store(&s_out_state, OUT_EMPTY);
}

/* Plat task: the outbox to a file, then a sync to send it. */
static void out_to_file(void)
{
    int ready = OUT_READY;
    if (!atomic_compare_exchange_strong(&s_out_state, &ready, OUT_TAKEN)) {
        return;
    }
    if (!w_store_files_ok()) {
        atomic_store(&s_out_state, OUT_READY);   /* the net task sends it from memory */
        w_net_sync_now();
        return;
    }
    static uint32_t serial;
    int64_t utc = w_rtc_utc();
    char path[64];
    snprintf(path, sizeof(path), OUT_DIR "/%010u%02u-%d-%d.wav", (unsigned)(utc > 0 ? utc : w_plat_uptime_s()),
             (unsigned)(serial++ % 100), s_out.to + 1, s_out.secs);
    if (w_store_write_file(path, s_out.wav, s_out.len)) {
        atomic_fetch_add(&s_out_files, 1);
        out_release();
    } else {
        atomic_store(&s_out_state, OUT_READY);   /* flash is full or failing: try from memory */
    }
    w_net_sync_now();
}

/* One upload. 1 sent or refused for good, 0 try again later. */
static int upload(const uint8_t *wav, size_t len, int to, int secs)
{
    char path[48];
    snprintf(path, sizeof(path), "/v1/voice?to=%d&s=%d", to, secs);
    int status = w_net_request("POST", path, "audio/wav", wav, len, NULL, NULL, NULL);
    if (status == 200) {
        ESP_LOGI(TAG, "sent a %d s message", secs);
        return 1;
    }
    if (status == 400 || status == 413) {
        ESP_LOGW(TAG, "the server refused a message (%d): dropped", status);
        return 1;
    }
    ESP_LOGW(TAG, "message not sent (%d)", status);
    return 0;
}

static int by_name(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

void w_vm_upload_pending(void)
{
    if (w_store_files_ok()) {
        enum { BATCH = 6, NAME = 40 };
        char names[BATCH][NAME];
        int n = 0, seen = 0;
        DIR *d = opendir(OUT_DIR);
        struct dirent *e;
        while (d && (e = readdir(d)) != NULL) {
            size_t len = strlen(e->d_name);
            if (len < 5 || len >= NAME) {
                continue;
            }
            char path[300];
            snprintf(path, sizeof(path), OUT_DIR "/%s", e->d_name);
            if (strcmp(e->d_name + len - 4, ".wav") != 0) {
                unlink(path);   /* a write that was cut off */
                continue;
            }
            seen++;
            if (n < BATCH) {
                memcpy(names[n++], e->d_name, len + 1);
            }
        }
        if (d) {
            closedir(d);
        }
        atomic_store(&s_out_files, seen);
        qsort(names, (size_t)n, NAME, by_name);   /* the name starts with the time */
        for (int i = 0; i < n; i++) {
            char path[80];
            int to = 0, secs = 0;
            snprintf(path, sizeof(path), OUT_DIR "/%.*s", NAME - 1, names[i]);
            size_t len = 0;
            uint8_t *wav = NULL;
            const char *dash = strchr(names[i], '-');   /* <time>-<to>-<seconds>.wav */
            bool named = dash && sscanf(dash, "-%d-%d.wav", &to, &secs) == 2 && (to == 1 || to == 2) && secs > 0;
            if (named) {
                wav = w_store_read_file(path, &len, REC_WAV_MAX);
            }
            int done = wav ? upload(wav, len, to, secs) : 1;   /* a file we cannot read or name is dropped */
            w_big_free(wav);
            if (!done) {
                break;
            }
            unlink(path);
            atomic_fetch_sub(&s_out_files, 1);
        }
    }
    /* Still in memory (no file system, or the write failed). */
    int ready = OUT_READY;
    if (atomic_compare_exchange_strong(&s_out_state, &ready, OUT_TAKEN)) {
        if (upload(s_out.wav, s_out.len, s_out.to + 1, s_out.secs)) {
            out_release();
        } else {
            atomic_store(&s_out_state, OUT_READY);
        }
    }
}

bool w_vm_has_pending(void)
{
    return atomic_load(&s_out_state) != OUT_EMPTY || atomic_load(&s_out_files) > 0;
}

/* ---- arrived messages ------------------------------------------------------- */

typedef struct {
    uint32_t id, t;
    uint16_t secs;
    uint8_t from;      /* 0 Dad, 1 Mom */
    uint8_t unheard;
} vm_entry_t;

static vm_entry_t s_idx[KEEP];   /* oldest first */
static int s_idx_n;
static portMUX_TYPE s_idx_mux = portMUX_INITIALIZER_UNLOCKED;
static atomic_bool s_idx_dirty;

static void vm_path(char *out, size_t n, uint32_t id)
{
    snprintf(out, n, VM_DIR "/%u.wav", (unsigned)id);
}

static void index_save(void)
{
    if (!w_store_files_ok() || !atomic_exchange(&s_idx_dirty, false)) {
        return;
    }
    struct {
        uint32_t magic, n;
        vm_entry_t e[KEEP];
    } blob;
    memset(&blob, 0, sizeof(blob));
    blob.magic = INDEX_MAGIC;
    portENTER_CRITICAL(&s_idx_mux);
    blob.n = (uint32_t)s_idx_n;
    memcpy(blob.e, s_idx, sizeof(s_idx));
    portEXIT_CRITICAL(&s_idx_mux);
    if (!w_store_write_file(INDEX_FILE, &blob, sizeof(blob))) {
        atomic_store(&s_idx_dirty, true);
    }
}

static void index_load(void)
{
    size_t n = 0;
    uint32_t *blob = w_store_read_file(INDEX_FILE, &n, 8 + sizeof(s_idx));
    if (blob && n == 8 + sizeof(s_idx) && blob[0] == INDEX_MAGIC && blob[1] <= KEEP) {
        const vm_entry_t *e = (const vm_entry_t *)(blob + 2);
        for (uint32_t i = 0; i < blob[1]; i++) {
            char path[48];
            struct stat st;
            vm_path(path, sizeof(path), e[i].id);
            if (e[i].id != 0 && stat(path, &st) == 0) {   /* an entry without its file is dropped */
                s_idx[s_idx_n] = e[i];
                s_idx[s_idx_n].from &= 1;
                s_idx_n++;
            }
        }
    }
    w_big_free(blob);
}

int w_vm_list(w_vm_t *out, int max)
{
    int n = 0;
    portENTER_CRITICAL(&s_idx_mux);
    for (int i = s_idx_n - 1; i >= 0 && n < max; i--, n++) {
        out[n].id = s_idx[i].id;
        out[n].from = s_idx[i].from;
        out[n].t = s_idx[i].t;
        out[n].secs = s_idx[i].secs;
        out[n].unheard = s_idx[i].unheard != 0;
    }
    portEXIT_CRITICAL(&s_idx_mux);
    return n;
}

bool w_vm_play(uint32_t id)
{
    bool found = false;
    portENTER_CRITICAL(&s_idx_mux);
    for (int i = 0; i < s_idx_n; i++) {
        if (s_idx[i].id == id) {
            found = true;
            if (s_idx[i].unheard) {
                s_idx[i].unheard = 0;
                atomic_store(&s_idx_dirty, true);
            }
        }
    }
    portEXIT_CRITICAL(&s_idx_mux);
    return found && w_sound_play_file(id);
}

static void note_id(uint32_t id)
{
    w_plat_lock();
    if (id > w_state()->msg_last) {
        w_state()->msg_last = id;
        w_state_mark_dirty();
    }
    w_plat_unlock();
}

typedef struct {
    uint8_t *buf;
    size_t cap, len;
    bool overflow;
} grab_t;

static bool grab(void *arg, const uint8_t *data, size_t n)
{
    grab_t *g = arg;
    if (n > g->cap - g->len) {
        g->overflow = true;
        return false;
    }
    memcpy(g->buf + g->len, data, n);
    g->len += n;
    return true;
}

bool w_vm_fetch(uint32_t id, int from, uint32_t t, int secs, uint32_t bytes)
{
    if (!w_store_files_ok()) {
        return false;   /* nowhere to keep it: it stays on the server */
    }
    if (bytes < W_ADPCM_WAV_HEADER || bytes > MSG_MAX_BYTES) {
        ESP_LOGW(TAG, "message %u is %u bytes: skipped", (unsigned)id, (unsigned)bytes);
        note_id(id);
        return true;
    }
    grab_t g = { .buf = w_big_alloc(bytes), .cap = bytes };
    if (!g.buf) {
        return false;
    }
    char path[48];
    snprintf(path, sizeof(path), "/v1/msg/%u", (unsigned)id);
    int status = w_net_request("GET", path, NULL, NULL, 0, grab, &g, NULL);
    w_adpcm_wav_t info;
    bool stored = false;
    if (status == 200 && !g.overflow && w_adpcm_wav_parse(g.buf, g.len, &info)) {
        vm_path(path, sizeof(path), id);
        stored = w_store_write_file(path, g.buf, g.len);
        if (!stored) {
            w_big_free(g.buf);
            return false;   /* flash trouble: ask again next time */
        }
    } else if (status != 200 && status != 404) {
        w_big_free(g.buf);
        return false;       /* the network: ask again next time */
    } else {
        ESP_LOGW(TAG, "message %u is gone or not a voice message (%d): skipped", (unsigned)id, status);
    }
    w_big_free(g.buf);
    note_id(id);
    if (!stored) {
        return true;
    }

    uint32_t evict = 0;
    vm_entry_t e = {
        .id = id, .t = t, .secs = (uint16_t)(secs < 0 ? 0 : secs > 65535 ? 65535 : secs),
        .from = from == 2 ? 1 : 0, .unheard = 1,
    };
    portENTER_CRITICAL(&s_idx_mux);
    if (s_idx_n == KEEP) {
        evict = s_idx[0].id;
        memmove(&s_idx[0], &s_idx[1], sizeof(s_idx[0]) * (KEEP - 1));
        s_idx_n--;
    }
    s_idx[s_idx_n++] = e;
    portEXIT_CRITICAL(&s_idx_mux);
    if (evict) {
        vm_path(path, sizeof(path), evict);
        unlink(path);
    }
    atomic_store(&s_idx_dirty, true);
    index_save();
    ESP_LOGI(TAG, "message %u arrived (%d s)", (unsigned)id, secs);
    w_plat_ui_message(e.from);
    return true;
}

/* ---- word pictures ----------------------------------------------------------- */

typedef struct {
    char name[sizeof(((w_word_t *)0)->img)];
    uint8_t *data;       /* the whole file: header, then w * h coverage bytes */
    int w, h;
} pic_t;

static pic_t s_pic[W_MAX_WORDS];
static uint8_t *s_retired[4];   /* replaced while the words screen may still show them */

static bool pic_name_ok(const char *name)
{
    size_t n = strlen(name);
    if (n == 0 || n >= sizeof(s_pic[0].name) || name[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-')) {
            return false;
        }
    }
    return true;
}

static bool pic_valid(const uint8_t *d, size_t n, int *w, int *h)
{
    if (n < PIC_HEADER || d[0] != 'W' || d[1] != '8') {
        return false;
    }
    int pw = d[2] | (d[3] << 8), ph = d[4] | (d[5] << 8);
    if (pw < 1 || pw > PIC_MAX_W || ph < 1 || ph > PIC_MAX_H || n < (size_t)(PIC_HEADER + pw * ph)) {
        return false;
    }
    *w = pw;
    *h = ph;
    return true;
}

/* Caller holds the model's lock. */
static void retire(uint8_t *data)
{
    if (!data) {
        return;
    }
    if (w_ui_current() != W_SCR_WORDS) {
        w_big_free(data);
        return;
    }
    w_big_free(s_retired[0]);   /* four word changes ago: long off the screen */
    memmove(&s_retired[0], &s_retired[1], sizeof(s_retired) - sizeof(s_retired[0]));
    s_retired[3] = data;
}

void w_pics_load(bool fetch)
{
#ifdef W_FEAT_WORD_PICTURES
    char want[W_MAX_WORDS][sizeof(s_pic[0].name)];
    bool have[W_MAX_WORDS];
    memset(want, 0, sizeof(want));
    w_plat_lock();
    if (w_ui_current() != W_SCR_WORDS) {
        for (size_t i = 0; i < sizeof(s_retired) / sizeof(s_retired[0]); i++) {
            w_big_free(s_retired[i]);
            s_retired[i] = NULL;
        }
    }
    int count = w_words_count();
    for (int i = 0; i < W_MAX_WORDS; i++) {
        have[i] = true;
        if (i < count && pic_name_ok(w_word(i)->img)) {
            strlcpy(want[i], w_word(i)->img, sizeof(want[i]));
            have[i] = false;
            for (int k = 0; k < W_MAX_WORDS; k++) {
                have[i] = have[i] || (s_pic[k].data && strcmp(s_pic[k].name, want[i]) == 0);
            }
        }
    }
    w_plat_unlock();

    for (int i = 0; i < W_MAX_WORDS; i++) {
        if (have[i]) {
            continue;
        }
        char path[64];
        size_t n = 0;
        int w = 0, h = 0;
        snprintf(path, sizeof(path), PIC_DIR "/%s", want[i]);
        uint8_t *data = w_store_read_file(path, &n, PIC_MAX_BYTES);
        if (data && !pic_valid(data, n, &w, &h)) {
            w_big_free(data);
            data = NULL;
        }
        if (!data && fetch) {
            grab_t g = { .buf = w_big_alloc(PIC_MAX_BYTES), .cap = PIC_MAX_BYTES };
            char url[64];
            snprintf(url, sizeof(url), "/v1/word/%s", want[i]);
            if (g.buf && w_net_request("GET", url, NULL, NULL, 0, grab, &g, NULL) == 200 && !g.overflow &&
                pic_valid(g.buf, g.len, &w, &h)) {
                data = g.buf;
                w_store_write_file(path, g.buf, g.len);
            } else {
                w_big_free(g.buf);
            }
        }
        if (!data) {
            continue;
        }
        w_plat_lock();
        /* Into a slot no wanted picture is using. */
        for (int k = 0; k < W_MAX_WORDS; k++) {
            bool used = false;
            for (int j = 0; j < W_MAX_WORDS; j++) {
                used = used || (s_pic[k].data && want[j][0] && strcmp(s_pic[k].name, want[j]) == 0);
            }
            if (!used) {
                retire(s_pic[k].data);
                strlcpy(s_pic[k].name, want[i], sizeof(s_pic[k].name));
                s_pic[k].data = data;
                s_pic[k].w = w;
                s_pic[k].h = h;
                data = NULL;
                break;
            }
        }
        w_plat_unlock();
        w_big_free(data);   /* no slot: cannot happen with as many slots as words */
    }

    if (fetch && w_store_files_ok()) {
        /* Yesterday's pictures. */
        DIR *d = opendir(PIC_DIR);
        struct dirent *e;
        while (d && (e = readdir(d)) != NULL) {
            bool keep = false;
            for (int i = 0; i < W_MAX_WORDS; i++) {
                keep = keep || (want[i][0] && strcmp(e->d_name, want[i]) == 0);
            }
            if (!keep && e->d_name[0] != '.') {
                char path[320];
                snprintf(path, sizeof(path), PIC_DIR "/%s", e->d_name);
                unlink(path);
            }
        }
        if (d) {
            closedir(d);
        }
    }
    w_plat_ui_refresh();
#else
    (void)fetch;
#endif
}

/* The port: on the LVGL task, which holds the model's lock. */
const uint8_t *w_pics_get(int i, int *w, int *h)
{
    if (i < 0 || i >= w_words_count()) {
        return NULL;
    }
    const char *name = w_word(i)->img;
    for (int k = 0; k < W_MAX_WORDS; k++) {
        if (s_pic[k].data && name[0] && strcmp(s_pic[k].name, name) == 0) {
            *w = s_pic[k].w;
            *h = s_pic[k].h;
            return s_pic[k].data + PIC_HEADER;
        }
    }
    return NULL;
}

/* ---- start-up and the plat task's round ------------------------------------- */

void w_vm_init(void)
{
    s_rec_lock = xSemaphoreCreateMutex();
    if (w_store_files_ok()) {
        index_load();
        int waiting = 0;
        DIR *d = opendir(OUT_DIR);
        while (d && readdir(d) != NULL) {
            waiting++;
        }
        if (d) {
            closedir(d);
        }
        atomic_store(&s_out_files, waiting);
    }
    w_pics_load(false);
}

void w_vm_service(void)
{
    if (atomic_exchange(&s_out_new, false)) {
        out_to_file();
    }
    index_save();
}

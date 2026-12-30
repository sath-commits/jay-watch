/* SPDX-License-Identifier: Apache-2.0 */
/* IMA ADPCM (WAV format 0x11) coder and the WAV header around it. See
 * w_adpcm.h. Plain C with no platform in it; tests/test_adpcm.c checks it. */
#include "w_adpcm.h"

#include <string.h>

static const int16_t STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};

static const int8_t INDEX_STEP[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static int clamp_index(int i)
{
    return i < 0 ? 0 : i > 88 ? 88 : i;
}

static int clamp_sample(int v)
{
    return v < -32768 ? -32768 : v > 32767 ? 32767 : v;
}

/* What the decoder will make of `code` from predictor *pred: both sides step
 * through this, so they stay bit-exact. */
static void step_decode(int code, int *pred, int *index)
{
    int step = STEP[*index];
    int diff = step >> 3;
    if (code & 4) {
        diff += step;
    }
    if (code & 2) {
        diff += step >> 1;
    }
    if (code & 1) {
        diff += step >> 2;
    }
    *pred = clamp_sample((code & 8) ? *pred - diff : *pred + diff);
    *index = clamp_index(*index + INDEX_STEP[code & 7]);
}

static int step_encode(int sample, int *pred, int *index)
{
    int step = STEP[*index];
    int diff = sample - *pred;
    int code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }
    if (diff >= step) {
        code |= 4;
        diff -= step;
    }
    if (diff >= (step >> 1)) {
        code |= 2;
        diff -= step >> 1;
    }
    if (diff >= (step >> 2)) {
        code |= 1;
    }
    step_decode(code, pred, index);
    return code;
}

void w_adpcm_encode_block(w_adpcm_t *st, const int16_t *pcm, uint8_t *out)
{
    int pred = pcm[0];
    int index = clamp_index(st->index);
    out[0] = (uint8_t)(pred & 0xff);
    out[1] = (uint8_t)((pred >> 8) & 0xff);
    out[2] = (uint8_t)index;
    out[3] = 0;
    const int16_t *in = pcm + 1;
    for (size_t i = 4; i < W_ADPCM_BLOCK; i++) {
        int lo = step_encode(*in++, &pred, &index);
        int hi = step_encode(*in++, &pred, &index);
        out[i] = (uint8_t)(lo | (hi << 4));
    }
    st->index = index;
}

size_t w_adpcm_decode_block(const uint8_t *in, size_t bytes, int16_t *pcm, size_t max)
{
    if (bytes < 4 || max == 0) {
        return 0;
    }
    if (bytes > W_ADPCM_BLOCK) {
        bytes = W_ADPCM_BLOCK;
    }
    int pred = (int16_t)((uint16_t)in[0] | ((uint16_t)in[1] << 8));
    int index = clamp_index(in[2]);
    size_t n = 0;
    pcm[n++] = (int16_t)pred;
    for (size_t i = 4; i < bytes && n < max; i++) {
        step_decode(in[i] & 0x0f, &pred, &index);
        pcm[n++] = (int16_t)pred;
        if (n >= max) {
            break;
        }
        step_decode(in[i] >> 4, &pred, &index);
        pcm[n++] = (int16_t)pred;
    }
    return n;
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, v & 0xffff);
    put16(p + 2, v >> 16);
}

static uint32_t get16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t get32(const uint8_t *p)
{
    return get16(p) | (get16(p + 2) << 16);
}

void w_adpcm_wav_header(uint8_t out[W_ADPCM_WAV_HEADER], uint32_t blocks)
{
    uint32_t data = blocks * W_ADPCM_BLOCK;
    memcpy(out, "RIFF", 4);
    put32(out + 4, W_ADPCM_WAV_HEADER - 8 + data);
    memcpy(out + 8, "WAVEfmt ", 8);
    put32(out + 16, 20);                 /* the format chunk: 16 bytes, cbSize, and 2 extra */
    put16(out + 20, 0x0011);             /* IMA ADPCM */
    put16(out + 22, 1);                  /* mono */
    put32(out + 24, W_ADPCM_RATE);
    put32(out + 28, (uint32_t)W_ADPCM_RATE * W_ADPCM_BLOCK / W_ADPCM_BLOCK_SAMPLES);   /* bytes a second */
    put16(out + 32, W_ADPCM_BLOCK);
    put16(out + 34, 4);                  /* bits a sample */
    put16(out + 36, 2);                  /* cbSize */
    put16(out + 38, W_ADPCM_BLOCK_SAMPLES);
    memcpy(out + 40, "fact", 4);
    put32(out + 44, 4);
    put32(out + 48, blocks * W_ADPCM_BLOCK_SAMPLES);
    memcpy(out + 52, "data", 4);
    put32(out + 56, data);
}

bool w_adpcm_wav_parse(const uint8_t *wav, size_t n, w_adpcm_wav_t *out)
{
    if (n < 12 || memcmp(wav, "RIFF", 4) != 0 || memcmp(wav + 8, "WAVE", 4) != 0) {
        return false;
    }
    bool have_fmt = false, have_fact = false;
    uint32_t fact = 0;
    size_t pos = 12;
    while (n - pos >= 8) {
        const uint8_t *id = wav + pos;
        size_t size = get32(wav + pos + 4);
        pos += 8;
        if (memcmp(id, "data", 4) == 0) {
            if (!have_fmt) {
                return false;
            }
            size_t have = n - pos;
            size_t len = size < have ? size : have;   /* a cut-off file plays what there is */
            if (len < 5) {
                return false;
            }
            size_t whole = len / W_ADPCM_BLOCK, tail = len % W_ADPCM_BLOCK;
            size_t samples = whole * W_ADPCM_BLOCK_SAMPLES + (tail > 4 ? (tail - 4) * 2 + 1 : 0);
            out->data_off = pos;
            out->data_len = len;
            out->samples = have_fact && fact < samples ? fact : (uint32_t)samples;
            return true;
        }
        if (size > n - pos) {
            return false;
        }
        if (memcmp(id, "fmt ", 4) == 0) {
            if (size < 16) {
                return false;
            }
            const uint8_t *f = wav + pos;
            if (get16(f) != 0x0011 || get16(f + 2) != 1 || get32(f + 4) != W_ADPCM_RATE ||
                get16(f + 12) != W_ADPCM_BLOCK || get16(f + 14) != 4) {
                return false;
            }
            have_fmt = true;
        } else if (memcmp(id, "fact", 4) == 0 && size >= 4) {
            fact = get32(wav + pos);
            have_fact = true;
        }
        pos += size + (size & 1);   /* chunks are padded to an even length */
        if (pos > n) {
            return false;
        }
    }
    return false;
}

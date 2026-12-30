/* SPDX-License-Identifier: Apache-2.0 */
/* Host tests for the voice-message codec (../plat/w_adpcm.c): the WAV header
 * byte for byte, a round trip through the coder, and hostile headers. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "w_adpcm.h"

static int s_checks, s_failed;

#define CHECK(cond)                                                    \
    do {                                                               \
        s_checks++;                                                    \
        if (!(cond)) {                                                 \
            s_failed++;                                                \
            printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                              \
    } while (0)

static uint32_t le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t le32(const uint8_t *p)
{
    return le16(p) | (le16(p + 2) << 16);
}

static void test_sizes(void)
{
    CHECK(W_ADPCM_BLOCK == 1024);
    CHECK(W_ADPCM_BLOCK_SAMPLES == 2041);
    CHECK(W_ADPCM_WAV_HEADER == 60);
}

/* docs/protocol.md: a 20-byte "fmt " chunk, then "fact", then "data", so the
 * audio starts at byte 60. */
static void test_header(void)
{
    uint8_t h[W_ADPCM_WAV_HEADER];
    memset(h, 0xee, sizeof(h));
    w_adpcm_wav_header(h, 3);
    CHECK(memcmp(h, "RIFF", 4) == 0);
    CHECK(le32(h + 4) == 60 - 8 + 3 * 1024);
    CHECK(memcmp(h + 8, "WAVE", 4) == 0);
    CHECK(memcmp(h + 12, "fmt ", 4) == 0);
    CHECK(le32(h + 16) == 20);
    CHECK(le16(h + 20) == 0x11);
    CHECK(le16(h + 22) == 1);
    CHECK(le32(h + 24) == 16000);
    CHECK(le32(h + 28) == 16000u * 1024u / 2041u);
    CHECK(le16(h + 32) == 1024);
    CHECK(le16(h + 34) == 4);
    CHECK(le16(h + 36) == 2);
    CHECK(le16(h + 38) == 2041);
    CHECK(memcmp(h + 40, "fact", 4) == 0);
    CHECK(le32(h + 44) == 4);
    CHECK(le32(h + 48) == 3 * 2041);
    CHECK(memcmp(h + 52, "data", 4) == 0);
    CHECK(le32(h + 56) == 3 * 1024);
}

static void test_parse(void)
{
    enum { BLOCKS = 2, SIZE = W_ADPCM_WAV_HEADER + BLOCKS * W_ADPCM_BLOCK };
    uint8_t *wav = calloc(1, SIZE);
    w_adpcm_wav_t info;
    w_adpcm_wav_header(wav, BLOCKS);

    memset(&info, 0, sizeof(info));
    CHECK(w_adpcm_wav_parse(wav, SIZE, &info));
    CHECK(info.data_off == 60);
    CHECK(info.data_len == BLOCKS * W_ADPCM_BLOCK);
    CHECK(info.samples == BLOCKS * W_ADPCM_BLOCK_SAMPLES);

    /* A file cut short plays what there is. */
    memset(&info, 0, sizeof(info));
    CHECK(w_adpcm_wav_parse(wav, 60 + 1024 + 104, &info));
    CHECK(info.data_len == 1024 + 104);
    CHECK(info.samples == 2041 + 100 * 2 + 1);

    /* Every shorter prefix is refused or sane, never read past its end. */
    for (size_t n = 0; n < 70; n++) {
        uint8_t *cut = malloc(n ? n : 1);
        memcpy(cut, wav, n);
        memset(&info, 0, sizeof(info));
        if (w_adpcm_wav_parse(cut, n, &info)) {
            CHECK(info.data_off + info.data_len <= n);
        } else {
            CHECK(n < 65);
        }
        free(cut);
    }

    /* Not this format. */
    uint8_t bad[SIZE];
    memcpy(bad, wav, SIZE);
    bad[20] = 1;   /* PCM */
    CHECK(!w_adpcm_wav_parse(bad, SIZE, &info));
    memcpy(bad, wav, SIZE);
    bad[22] = 2;   /* stereo */
    CHECK(!w_adpcm_wav_parse(bad, SIZE, &info));
    memcpy(bad, wav, SIZE);
    bad[24] = 0x40;
    bad[25] = 0x1f;   /* 8 kHz */
    CHECK(!w_adpcm_wav_parse(bad, SIZE, &info));
    memcpy(bad, wav, SIZE);
    bad[32] = 0;
    bad[33] = 2;   /* 512-byte blocks */
    CHECK(!w_adpcm_wav_parse(bad, SIZE, &info));
    memcpy(bad, wav, SIZE);
    bad[0] = 'X';
    CHECK(!w_adpcm_wav_parse(bad, SIZE, &info));
    /* A chunk that claims more than the file holds. */
    memcpy(bad, wav, SIZE);
    bad[16] = 0xff;
    bad[17] = 0xff;
    bad[18] = 0xff;
    bad[19] = 0x7f;
    CHECK(!w_adpcm_wav_parse(bad, SIZE, &info));
    /* "data" before "fmt ". */
    memcpy(bad, wav, SIZE);
    memcpy(bad + 12, "data", 4);
    CHECK(!w_adpcm_wav_parse(bad, SIZE, &info));

    /* An unknown chunk of odd length between "fmt " and "data" is skipped. */
    uint8_t extra[SIZE + 14];
    memcpy(extra, wav, 52);
    memcpy(extra + 52, "LIST", 4);
    extra[56] = 5;
    extra[57] = extra[58] = extra[59] = 0;
    memset(extra + 60, 'x', 6);   /* 5 bytes and the pad */
    memcpy(extra + 66, wav + 52, SIZE - 52);
    memset(&info, 0, sizeof(info));
    CHECK(w_adpcm_wav_parse(extra, sizeof(extra), &info));
    CHECK(info.data_off == 74);
    CHECK(info.data_len == BLOCKS * W_ADPCM_BLOCK);
    free(wav);
}

/* Speech-like input (a sweep with a moving level) through the coder and back:
 * the first sample of every block is exact, and the rest is close. */
static void test_round_trip(void)
{
    enum { BLOCKS = 8, N = BLOCKS * W_ADPCM_BLOCK_SAMPLES };
    int16_t *pcm = malloc(sizeof(int16_t) * N);
    int16_t *back = malloc(sizeof(int16_t) * N);
    uint8_t *coded = malloc(BLOCKS * W_ADPCM_BLOCK);
    double phase = 0;
    for (int i = 0; i < N; i++) {
        double t = (double)i / W_ADPCM_RATE;
        double f = 200.0 + 1800.0 * t;                       /* 200 Hz rising */
        double level = 6000.0 + 5000.0 * sin(2 * 3.14159265358979 * 3.0 * t);
        phase += 2 * 3.14159265358979 * f / W_ADPCM_RATE;
        pcm[i] = (int16_t)(level * sin(phase));
    }
    w_adpcm_t st = { 0 };
    for (int b = 0; b < BLOCKS; b++) {
        w_adpcm_encode_block(&st, pcm + b * W_ADPCM_BLOCK_SAMPLES, coded + b * W_ADPCM_BLOCK);
    }
    CHECK(st.index >= 0 && st.index <= 88);
    double err = 0, sig = 0;
    for (int b = 0; b < BLOCKS; b++) {
        const uint8_t *blk = coded + b * W_ADPCM_BLOCK;
        int16_t *out = back + b * W_ADPCM_BLOCK_SAMPLES;
        CHECK(blk[2] <= 88);
        CHECK(blk[3] == 0);
        size_t n = w_adpcm_decode_block(blk, W_ADPCM_BLOCK, out, W_ADPCM_BLOCK_SAMPLES);
        CHECK(n == W_ADPCM_BLOCK_SAMPLES);
        CHECK(out[0] == pcm[b * W_ADPCM_BLOCK_SAMPLES]);
    }
    for (int i = 0; i < N; i++) {
        double d = (double)pcm[i] - (double)back[i];
        err += d * d;
        sig += (double)pcm[i] * (double)pcm[i];
    }
    double snr = 10.0 * log10(sig / (err > 0 ? err : 1));
    printf("round trip: %.1f dB signal to noise\n", snr);
    CHECK(snr > 20.0);

    /* Silence stays silence. */
    memset(pcm, 0, sizeof(int16_t) * W_ADPCM_BLOCK_SAMPLES);
    w_adpcm_t quiet = { 0 };
    w_adpcm_encode_block(&quiet, pcm, coded);
    CHECK(w_adpcm_decode_block(coded, W_ADPCM_BLOCK, back, W_ADPCM_BLOCK_SAMPLES) == W_ADPCM_BLOCK_SAMPLES);
    int worst = 0;
    for (int i = 0; i < W_ADPCM_BLOCK_SAMPLES; i++) {
        int a = abs(back[i]);
        worst = a > worst ? a : worst;
    }
    CHECK(worst <= 8);

    /* Full-scale square wave: no overflow, the clamp holds. */
    for (int i = 0; i < W_ADPCM_BLOCK_SAMPLES; i++) {
        pcm[i] = (i / 40) % 2 ? 32767 : -32768;
    }
    w_adpcm_t loud = { 88 };
    w_adpcm_encode_block(&loud, pcm, coded);
    CHECK(w_adpcm_decode_block(coded, W_ADPCM_BLOCK, back, W_ADPCM_BLOCK_SAMPLES) == W_ADPCM_BLOCK_SAMPLES);
    CHECK(back[0] == -32768);

    free(pcm);
    free(back);
    free(coded);
}

static void test_decode_bounds(void)
{
    uint8_t blk[W_ADPCM_BLOCK];
    int16_t out[W_ADPCM_BLOCK_SAMPLES + 4];
    memset(blk, 0xff, sizeof(blk));   /* a step index out of range, every code the largest */
    for (size_t i = 0; i < W_ADPCM_BLOCK_SAMPLES + 4; i++) {
        out[i] = 0x5a5a;
    }
    CHECK(w_adpcm_decode_block(blk, 3, out, W_ADPCM_BLOCK_SAMPLES) == 0);
    CHECK(w_adpcm_decode_block(blk, 4, out, W_ADPCM_BLOCK_SAMPLES) == 1);
    CHECK(w_adpcm_decode_block(blk, 5, out, W_ADPCM_BLOCK_SAMPLES) == 3);
    CHECK(w_adpcm_decode_block(blk, W_ADPCM_BLOCK, out, 10) == 10);
    CHECK(out[10] == 0x5a5a);
    CHECK(w_adpcm_decode_block(blk, 4000, out, W_ADPCM_BLOCK_SAMPLES) == W_ADPCM_BLOCK_SAMPLES);
    CHECK(out[W_ADPCM_BLOCK_SAMPLES] == 0x5a5a);
    CHECK(w_adpcm_decode_block(blk, W_ADPCM_BLOCK, out, 0) == 0);
}

/* A known answer, worked by hand from the IMA tables: from predictor 0 and
 * step index 0 (step 7), code 7 adds 7/8 + 7 + 3 + 1 = 11 and moves the index
 * up by 8; code 8 from there (step 16) subtracts 16/8 = 2. */
static void test_known_answer(void)
{
    uint8_t blk[5] = { 0, 0, 0, 0, 0x87 };
    int16_t out[3];
    CHECK(w_adpcm_decode_block(blk, 5, out, 3) == 3);
    CHECK(out[0] == 0);
    CHECK(out[1] == 11);
    CHECK(out[2] == 9);
}

int main(void)
{
    test_sizes();
    test_header();
    test_parse();
    test_round_trip();
    test_decode_bounds();
    test_known_answer();
    printf("adpcm: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}

/* SPDX-License-Identifier: Apache-2.0 */
/* IMA ADPCM in a WAV file, the one format voice messages use in both
 * directions (docs/protocol.md): 16 kHz, mono, 4 bits a sample, blocks of
 * 1024 bytes holding 2041 samples, and a 60-byte header (a 20-byte "fmt "
 * chunk, "fact", then "data").
 *
 * No ESP-IDF in it: tests/test_adpcm.c runs it on the host. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define W_ADPCM_RATE 16000
#define W_ADPCM_BLOCK 1024                                  /* bytes */
#define W_ADPCM_BLOCK_SAMPLES ((W_ADPCM_BLOCK - 4) * 2 + 1) /* 2041 */
#define W_ADPCM_WAV_HEADER 60

/* The coder's memory between blocks: only the step index carries over (each
 * block starts with its first sample written out in full). Zero it to start. */
typedef struct {
    int index;
} w_adpcm_t;

/* One block: W_ADPCM_BLOCK_SAMPLES samples in, W_ADPCM_BLOCK bytes out. */
void w_adpcm_encode_block(w_adpcm_t *st, const int16_t *pcm, uint8_t *out);

/* One block of `bytes` (5 to W_ADPCM_BLOCK; a file's last block may be short).
 * Writes up to (bytes - 4) * 2 + 1 samples, never more than max. Returns the
 * count, 0 for a block too short to hold a header. */
size_t w_adpcm_decode_block(const uint8_t *in, size_t bytes, int16_t *pcm, size_t max);

/* The 60-byte header for `blocks` whole blocks. */
void w_adpcm_wav_header(uint8_t out[W_ADPCM_WAV_HEADER], uint32_t blocks);

typedef struct {
    size_t data_off;     /* where the blocks start */
    size_t data_len;     /* bytes of blocks, cut to what the file really holds */
    uint32_t samples;    /* from "fact", else worked out from the blocks */
} w_adpcm_wav_t;

/* Reads a WAV header and checks that it is this format: IMA ADPCM, mono,
 * 16 kHz, 1024-byte blocks. Chunks in any order; unknown ones are skipped.
 * False for anything else, with *out untouched in meaning. */
bool w_adpcm_wav_parse(const uint8_t *wav, size_t n, w_adpcm_wav_t *out);

#ifdef __cplusplus
}
#endif

/* SPDX-License-Identifier: Apache-2.0 */
/* xorshift32 on the state's rng word. Drawing a number does not mark the
 * state dirty by itself: the word is saved with the next real change. */
#include "w_priv.h"

#define W__RNG_DEFAULT 0x9E3779B9u

uint32_t w_rand(void)
{
    w_state_t *st = w_state();
    uint32_t x = st->rng ? st->rng : W__RNG_DEFAULT;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    st->rng = x;
    return x;
}

void w_rand_seed(uint32_t seed)
{
    w_state()->rng = seed ? seed : W__RNG_DEFAULT;
}

uint32_t w__rand_n(uint32_t n)
{
    /* The high bits of a xorshift word are its best ones. */
    return (uint32_t)(((uint64_t)w_rand() * n) >> 32);
}

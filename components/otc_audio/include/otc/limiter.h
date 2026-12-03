/*
 * Microphone boost and peak limiter, after the codec chip's converter.
 *
 * The chip's mic gain has to stay low enough that a shout never clips its converter (that
 * clipping is what sounds crunchy, and nothing after it can undo it). This stage then adds
 * the level back digitally and keeps every peak at or under OTC_LIMITER_CEILING by turning
 * the gain down smoothly instead of clipping.
 *
 * It looks ahead: the sound comes out OTC_LIMITER_LOOKAHEAD samples late (2 ms), so the
 * gain can ease down over those samples before a peak arrives instead of cutting at the
 * peak itself, which would flatten the top of the wave (a clipper by another name). The
 * gain is the smallest the coming samples need, averaged over the look-ahead, which
 * provably keeps every sample under the ceiling. It then recovers over about
 * OTC_LIMITER_RELEASE_MS. No heap.
 */
#ifndef OTC_LIMITER_H
#define OTC_LIMITER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_LIMITER_CEILING 23170  /* -3 dBFS: the loudest sample it lets out */
#define OTC_LIMITER_RELEASE_MS 150 /* time for the gain to recover most of the way */
#define OTC_LIMITER_BOOST_MAX_DB 24
#define OTC_LIMITER_LOOKAHEAD 32   /* samples of delay: 2 ms at 16 kHz */

typedef struct {
    float boost;   /* linear gain before limiting */
    float gain;    /* limiter gain now, 0..1 */
    float release; /* how fast the gain recovers, per sample */
    float sum;     /* running sum of held[] */
    int pos;       /* ring position, shared by the three rings */
    float x[OTC_LIMITER_LOOKAHEAD];    /* boosted samples waiting to go out */
    float need[OTC_LIMITER_LOOKAHEAD]; /* the gain each of them needs */
    float held[OTC_LIMITER_LOOKAHEAD]; /* the smallest need over the look-ahead, per sample */
    uint32_t limited; /* samples turned down by more than 1 dB, since init */
} otc_limiter_t;

/* Set up for `sample_rate` Hz with `boost_db` (0..OTC_LIMITER_BOOST_MAX_DB, clamped). */
void otc_limiter_init(otc_limiter_t *l, int sample_rate, int boost_db);

/* Change the boost, keeping the state (no click). */
void otc_limiter_set_boost(otc_limiter_t *l, int boost_db);

/* Boost and limit `n` samples in place. The output is OTC_LIMITER_LOOKAHEAD - 1 samples
 * behind the input (silence at first). */
void otc_limiter_run(otc_limiter_t *l, int16_t *pcm, int n);

#ifdef __cplusplus
}
#endif

#endif /* OTC_LIMITER_H */

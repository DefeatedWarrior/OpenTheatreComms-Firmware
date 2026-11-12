/*
 * The intercom mixer: one personal mix per listener.
 *
 * Every source (a pack that is talking, or the programme feed) says which channels it is
 * talking on. Every listener says which channels it listens to and how loud each is. A
 * listener hears each source once, at the level of the loudest channel they share, and
 * never hears itself (sidetone is done locally in the pack, with no delay). A source can
 * also talk privately to one listener (Reply), which needs no shared channel.
 *
 * The standalone base station runs this on the ESP32-P4; the Go server has the same rules
 * and the same test vectors. No heap.
 */
#ifndef OTC_MIX_H
#define OTC_MIX_H

#include <stdbool.h>
#include <stdint.h>

#include "otc/codec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_MIX_CHANNELS 16       /* channels are numbered 0..15, one bit each in a mask */
#define OTC_MIX_UNITY 4096        /* gain of 1.0 */
#define OTC_MIX_LEVELS 16         /* listen levels 0 (off) .. 15 (full) */
#define OTC_MIX_NOBODY 0xFF

typedef struct {
    const int16_t *pcm;     /* this frame's audio, or NULL if the source is silent */
    uint16_t talk_channels; /* bit c set: talking on channel c */
    uint8_t private_to;     /* listener ID to talk to privately, or OTC_MIX_NOBODY */
} otc_mix_source_t;

typedef struct {
    uint8_t id;               /* this listener's ID (what private_to refers to) */
    uint8_t own_source;       /* index of this listener's own source, or OTC_MIX_NOBODY */
    uint16_t listen_channels; /* bit c set: listening to channel c */
    uint16_t gain[OTC_MIX_CHANNELS]; /* loudness of each channel, OTC_MIX_UNITY = as sent */
    int32_t limiter_gain;     /* kept between frames; start at OTC_MIX_UNITY */
} otc_mix_listener_t;

/* Gain for a listen level: 0 is off, 15 is full, 2 dB a step in between. */
uint16_t otc_mix_level_gain(uint8_t level);

/* Mix one 20 ms frame for one listener.
 *   out        the mix (zeros if there is nothing to hear)
 *   active     if not NULL: the channels this listener listens to that someone is talking on
 * Returns true if there is anything to hear, so the caller can skip encoding silence. */
bool otc_mix(const otc_mix_source_t *sources, int n_sources, otc_mix_listener_t *listener,
             int16_t out[OTC_CODEC_FRAME_SAMPLES], uint16_t *active);

#ifdef __cplusplus
}
#endif

#endif /* OTC_MIX_H */

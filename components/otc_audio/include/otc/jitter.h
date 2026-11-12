/*
 * Playout buffer for one incoming audio stream. Packets go in as they arrive, each with its
 * sequence number; once per 20 ms the player asks what to play. The buffer works on encoded
 * packets and knows nothing about the codec: it says "play this", "this one is missing but
 * the next has arrived, so recover it from that", or "missing, conceal it".
 *
 * Holding one or two frames before playing is what lets a lost frame be recovered from the
 * packet after it. No heap; one otc_jitter_t per stream.
 */
#ifndef OTC_JITTER_H
#define OTC_JITTER_H

#include <stdbool.h>
#include <stdint.h>

#include "otc/codec.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_JITTER_SLOTS 8      /* packets held at most */
#define OTC_JITTER_MAX_DEPTH 4  /* frames of delay at most */
#define OTC_JITTER_GIVE_UP 10   /* this many missing frames in a row: the talker has gone */

typedef enum {
    OTC_JITTER_EMPTY,   /* nothing to play (not started, or the stream stopped): silence */
    OTC_JITTER_FRAME,   /* play *data (len 0 means the sender sent a silent frame) */
    OTC_JITTER_RECOVER, /* frame missing; *data is the following packet: recover from it */
    OTC_JITTER_LOST,    /* frame missing and nothing to recover it from: conceal */
} otc_jitter_result_t;

typedef struct {
    uint32_t received, played, recovered, lost, late, duplicates, restarts;
} otc_jitter_stats_t;

typedef struct {
    struct {
        bool used;
        uint16_t seq;
        uint8_t len;
        uint8_t data[OTC_CODEC_MAX_BYTES];
    } slot[OTC_JITTER_SLOTS];
    uint8_t depth;     /* frames to collect before playing starts */
    bool playing;
    uint16_t next_seq; /* the frame the next otc_jitter_get() is due to play */
    uint8_t missing_run;
    otc_jitter_stats_t stats;
} otc_jitter_t;

/* depth: frames of delay to hold, 1..OTC_JITTER_MAX_DEPTH. */
void otc_jitter_init(otc_jitter_t *j, uint8_t depth);

/* A packet arrived. len 0 (data may be NULL) is a frame the sender marked as silent. */
void otc_jitter_put(otc_jitter_t *j, uint16_t seq, const uint8_t *data, uint8_t len);

/* What to play for the next 20 ms. *data stays valid until the next call on this buffer. */
otc_jitter_result_t otc_jitter_get(otc_jitter_t *j, const uint8_t **data, uint8_t *len);

#ifdef __cplusplus
}
#endif

#endif /* OTC_JITTER_H */

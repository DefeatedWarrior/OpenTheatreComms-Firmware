/*
 * A sample buffer between two clocks that are nominally the same rate but drift apart: the
 * codec chip's 16 kHz (from the pack's own crystal) on one side, and the radio's 20 ms
 * frames (timed by the base station) on the other. Left alone, the buffer would slowly
 * fill or empty. This one watches its average fill and, when it has drifted, stretches or
 * squeezes one block by a single sample, which is inaudible.
 *
 * Not thread-safe: push and pull from the same task, or lock around them.
 */
#ifndef OTC_RESYNC_H
#define OTC_RESYNC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_RESYNC_CAPACITY 1280 /* samples: 80 ms at 16 kHz */
#define OTC_RESYNC_MAX_PULL 320
#define OTC_RESYNC_DEADBAND 16   /* samples of average drift tolerated before correcting */

typedef struct {
    uint32_t inserted, dropped; /* single-sample corrections made, each way */
    uint32_t underruns, overruns;
} otc_resync_stats_t;

typedef struct {
    int16_t buf[OTC_RESYNC_CAPACITY];
    uint16_t head;      /* index of the oldest sample */
    uint16_t count;
    uint16_t target;    /* fill level to hold, in samples */
    int32_t avg_fill_q8; /* running average of the fill seen at each pull, x256 */
    otc_resync_stats_t stats;
} otc_resync_t;

/* target: the level to hold, measured just after each pull. It is the delay this buffer
 * adds, so keep it small, but no smaller than the largest block the writer pushes at once. */
void otc_resync_init(otc_resync_t *r, uint16_t target);

/* Add samples from the writer's clock. If the buffer is full the oldest are discarded. */
void otc_resync_push(otc_resync_t *r, const int16_t *samples, uint16_t n);

/* Take exactly n samples (n <= OTC_RESYNC_MAX_PULL) on the reader's clock. If there are
 * not enough, the shortfall is zeros. */
void otc_resync_pull(otc_resync_t *r, int16_t *out, uint16_t n);

#ifdef __cplusplus
}
#endif

#endif /* OTC_RESYNC_H */

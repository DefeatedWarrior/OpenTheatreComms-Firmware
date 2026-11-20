/*
 * A pack's frame clock: locked to the base's beacons, it says when each radio event of a
 * frame happens in the pack's own time.
 *
 * The pack timestamps each beacon's sync-word interrupt with its own microsecond clock. From
 * those it keeps an anchor (where some frame started, in local time) and the length of the
 * base's frame measured in local microseconds, which differs from 20000 by the two crystals'
 * error (tens of parts per million). Every event of every later frame follows from those two.
 *
 * When beacons go missing the pack carries on from its estimate and widens its listening
 * windows as the uncertainty grows; after too long without one it gives up the lock and
 * searches again. Nothing here touches hardware: times are plain numbers, so the logic is
 * tested on the Mac with simulated crystals, jitter and loss.
 *
 * Times are microseconds on a free-running 32-bit local clock; they wrap after 71 minutes,
 * and all arithmetic on them is done on differences, so the wrap does no harm.
 */
#ifndef OTC_SYNC_H
#define OTC_SYNC_H

#include <stdbool.h>
#include <stdint.h>

#include "otc/protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* From the start of a beacon's transmission to the local timestamp of its sync-word
     * interrupt: preamble and sync word on air plus the interrupt's latency. Measured in
     * milestone 2; the default is the on-air part only. */
    uint32_t sync_offset_us;
    /* Fixed allowance either side of a predicted time for timestamp jitter. */
    uint32_t guard_us;
    /* How far the crystals may still drift apart after the rate has been measured, in parts
     * per million: widens the windows while beacons are missing. */
    uint32_t residual_ppm;
    /* The most the two crystals may differ at all: a measured rate beyond this is refused. */
    uint32_t max_ppm;
    /* A beacon this far from where it was expected is not this cell's (or the base
     * restarted): the lock is dropped and taken again from it. */
    uint32_t relock_us;
    /* Frames without a beacon before the lock is given up (25 = half a second). */
    uint32_t max_coast_frames;
    /* How long the receiver stays open after the predicted start of a packet, beyond the
     * guard: long enough for its sync word to arrive. */
    uint32_t window_us;
} otc_sync_config_t;

otc_sync_config_t otc_sync_default_config(void);

typedef struct {
    otc_sync_config_t cfg;
    bool locked;
    uint32_t anchor_frame;   /* frame counter of the anchor */
    uint64_t anchor_q16;     /* local time that frame started, 16 fractional bits (wraps) */
    int64_t period_q16;      /* base frame length in local microseconds, 16 fractional bits */
    uint32_t missed;         /* beacons missed in a row */
    uint32_t beacons;        /* beacons taken since the lock was gained */
    uint32_t relocks;        /* times a beacon was too far out and the lock was retaken */
    otc_layout_t layout;     /* from the latest beacon */
    int32_t last_error_us;   /* the latest beacon's distance from its prediction */
} otc_sync_t;

void otc_sync_init(otc_sync_t *s, const otc_sync_config_t *cfg);

/* A beacon for frame `frame` arrived, its sync word timestamped at `sync_us` local time, with
 * a valid layout. Takes or updates the lock. */
void otc_sync_beacon(otc_sync_t *s, uint32_t sync_us, uint32_t frame, const otc_layout_t *layout);

/* The beacon of the frame being run did not arrive. Returns false if the lock is now lost. */
bool otc_sync_missed(otc_sync_t *s);

/* Give up the lock (the pack is switching off its radio, or changing cell). */
void otc_sync_unlock(otc_sync_t *s);

/* When everything in one frame happens, in local time. */
typedef struct {
    uint32_t frame;
    uint32_t start_us;        /* the base starts sending the beacon */
    uint32_t beacon_open_us;  /* open the receiver for the beacon */
    uint32_t beacon_close_us; /* give up on the beacon */
    uint32_t join_us;         /* send a join request (packs without a slot) */
    uint32_t up_us;           /* send the uplink */
    uint32_t down_open_us;    /* open the receiver for this pack's downlink */
    uint32_t down_close_us;
    uint32_t guard_us;        /* the allowance used either side, for the log */
} otc_frame_plan_t;

/* The plan for frame `frame` with uplink and downlink slot `slot`. False if not locked, the
 * slot is not in the layout, or the frame is before the anchor or too far ahead to trust. */
bool otc_sync_plan(const otc_sync_t *s, uint32_t frame, uint8_t slot, otc_frame_plan_t *plan);

/* The base's clock relative to ours, parts per billion (positive: the base's frames are
 * longer than 20000 of our microseconds). For the audio drift buffer and the log. */
int32_t otc_sync_rate_ppb(const otc_sync_t *s);

#ifdef __cplusplus
}
#endif

#endif /* OTC_SYNC_H */

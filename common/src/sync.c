#include "otc/sync.h"

#include <string.h>

#include "otc/frame.h"

#define NOMINAL_Q16 ((int64_t)OTC_FRAME_US << 16)

/* The tracking loop. Each beacon moves the anchor a quarter of the way from the prediction
 * to the measurement (smoothing the timestamp jitter) and the frame length by a 32nd of the
 * error (learning the crystals' difference). With these gains the loop settles in about 30
 * frames without overshooting much, and 2 us of jitter moves the rate by about 3 ppm. */
#define PHASE_SHIFT 2 /* 1/4 */
#define RATE_SHIFT 5  /* 1/32 */

otc_sync_config_t otc_sync_default_config(void)
{
    return (otc_sync_config_t){
        .sync_offset_us = OTC_AIR_SYNC_US, /* 16-bit preamble and 32-bit sync word */
        .guard_us = 20,
        .residual_ppm = 20,
        .max_ppm = 100,
        .relock_us = 300,
        .max_coast_frames = 25,
        .window_us = 30,
    };
}

void otc_sync_init(otc_sync_t *s, const otc_sync_config_t *cfg)
{
    memset(s, 0, sizeof *s);
    s->cfg = *cfg;
    s->period_q16 = NOMINAL_Q16;
}

void otc_sync_unlock(otc_sync_t *s)
{
    s->locked = false;
    s->missed = 0;
    s->beacons = 0;
}

static int64_t clamp_period(const otc_sync_t *s, int64_t p)
{
    int64_t limit = NOMINAL_Q16 * (int64_t)s->cfg.max_ppm / 1000000;
    return p < NOMINAL_Q16 - limit ? NOMINAL_Q16 - limit : p > NOMINAL_Q16 + limit ? NOMINAL_Q16 + limit : p;
}

/* A time inside the frame, in base microseconds, converted to local microseconds. */
static uint32_t scale(const otc_sync_t *s, uint32_t base_us)
{
    return (uint32_t)(((int64_t)base_us * s->period_q16) / NOMINAL_Q16);
}

/* Kept to a fraction of a microsecond: rounding each frame to a whole microsecond would throw
 * away the fraction every frame and bias the measured rate. */
static uint64_t frame_start_q16(const otc_sync_t *s, uint32_t frames_after_anchor)
{
    return s->anchor_q16 + (uint64_t)frames_after_anchor * (uint64_t)s->period_q16;
}

static uint32_t us_of(uint64_t q16)
{
    return (uint32_t)(q16 >> 16);
}

void otc_sync_beacon(otc_sync_t *s, uint32_t sync_us, uint32_t frame, const otc_layout_t *layout)
{
    uint32_t start = sync_us - s->cfg.sync_offset_us;
    s->layout = *layout;
    uint32_t n = frame - s->anchor_frame;
    if (s->locked && n >= 1 && n <= s->cfg.max_coast_frames + 1) {
        uint64_t predicted = frame_start_q16(s, n);
        /* The error in 1/65536 us; the whole microseconds by wrapping difference. */
        int64_t err_q16 = (int64_t)(int32_t)(start - us_of(predicted)) * 65536 - (int64_t)(predicted & 0xffffu);
        int32_t err = (int32_t)(err_q16 / 65536);
        s->last_error_us = err;
        int32_t mag = err < 0 ? -err : err;
        if ((uint32_t)mag <= s->cfg.relock_us) {
            /* The error built up over n frames: share the rate correction out per frame. */
            s->period_q16 = clamp_period(s, s->period_q16 + err_q16 / (1 << RATE_SHIFT) / (int64_t)n);
            s->anchor_q16 = predicted + (uint64_t)(err_q16 / (1 << PHASE_SHIFT));
            s->anchor_frame = frame;
            s->missed = 0;
            s->beacons++;
            return;
        }
        s->relocks++;
    }
    /* First beacon, or one that does not fit what we had: take it as it is. The rate already
     * learned is kept (it belongs to the crystals, not the lock). */
    s->locked = true;
    s->anchor_q16 = (uint64_t)start << 16;
    s->anchor_frame = frame;
    s->missed = 0;
    s->beacons = 1;
    s->last_error_us = 0;
}

bool otc_sync_missed(otc_sync_t *s)
{
    if (!s->locked) {
        return false;
    }
    if (++s->missed > s->cfg.max_coast_frames) {
        otc_sync_unlock(s);
        return false;
    }
    return true;
}

bool otc_sync_plan(const otc_sync_t *s, uint32_t frame, uint8_t slot, otc_frame_plan_t *plan)
{
    uint32_t n = frame - s->anchor_frame;
    if (!s->locked || n > s->cfg.max_coast_frames + 1 || slot >= s->layout.n_slots) {
        return false;
    }
    uint32_t start = us_of(frame_start_q16(s, n));
    /* Uncertainty grows with the time since the anchor, to the end of this frame. */
    uint64_t elapsed_us = (uint64_t)(n + 1) * OTC_FRAME_US;
    uint32_t guard = s->cfg.guard_us + (uint32_t)((elapsed_us * s->cfg.residual_ppm + 999999u) / 1000000u);
    uint32_t sync_late = s->cfg.sync_offset_us + guard + s->cfg.window_us;
    uint32_t down = start + scale(s, otc_layout_down_start_us(&s->layout, slot));
    *plan = (otc_frame_plan_t){
        .frame = frame,
        .start_us = start,
        .beacon_open_us = start - guard,
        .beacon_close_us = start + sync_late,
        .join_us = start + scale(s, otc_layout_join_start_us(&s->layout)),
        .up_us = start + scale(s, otc_layout_up_start_us(&s->layout, slot)),
        .down_open_us = down - guard,
        .down_close_us = down + sync_late,
        .guard_us = guard,
    };
    return true;
}

int32_t otc_sync_rate_ppb(const otc_sync_t *s)
{
    return (int32_t)(((s->period_q16 - NOMINAL_Q16) * 1000000000) / NOMINAL_Q16);
}

#include "otc/resync.h"

#include <string.h>

void otc_resync_init(otc_resync_t *r, uint16_t target)
{
    memset(r, 0, sizeof *r);
    r->target = target > OTC_RESYNC_CAPACITY / 2 ? OTC_RESYNC_CAPACITY / 2 : target;
    r->avg_fill_q8 = (int32_t)r->target << 8;
}

static void discard(otc_resync_t *r, uint16_t n)
{
    r->head = (uint16_t)((r->head + n) % OTC_RESYNC_CAPACITY);
    r->count = (uint16_t)(r->count - n);
}

void otc_resync_push(otc_resync_t *r, const int16_t *samples, uint16_t n)
{
    if (n > OTC_RESYNC_CAPACITY) {
        samples += n - OTC_RESYNC_CAPACITY;
        n = OTC_RESYNC_CAPACITY;
    }
    if (r->count + n > OTC_RESYNC_CAPACITY) {
        discard(r, (uint16_t)(r->count + n - OTC_RESYNC_CAPACITY));
        r->stats.overruns++;
    }
    uint16_t tail = (uint16_t)((r->head + r->count) % OTC_RESYNC_CAPACITY);
    for (uint16_t i = 0; i < n; i++) {
        r->buf[tail] = samples[i];
        tail = (uint16_t)((tail + 1) % OTC_RESYNC_CAPACITY);
    }
    r->count = (uint16_t)(r->count + n);
}

static int16_t peek(const otc_resync_t *r, uint16_t i)
{
    return r->buf[(r->head + i) % OTC_RESYNC_CAPACITY];
}

void otc_resync_pull(otc_resync_t *r, int16_t *out, uint16_t n)
{
    if (n == 0 || n > OTC_RESYNC_MAX_PULL) {
        return;
    }
    /* The level that matters is what will be left once this block has gone: that is what
     * `target` describes. Average it over about a second of pulls, so the block-sized ups
     * and downs of normal operation are not mistaken for drift. */
    int32_t left = r->count > n ? (int32_t)r->count - n : 0;
    r->avg_fill_q8 += ((left << 8) - r->avg_fill_q8) / 64;
    int32_t error = (r->avg_fill_q8 >> 8) - (int32_t)r->target;

    uint16_t take = n;
    if (error > OTC_RESYNC_DEADBAND && r->count > n) {
        take = (uint16_t)(n + 1); /* too full: use up one extra sample */
    } else if (error < -OTC_RESYNC_DEADBAND && r->count >= n && n > 1) {
        take = (uint16_t)(n - 1); /* too empty: make n samples out of n - 1 */
    }

    if (r->count < take) {
        /* Not enough: give what there is, then silence. */
        uint16_t have = r->count;
        for (uint16_t i = 0; i < have; i++) {
            out[i] = peek(r, i);
        }
        memset(out + have, 0, (size_t)(n - have) * sizeof out[0]);
        discard(r, have);
        r->stats.underruns++;
        r->avg_fill_q8 = (int32_t)r->target << 8; /* start the average afresh */
        return;
    }

    if (take == n) {
        for (uint16_t i = 0; i < n; i++) {
            out[i] = peek(r, i);
        }
    } else {
        /* Stretch or squeeze `take` samples onto n by straight-line interpolation: the
         * first and last samples line up, the ones between slide by a fraction. */
        for (uint16_t i = 0; i < n; i++) {
            uint32_t pos_q16 = (uint32_t)(((uint64_t)i * (take - 1) << 16) / (uint32_t)(n - 1));
            uint16_t k = (uint16_t)(pos_q16 >> 16);
            int32_t frac = (int32_t)(pos_q16 & 0xFFFFu);
            int32_t a = peek(r, k);
            int32_t b = k + 1 < take ? peek(r, (uint16_t)(k + 1)) : a;
            out[i] = (int16_t)(a + (((b - a) * frac) >> 16));
        }
        /* The average now overstates (or understates) the fill by the sample just removed
         * (or added); move it too, so one correction is not counted again. */
        if (take > n) {
            r->stats.dropped++;
            r->avg_fill_q8 -= 1 << 8;
        } else {
            r->stats.inserted++;
            r->avg_fill_q8 += 1 << 8;
        }
    }
    discard(r, take);
}

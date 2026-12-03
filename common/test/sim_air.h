/*
 * A simulated air for the link logic: devices with their own drifting clocks carry out the
 * radio operations their link hands out (radio_op.h), and a packet reaches a receiver if it
 * listens on the same channel when the sync word arrives, nothing else on that channel
 * overlaps it, and the dice for loss allow it.
 *
 * Global time is in microseconds as a double. A device's clock runs `ppm` fast and starts at
 * `offset`, so the 32-bit wrap is exercised too.
 *
 * Header-only, for the host tests (and later the PC simulator).
 */
#ifndef SIM_AIR_H
#define SIM_AIR_H

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "otc/protocol.h"
#include "otc/radio_op.h"

#define SIM_MAX_DEVS 16
#define SIM_MAX_AIR 64
#define SIM_SYNC_US ((double)OTC_AIR_SYNC_US)

typedef struct {
    void *obj;
    void (*next)(void *obj, uint32_t now_us, otc_radio_op_t *op);
    void (*done)(void *obj, const otc_radio_result_t *res);
    double ppm;
    uint32_t offset;
    bool muted;     /* radio dead: sends nothing, hears nothing */
    double loss[2]; /* chance a packet to or from this device on antenna A/B is lost */
    int16_t rssi_dbm;
    /* running state */
    double now_g;
    bool has_op;
    otc_radio_op_t op;
    double start_g, end_g;
    bool matched, collided;
    double match_g;
    int16_t match_rssi;
    uint8_t buf[128];
    uint8_t len;
    uint32_t tx_count, rx_count;
} sim_dev_t;

typedef struct {
    uint8_t channel;
    double start_g, end_g;
} sim_tx_t;

typedef struct {
    sim_dev_t *devs[SIM_MAX_DEVS];
    int n_devs;
    sim_tx_t air[SIM_MAX_AIR];
    unsigned air_next;
    double now_g;
    unsigned rng;
    double jitter_us; /* timestamp error, either way */
    uint32_t collisions;
} sim_air_t;

static inline double sim_rand01(sim_air_t *a)
{
    a->rng = a->rng * 1664525u + 1013904223u;
    return (double)(a->rng >> 8) / 16777216.0;
}

static inline uint32_t sim_local(const sim_dev_t *d, double g)
{
    return d->offset + (uint32_t)(int64_t)llround(g * (1.0 + d->ppm / 1e6));
}

static inline double sim_global(const sim_dev_t *d, uint32_t local)
{
    /* Relative to the device's present, so the 32-bit wrap does no harm. */
    int32_t ahead = (int32_t)(local - sim_local(d, d->now_g));
    return d->now_g + (double)ahead / (1.0 + d->ppm / 1e6);
}

static inline double sim_airtime_us(uint8_t len)
{
    return (double)otc_airtime_us(len); /* measured on the LR2021 (protocol.h) */
}

static inline void sim_add(sim_air_t *a, sim_dev_t *d)
{
    d->now_g = a->now_g;
    d->has_op = false;
    a->devs[a->n_devs++] = d;
}

static inline double sim_event_g(const sim_dev_t *d)
{
    if (d->op.kind == OTC_OP_TX) {
        return d->start_g;
    }
    return d->matched ? d->match_g : d->end_g;
}

static void sim_tx(sim_air_t *a, sim_dev_t *tx)
{
    otc_radio_result_t res = {.kind = OTC_RES_DONE};
    if (tx->start_g < tx->now_g - 0.5) {
        res.kind = OTC_RES_SKIPPED; /* asked to send in the past */
        tx->done(tx->obj, &res);
        tx->has_op = false;
        return;
    }
    double start = tx->start_g, end = start + sim_airtime_us(tx->op.len);
    tx->now_g = end;
    tx->tx_count++;
    if (!tx->muted) {
        bool collided = false;
        for (unsigned i = 0; i < SIM_MAX_AIR; i++) {
            const sim_tx_t *o = &a->air[i];
            if (o->end_g > start && o->start_g < end && o->channel == tx->op.channel) {
                collided = true;
            }
        }
        if (collided) {
            a->collisions++;
        }
        a->air[a->air_next++ % SIM_MAX_AIR] = (sim_tx_t){tx->op.channel, start, end};
        double sync = start + SIM_SYNC_US;
        for (int i = 0; i < a->n_devs; i++) {
            sim_dev_t *rx = a->devs[i];
            if (rx == tx || rx->muted || !rx->has_op || rx->op.kind != OTC_OP_RX ||
                rx->op.channel != tx->op.channel) {
                continue;
            }
            double open = rx->start_g > rx->now_g ? rx->start_g : rx->now_g;
            if (sync < open || sync > rx->end_g) {
                continue;
            }
            if (rx->matched) {
                rx->collided = true; /* a second packet on top of the one being received */
                continue;
            }
            double p = tx->loss[tx->op.antenna] + rx->loss[rx->op.antenna];
            if (sim_rand01(a) < p) {
                continue;
            }
            rx->matched = true;
            rx->collided = collided;
            rx->match_g = sync;
            rx->match_rssi = (int16_t)(tx->rssi_dbm < rx->rssi_dbm ? tx->rssi_dbm : rx->rssi_dbm);
            memcpy(rx->buf, tx->op.data, tx->op.len);
            rx->len = tx->op.len;
        }
    }
    tx->done(tx->obj, &res);
    tx->has_op = false;
}

static void sim_rx(sim_air_t *a, sim_dev_t *rx)
{
    otc_radio_result_t res = {.kind = OTC_RES_DONE};
    rx->now_g = sim_event_g(rx);
    if (rx->matched) {
        double j = a->jitter_us > 0 ? (sim_rand01(a) * 2.0 - 1.0) * a->jitter_us : 0.0;
        res.sync_us = sim_local(rx, rx->match_g + j);
        res.rssi_dbm = rx->match_rssi;
        if (rx->collided) {
            res.kind = OTC_RES_RX_BAD;
        } else {
            res.kind = OTC_RES_RX_OK;
            res.data = rx->buf;
            res.len = rx->len;
            rx->rx_count++;
        }
    }
    rx->done(rx->obj, &res);
    rx->has_op = false;
}

/* Run until global time `until_g`. */
static void sim_run(sim_air_t *a, double until_g)
{
    for (;;) {
        sim_dev_t *first = NULL;
        double first_g = 0;
        for (int i = 0; i < a->n_devs; i++) {
            sim_dev_t *d = a->devs[i];
            if (!d->has_op) {
                d->next(d->obj, sim_local(d, d->now_g), &d->op);
                d->start_g = sim_global(d, d->op.at_us);
                d->end_g = d->op.kind == OTC_OP_RX ? sim_global(d, d->op.until_us) : d->start_g;
                d->matched = d->collided = false;
                d->has_op = true;
            }
            double g = sim_event_g(d);
            if (first == NULL || g < first_g) {
                first = d;
                first_g = g;
            }
        }
        if (first == NULL || first_g > until_g) {
            a->now_g = until_g;
            for (int i = 0; i < a->n_devs; i++) {
                if (a->devs[i]->now_g < until_g && !a->devs[i]->has_op) {
                    a->devs[i]->now_g = until_g;
                }
            }
            return;
        }
        a->now_g = first_g;
        if (first->op.kind == OTC_OP_TX) {
            sim_tx(a, first);
        } else {
            sim_rx(a, first);
        }
    }
}

#endif /* SIM_AIR_H */

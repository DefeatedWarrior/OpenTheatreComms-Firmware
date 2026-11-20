/*
 * A virtual base station for testing a pack's real radio task without a second radio.
 *
 * It carries an otc_cell_t (the real cell logic) on its own clock, `ppm` away from the pack's,
 * and stands in for the air between the two. The pack's radio task does its operations at the
 * real moments; instead of driving a radio it tells this when its transmission's first bit went
 * out (otc_vbase_sent) or when its receiver opened (otc_vbase_opened), and asks what it heard
 * (otc_vbase_hear). The base's own operations run lazily, in order, as the pack's time passes:
 * a base transmission is heard if the pack was listening on that channel when its sync word
 * arrived, and the base hears the pack's transmissions the same way.
 *
 * Portable and allocation-free: the beltpack runs it on the chip (`radio sim`), and
 * common/test/test_vbase.c runs it on the Mac.
 */
#ifndef OTC_VBASE_H
#define OTC_VBASE_H

#include <stdbool.h>
#include <stdint.h>

#include "otc/cell.h"
#include "otc/radio_op.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_VBASE_SYNC_US 37u /* preamble and sync word on air at 1.3 Mb/s */
#define OTC_VBASE_AIR 4u      /* pack transmissions held until the base has listened past them */

typedef struct {
    otc_cell_t *cell;
    int32_t ppm;
    uint32_t loss_pct;
    /* base time = anchor_base + d + d x ppm / 1e6, d = pack time - anchor_pack */
    uint32_t anchor_pack, anchor_base;
    bool has_op;
    otc_radio_op_t op;
    uint8_t op_buf[OTC_PKT_MAX_BYTES];
    struct {
        bool used;
        uint8_t channel;
        uint32_t start_us; /* pack time of the first bit */
        uint8_t len;
        uint8_t data[OTC_PKT_MAX_BYTES];
    } air[OTC_VBASE_AIR];
    uint8_t air_next;
    uint32_t rx_open_us;
    uint32_t rng;
    uint8_t rx_buf[OTC_PKT_MAX_BYTES];
    int16_t rssi_dbm[2]; /* what the pack hears on antennas A and B */
} otc_vbase_t;

/* `cell` must be initialised by the caller with a start time from otc_vbase_base_time(), and
 * outlive the vbase. `pack_now_us` and `base_now_us` are the two clocks at the same moment. */
void otc_vbase_init(otc_vbase_t *v, otc_cell_t *cell, uint32_t pack_now_us, uint32_t base_now_us, int32_t ppm,
                    uint32_t loss_pct, uint32_t seed);

uint32_t otc_vbase_base_time(const otc_vbase_t *v, uint32_t pack_us);
uint32_t otc_vbase_pack_time(const otc_vbase_t *v, uint32_t base_us);

/* The pack's transmission `op` left its antenna, first bit at pack time `first_bit_us`. */
void otc_vbase_sent(otc_vbase_t *v, const otc_radio_op_t *op, uint32_t first_bit_us);

/* The pack's receiver opened for `op` at pack time `open_us`. */
void otc_vbase_opened(otc_vbase_t *v, uint32_t open_us);

/* What the pack's open receiver heard by op->until_us: true and *res filled (sync_us, rssi,
 * data valid until the next call) if a beacon or downlink arrived, false if nothing did. */
bool otc_vbase_hear(otc_vbase_t *v, const otc_radio_op_t *op, otc_radio_result_t *res);

/* Time on air of a packet, first bit to last. */
uint32_t otc_vbase_airtime_us(uint8_t len);

#ifdef __cplusplus
}
#endif

#endif /* OTC_VBASE_H */

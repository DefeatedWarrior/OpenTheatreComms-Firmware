#include "otc/vbase.h"

#include <string.h>

static uint32_t next_rand(otc_vbase_t *v)
{
    v->rng = v->rng * 1664525u + 1013904223u;
    return v->rng >> 8;
}

static bool lost(otc_vbase_t *v)
{
    return next_rand(v) % 100u < v->loss_pct;
}

uint32_t otc_vbase_airtime_us(uint8_t len)
{
    return OTC_VBASE_SYNC_US + (uint32_t)(len + 4u) * 80u / 13u; /* header and CRC, 1.3 Mb/s */
}

void otc_vbase_init(otc_vbase_t *v, otc_cell_t *cell, uint32_t pack_now_us, uint32_t base_now_us, int32_t ppm,
                    uint32_t loss_pct, uint32_t seed)
{
    memset(v, 0, sizeof *v);
    v->cell = cell;
    v->ppm = ppm;
    v->loss_pct = loss_pct;
    v->anchor_pack = pack_now_us;
    v->anchor_base = base_now_us;
    v->rng = seed;
    v->rssi_dbm[0] = -60;
    v->rssi_dbm[1] = -66;
}

uint32_t otc_vbase_base_time(const otc_vbase_t *v, uint32_t pack_us)
{
    int32_t d = (int32_t)(pack_us - v->anchor_pack);
    return v->anchor_base + (uint32_t)d + (uint32_t)(int32_t)((int64_t)d * v->ppm / 1000000);
}

uint32_t otc_vbase_pack_time(const otc_vbase_t *v, uint32_t base_us)
{
    int32_t d = (int32_t)(base_us - v->anchor_base);
    return v->anchor_pack + (uint32_t)d - (uint32_t)(int32_t)((int64_t)d * v->ppm / 1000000);
}

/* Keep the anchors near the present so the 32-bit differences never overflow. */
static void reanchor(otc_vbase_t *v, uint32_t now)
{
    if ((int32_t)(now - v->anchor_pack) > 600000000) { /* every ten minutes */
        uint32_t base = otc_vbase_base_time(v, now);
        v->anchor_pack = now;
        v->anchor_base = base;
    }
}

void otc_vbase_sent(otc_vbase_t *v, const otc_radio_op_t *op, uint32_t first_bit_us)
{
    unsigned i = v->air_next++ % OTC_VBASE_AIR;
    v->air[i].used = true;
    v->air[i].channel = op->channel;
    v->air[i].start_us = first_bit_us;
    v->air[i].len = op->len;
    memcpy(v->air[i].data, op->data, op->len);
}

void otc_vbase_opened(otc_vbase_t *v, uint32_t open_us)
{
    v->rx_open_us = open_us;
}

/* The base listened in `op` (pack times start..end): did it hear one of the pack's? */
static void base_listened(otc_vbase_t *v, uint32_t start, uint32_t end)
{
    otc_radio_result_t r = {.kind = OTC_RES_DONE};
    for (unsigned i = 0; i < OTC_VBASE_AIR; i++) {
        if (!v->air[i].used || v->air[i].channel != v->op.channel) {
            continue;
        }
        uint32_t sync = v->air[i].start_us + OTC_VBASE_SYNC_US;
        if ((int32_t)(sync - start) >= 0 && (int32_t)(end - sync) >= 0) {
            v->air[i].used = false;
            if (!lost(v)) {
                r = (otc_radio_result_t){.kind = OTC_RES_RX_OK,
                                         .sync_us = otc_vbase_base_time(v, sync),
                                         .rssi_dbm = -62,
                                         .data = v->air[i].data,
                                         .len = v->air[i].len};
            }
            break;
        }
    }
    v->has_op = false;
    otc_cell_done(v->cell, &r);
}

bool otc_vbase_hear(otc_vbase_t *v, const otc_radio_op_t *listen, otc_radio_result_t *heard)
{
    reanchor(v, v->rx_open_us);
    /* A 300 ms scan covers about 60 of the base's operations; the bound is only a safety. */
    for (int guard = 0; guard < 1024; guard++) {
        if (!v->has_op) {
            otc_cell_next(v->cell, &v->op);
            if (v->op.kind == OTC_OP_TX) {
                memcpy(v->op_buf, v->op.data, v->op.len);
                v->op.data = v->op_buf;
            }
            v->has_op = true;
        }
        uint32_t start = otc_vbase_pack_time(v, v->op.at_us);
        if (v->op.kind == OTC_OP_RX) {
            uint32_t end = otc_vbase_pack_time(v, v->op.until_us);
            if ((int32_t)(end - listen->until_us) > 0) {
                return false; /* still listening when the pack's window closes */
            }
            base_listened(v, start, end);
            continue;
        }
        if ((int32_t)(start - listen->until_us) > 0) {
            return false; /* sends after the pack's window closes */
        }
        uint32_t sync = start + OTC_VBASE_SYNC_US;
        bool hit = v->op.channel == listen->channel && (int32_t)(sync - v->rx_open_us) >= 0 &&
                   (int32_t)(listen->until_us - sync) >= 0;
        v->has_op = false;
        const otc_radio_result_t done = {.kind = OTC_RES_DONE};
        if (hit && !lost(v)) {
            memcpy(v->rx_buf, v->op_buf, v->op.len);
            *heard = (otc_radio_result_t){.kind = OTC_RES_RX_OK,
                                          .sync_us = sync + next_rand(v) % 5u - 2u, /* +-2 us */
                                          .rssi_dbm = v->rssi_dbm[listen->antenna & 1u],
                                          .data = v->rx_buf,
                                          .len = v->op.len};
            otc_cell_done(v->cell, &done);
            return true;
        }
        otc_cell_done(v->cell, &done);
    }
    return false;
}

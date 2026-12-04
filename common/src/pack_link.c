#include "otc/pack_link.h"

#include <string.h>

#include "otc/crypto.h"
#include "otc/hop.h"

#define RSSI_FLOOR_DBM (-130) /* what a missed beacon counts as, for choosing an antenna */

otc_pack_link_config_t otc_pack_link_default_config(void)
{
    return (otc_pack_link_config_t){
        .n_channels = OTC_BAND_DEFAULT_COUNT,
        .sync = otc_sync_default_config(),
        .join_wait_frames = 8,
    };
}

void otc_pack_link_init(otc_pack_link_t *l, const otc_pack_link_config_t *cfg,
                        const otc_pack_link_hooks_t *hooks)
{
    memset(l, 0, sizeof *l);
    l->cfg = *cfg;
    l->hooks = *hooks;
    otc_sync_init(&l->sync, &cfg->sync);
    otc_ctrl_init(&l->ctrl);
    l->state = OTC_LINK_SCAN;
    l->ant_rssi_q4[0] = l->ant_rssi_q4[1] = RSSI_FLOOR_DBM * 16;
}

uint8_t otc_pack_link_loss(const otc_pack_link_t *l)
{
    uint32_t n = 0;
    for (uint16_t h = l->down_history; h != 0u; h &= (uint16_t)(h - 1u)) {
        n++;
    }
    return (uint8_t)(n > 15u ? 15u : n);
}

uint8_t otc_pack_link_antenna(const otc_pack_link_t *l)
{
    return l->ant_rssi_q4[0] >= l->ant_rssi_q4[1] ? 0u : 1u;
}

bool otc_pack_link_send_ctrl(otc_pack_link_t *l, uint8_t type, const uint8_t *payload, uint8_t len)
{
    return l->state == OTC_LINK_CONNECTED && otc_ctrl_send(&l->ctrl, type, payload, len);
}

static uint8_t channel_of(const otc_pack_link_t *l, uint32_t frame)
{
    return otc_hop_channel(l->hop_seed, frame, l->cfg.n_channels);
}

static void go_scan(otc_pack_link_t *l)
{
    l->state = OTC_LINK_SCAN;
    l->phase = PL_PHASE_BEACON;
    l->scan_until_us = 0;
    l->scan_active = false;
    otc_sync_unlock(&l->sync);
    l->stats.scans++;
    /* pack_id and slot are kept: after a short outage the base may still hold our slot. */
}

void otc_pack_link_pair_start(otc_pack_link_t *l, const uint8_t pub[OTC_PAIR_PUB_BYTES])
{
    memcpy(l->pair_pub, pub, OTC_PAIR_PUB_BYTES);
    l->pairing = true;
    l->pair_answered = false;
    l->pair_name[0] = '\0';
    l->have_session = false;
    l->pack_id = OTC_PACK_ID_NONE;
    l->nonce = 0;
    l->cell_id = 0;
    go_scan(l);
}

void otc_pack_link_pair_stop(otc_pack_link_t *l)
{
    l->pairing = false;
    l->pack_id = OTC_PACK_ID_NONE;
    l->have_session = false;
    l->nonce = 0;
    go_scan(l);
}

static void go_join(otc_pack_link_t *l)
{
    l->state = OTC_LINK_JOIN;
    l->join_wait = 0;
    l->join_tries = 0;
}

static void go_connected(otc_pack_link_t *l, uint8_t pack_id, uint8_t slot, bool fresh)
{
    if (fresh && !l->pairing) {
        uint8_t key[OTC_KEY_BYTES];
        otc_session_key(l->cfg.key, l->cfg.uid, l->nonce, l->join_frame, pack_id, key);
        otc_aes_init(&l->session, key);
        l->have_session = true;
    }
    l->nonce = 0;
    l->state = OTC_LINK_CONNECTED;
    l->pack_id = pack_id;
    l->slot = slot;
    l->down_history = 0;
    if (fresh) {
        /* A new join: the base starts its control numbers again too. On a resume the base kept
         * its numbers, so we keep ours. */
        otc_ctrl_init(&l->ctrl);
    }
}

static void next_frame(otc_pack_link_t *l)
{
    l->frame++;
    l->phase = PL_PHASE_BEACON;
    l->beacon_heard = false;
    if (l->join_wait > 0u) {
        l->join_wait--;
    }
}

/* Plan the frame being run. False if that is impossible (the lock or the layout changed). */
static bool plan(otc_pack_link_t *l)
{
    uint8_t slot = l->state == OTC_LINK_CONNECTED ? l->slot : 0u;
    l->plan_ok = otc_sync_plan(&l->sync, l->frame, slot, &l->plan);
    return l->plan_ok;
}

/* A received packet: is it a beacon of our cell? Takes it if so. */
static bool take_beacon(otc_pack_link_t *l, const otc_radio_result_t *res, uint8_t heard_on)
{
    otc_beacon_t b;
    if (res->kind != OTC_RES_RX_OK) {
        return false;
    }
    size_t len;
    if (l->pairing) {
        /* No key yet: the tag cannot be checked, only stepped over. */
        len = res->len > OTC_TAG_BYTES ? res->len - OTC_TAG_BYTES : 0u;
    } else {
        len = otc_beacon_open(res->data, res->len, l->cfg.key);
        if (len == 0u) {
            l->stats.bad_tags++; /* another network's, or forged */
            return false;
        }
    }
    uint16_t want_net = l->pairing ? l->pair_net_id : l->cfg.net_id;
    if (!otc_beacon_decode(&b, res->data, len) || b.version != OTC_PROTO_VERSION ||
        (b.net_id != want_net && !(l->pairing && l->state == OTC_LINK_SCAN))) {
        return false;
    }
    bool pair_open = b.has_ctrl && b.ctrl.type == OTC_CTRL_PAIR_OPEN;
    if (l->pairing && l->state == OTC_LINK_SCAN && !pair_open) {
        return false; /* only a base in pairing mode */
    }
    if (l->pairing && pair_open) {
        uint8_t n = b.ctrl.len < OTC_NAME_MAX_BYTES ? b.ctrl.len : (uint8_t)OTC_NAME_MAX_BYTES;
        if (n > 0u) { /* a base with no name sends no data: memcpy from NULL is undefined even for 0 bytes */
            memcpy(l->pair_name, b.ctrl.data, n);
        }
        l->pair_name[n] = '\0';
    }
    if (l->state == OTC_LINK_SCAN) {
        uint32_t seed = otc_hop_seed(b.net_id, b.cell_id);
        if (otc_hop_channel(seed, b.frame, l->cfg.n_channels) != heard_on) {
            return false; /* a different band or channel count: not one we can follow */
        }
        if (b.cell_id != l->cell_id || (l->have_session && b.frame <= l->session_frame)) {
            /* A different base, or one whose counter went back (it restarted, or this is a
             * recorded beacon): no slot to resume, and the session key must not be used again
             * at frames it has already sealed. */
            l->pack_id = OTC_PACK_ID_NONE;
            l->have_session = false;
            if (b.cell_id == l->cell_id) {
                l->stats.stale_beacons++;
            }
        }
        l->cell_id = b.cell_id;
        l->hop_seed = seed;
        if (l->pairing) {
            l->pair_net_id = b.net_id;
        }
    } else if (b.cell_id != l->cell_id || channel_of(l, b.frame) != heard_on) {
        return false; /* another cell that happens to be on this channel */
    } else if (b.frame != l->frame) {
        /* Locked, we know which frame this is. A beacon that says otherwise is a replay (it
         * would wind our counter back into nonces already used) or a restarted base: treat it
         * as missed, and if it goes on the lock is lost and the scan sorts it out. */
        l->stats.stale_beacons++;
        return false;
    }
    otc_sync_beacon(&l->sync, res->sync_us, b.frame, &b.layout);
    l->frame = b.frame;
    l->beacon = b; /* b.ctrl points into res->data: used before this call returns */
    l->beacon_heard = true;
    return true;
}

static bool join_answer(otc_pack_link_t *l, otc_join_ack_t *a)
{
    const otc_beacon_t *b = &l->beacon;
    return l->nonce != 0u && b->has_ctrl && b->ctrl.type == OTC_CTRL_JOIN_ACK &&
           otc_join_ack_verify(b->ctrl.data, b->ctrl.len, l->cfg.key, l->nonce) &&
           otc_join_ack_decode(a, b->ctrl.data, b->ctrl.len) &&
           memcmp(a->uid, l->cfg.uid, OTC_UID_BYTES) == 0 && a->slot < b->layout.n_slots &&
           b->slot_pack[a->slot] == a->pack_id && a->pack_id != OTC_PACK_ID_NONE;
}

static bool pair_slot_answer(otc_pack_link_t *l, otc_pair_slot_t *a)
{
    const otc_beacon_t *b = &l->beacon;
    return l->nonce != 0u && b->has_ctrl && b->ctrl.type == OTC_CTRL_PAIR_SLOT &&
           otc_pair_slot_decode(a, b->ctrl.data, b->ctrl.len) && a->nonce == l->nonce &&
           memcmp(a->uid, l->cfg.uid, OTC_UID_BYTES) == 0 && a->slot < b->layout.n_slots &&
           b->slot_pack[a->slot] == a->pack_id;
}

/* After this frame's beacon was heard: what else to do this frame. */
static void after_beacon(otc_pack_link_t *l)
{
    const otc_beacon_t *b = &l->beacon;
    if (l->state == OTC_LINK_JOIN && l->pairing) {
        otc_pair_slot_t a;
        if (pair_slot_answer(l, &a)) {
            l->stats.joins_accepted++;
            go_connected(l, a.pack_id, a.slot, true);
        }
    } else if (l->state == OTC_LINK_JOIN) {
        otc_join_ack_t a;
        if (join_answer(l, &a)) {
            l->stats.joins_accepted++;
            go_connected(l, a.pack_id, a.slot, true);
        } else if (l->nonce == 0u && l->have_session && l->pack_id != OTC_PACK_ID_NONE &&
                   l->slot < b->layout.n_slots && b->slot_pack[l->slot] == l->pack_id) {
            /* The base kept our slot, and with it our session key. Not once a request has
             * gone out since: the base may have taken it and moved to a new key, so wait for
             * its answer instead. */
            go_connected(l, l->pack_id, l->slot, false);
        }
    }
    if (l->state == OTC_LINK_CONNECTED) {
        if (l->slot >= b->layout.n_slots || b->slot_pack[l->slot] != l->pack_id) {
            l->stats.slot_losses++;
            l->pack_id = OTC_PACK_ID_NONE;
            go_join(l);
        } else if (plan(l)) {
            l->phase = PL_PHASE_UP;
            return;
        }
    }
    if (l->state == OTC_LINK_JOIN && b->join_open && l->join_wait == 0u && plan(l)) {
        /* Back off at random so two packs that collided do not collide again. */
        uint8_t spread = (uint8_t)(1u << (l->join_tries < 3u ? l->join_tries : 3u));
        if (l->hooks.random(l->hooks.ctx) % spread == 0u) {
            l->phase = PL_PHASE_JOIN;
            return;
        }
    }
    next_frame(l);
}

void otc_pack_link_next(otc_pack_link_t *l, uint32_t now_us, otc_radio_op_t *op)
{
    memset(op, 0, sizeof *op);
    if (l->state != OTC_LINK_SCAN && l->phase == PL_PHASE_BEACON && !plan(l)) {
        go_scan(l);
    }
    if (l->state == OTC_LINK_SCAN) {
        if (!l->scan_active) {
            /* Park on this channel long enough for the cell's hopping to come round to it. */
            l->scan_until_us = now_us + OTC_HOP_SCAN_FRAMES(l->cfg.n_channels) * OTC_FRAME_US;
            l->scan_active = true;
        }
        *op = (otc_radio_op_t){.kind = OTC_OP_RX, .channel = l->scan_channel, .antenna = l->beacon_antenna,
                               .at_us = now_us, .until_us = l->scan_until_us};
        return;
    }
    uint8_t ch = channel_of(l, l->frame);
    uint8_t ant = otc_pack_link_antenna(l);
    switch (l->phase) {
    case PL_PHASE_BEACON:
        *op = (otc_radio_op_t){.kind = OTC_OP_RX, .channel = ch, .antenna = l->beacon_antenna,
                               .at_us = l->plan.beacon_open_us, .until_us = l->plan.beacon_close_us};
        return;
    case PL_PHASE_JOIN: {
        l->nonce = l->hooks.random(l->hooks.ctx) | 1u; /* never 0: 0 means "no request out" */
        l->join_frame = l->frame;
        size_t n;
        if (l->pairing) {
            otc_pair_hello_t h = {.version = OTC_PROTO_VERSION, .net_id = l->pair_net_id, .nonce = l->nonce};
            memcpy(h.uid, l->cfg.uid, OTC_UID_BYTES);
            n = otc_pair_hello_encode(l->tx, sizeof l->tx, &h);
            l->stats.pair_hellos++;
        } else {
            otc_join_req_t r = {.version = OTC_PROTO_VERSION, .net_id = l->cfg.net_id, .nonce = l->nonce};
            memcpy(r.uid, l->cfg.uid, OTC_UID_BYTES);
            n = otc_join_req_encode(l->tx, sizeof l->tx, &r, l->cfg.key, l->frame);
        }
        *op = (otc_radio_op_t){.kind = OTC_OP_TX, .channel = ch, .antenna = ant, .at_us = l->plan.join_us,
                               .data = l->tx, .len = (uint8_t)n};
        return;
    }
    case PL_PHASE_UP: {
        if (l->pairing) {
            otc_pair_up_t pu = {.pack_id = l->pack_id, .seq = (uint16_t)l->frame};
            memcpy(pu.pub, l->pair_pub, sizeof pu.pub);
            size_t pn = otc_pair_up_encode(l->tx, sizeof l->tx, &pu);
            *op = (otc_radio_op_t){.kind = OTC_OP_TX, .channel = ch, .antenna = ant, .at_us = l->plan.up_us,
                                   .data = l->tx, .len = (uint8_t)pn};
            return;
        }
        otc_uplink_t u;
        memset(&u, 0, sizeof u);
        l->hooks.fill_uplink(l->hooks.ctx, l->frame, &u);
        u.pack_id = l->pack_id;
        u.seq = (uint16_t)l->frame;
        u.loss = otc_pack_link_loss(l);
        u.rssi_step = l->down_rssi_step;
        u.has_ctrl = otc_ctrl_on_tx(&l->ctrl, &u.ctrl_seq, &u.ctrl_ack, &u.ctrl);
        size_t n = otc_uplink_encode(l->tx, OTC_PKT_PLAIN_MAX, &u);
        if (n == 0u) {
            /* The application gave something out of range: send the header so the slot is
             * kept and the keys are seen, without the audio. */
            u.audio = NULL;
            u.audio_len = 0;
            u.battery_pct = u.battery_pct > 100u ? 100u : u.battery_pct;
            n = otc_uplink_encode(l->tx, OTC_PKT_PLAIN_MAX, &u);
        }
        const otc_pkt_ctx_t ctx = {.dir = OTC_DIR_UP, .pack_id = l->pack_id, .frame = l->frame,
                                   .net_id = l->cfg.net_id, .cell_id = l->cell_id};
        n = otc_pkt_seal(l->tx, n, sizeof l->tx, &l->session, &ctx);
        l->session_frame = l->frame;
        *op = (otc_radio_op_t){.kind = OTC_OP_TX, .channel = ch, .antenna = ant, .at_us = l->plan.up_us,
                               .data = l->tx, .len = (uint8_t)n};
        return;
    }
    case PL_PHASE_DOWN:
        *op = (otc_radio_op_t){.kind = OTC_OP_RX, .channel = ch, .antenna = ant,
                               .at_us = l->plan.down_open_us, .until_us = l->plan.down_close_us};
        return;
    }
}

static void antenna_heard(otc_pack_link_t *l, uint8_t ant, bool heard, int16_t rssi_dbm)
{
    int32_t target = (heard ? rssi_dbm : RSSI_FLOOR_DBM) * 16;
    l->ant_rssi_q4[ant] += (target - l->ant_rssi_q4[ant]) / 8;
}

static void pair_downlink_result(otc_pack_link_t *l, const otc_radio_result_t *res)
{
    otc_pair_down_t d;
    bool ok = res->kind == OTC_RES_RX_OK && otc_pair_down_decode(&d, res->data, res->len) &&
              d.pack_id == l->pack_id && d.seq == (uint16_t)l->frame;
    l->down_history = (uint16_t)((uint32_t)l->down_history << 1 | (ok ? 0u : 1u));
    if (!ok) {
        l->stats.downlinks_lost++;
        return;
    }
    l->stats.downlinks++;
    l->down_rssi_step = otc_rssi_to_step(res->rssi_dbm);
    if (d.has_answer && !l->pair_answered) {
        l->pair_answered = true;
        if (l->hooks.on_pair_answer != NULL) {
            l->hooks.on_pair_answer(l->hooks.ctx, l->pair_net_id, d.answer);
        }
    }
}

static void downlink_result(otc_pack_link_t *l, const otc_radio_result_t *res)
{
    if (l->pairing) {
        pair_downlink_result(l, res);
        return;
    }
    otc_downlink_t d;
    size_t len = 0;
    if (res->kind == OTC_RES_RX_OK && res->len <= sizeof l->rx) {
        const otc_pkt_ctx_t ctx = {.dir = OTC_DIR_DOWN, .pack_id = l->pack_id, .frame = l->frame,
                                   .net_id = l->cfg.net_id, .cell_id = l->cell_id};
        memcpy(l->rx, res->data, res->len);
        len = otc_pkt_open(l->rx, res->len, &l->session, &ctx);
        l->stats.bad_tags += len == 0u;
    }
    bool ok = len > 0u && otc_downlink_decode(&d, l->rx, len) && d.pack_id == l->pack_id &&
              d.seq == (uint16_t)l->frame;
    l->down_history = (uint16_t)((uint32_t)l->down_history << 1 | (ok ? 0u : 1u));
    if (!ok) {
        l->stats.downlinks_lost++;
        l->hooks.on_downlink_lost(l->hooks.ctx, l->frame);
        return;
    }
    l->stats.downlinks++;
    l->down_rssi_step = otc_rssi_to_step(res->rssi_dbm);
    if (otc_ctrl_on_rx(&l->ctrl, d.ctrl_seq, d.ctrl_ack, d.has_ctrl ? &d.ctrl : NULL)) {
        l->hooks.on_ctrl(l->hooks.ctx, &d.ctrl);
    }
    l->hooks.on_downlink(l->hooks.ctx, l->frame, &d);
}

void otc_pack_link_done(otc_pack_link_t *l, const otc_radio_result_t *res)
{
    if (l->state == OTC_LINK_SCAN) {
        if (take_beacon(l, res, l->scan_channel)) {
            l->scan_active = false;
            l->stats.beacons++;
            go_join(l);
            after_beacon(l);
        } else if (res->kind != OTC_RES_RX_OK && res->kind != OTC_RES_RX_BAD) {
            /* The time on this channel ran out: try the next one, on the other antenna. */
            l->scan_active = false;
            l->scan_channel = (uint8_t)((l->scan_channel + 1u) % l->cfg.n_channels);
            l->beacon_antenna ^= 1u;
        }
        /* Otherwise something else was heard: keep listening here until the time runs out. */
        return;
    }
    switch (l->phase) {
    case PL_PHASE_BEACON: {
        uint8_t ant = l->beacon_antenna;
        bool heard = take_beacon(l, res, channel_of(l, l->frame));
        antenna_heard(l, ant, heard, res->rssi_dbm);
        l->beacon_antenna ^= 1u;
        if (heard) {
            l->stats.beacons++;
            after_beacon(l);
            return;
        }
        l->stats.beacons_missed++;
        if (!otc_sync_missed(&l->sync)) {
            go_scan(l);
            return;
        }
        if (l->state == OTC_LINK_CONNECTED) {
            l->phase = PL_PHASE_UP; /* carry on from the estimate: audio keeps flowing */
        } else {
            next_frame(l);
        }
        return;
    }
    case PL_PHASE_JOIN:
        if (res->kind != OTC_RES_SKIPPED) {
            l->stats.joins_sent++;
            l->join_tries++;
            l->join_wait = l->cfg.join_wait_frames;
        }
        next_frame(l);
        return;
    case PL_PHASE_UP:
        if (res->kind == OTC_RES_SKIPPED) {
            l->stats.uplinks_skipped++;
        } else {
            l->stats.uplinks++;
        }
        l->phase = PL_PHASE_DOWN;
        return;
    case PL_PHASE_DOWN:
        downlink_result(l, res);
        next_frame(l);
        return;
    }
}

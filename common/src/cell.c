#include "otc/cell.h"

#include <string.h>

#include "otc/frame.h"
#include "otc/hop.h"

otc_cell_config_t otc_cell_default_config(void)
{
    return (otc_cell_config_t){
        .n_channels = OTC_BAND_DEFAULT_COUNT,
        /* From the airtime at 2.6 Mb/s and the LR2021's measured timing (PROTOCOL.md, "Frame";
         * DECISIONS.md, 2026-12-05): an uplink slot lets the base read the packet and restart its
         * receiver before the next, a downlink slot holds one whole send. 10 packs in 19.1 ms. */
        .layout = {.beacon_us = 900, .join_us = 400, .up_us = 720, .gap_us = 2000, .down_us = 860, .n_slots = 10},
        .sync_offset_us = OTC_AIR_SYNC_US,
        .rx_guard_us = 40,
        .rx_window_us = 40,
        .drop_frames = 250, /* 5 s */
        .ack_repeats = 4,
    };
}

void otc_cell_init(otc_cell_t *c, const otc_cell_config_t *cfg, const otc_cell_hooks_t *hooks,
                   uint32_t start_us, uint32_t first_frame)
{
    memset(c, 0, sizeof *c);
    c->cfg = *cfg;
    c->hooks = *hooks;
    c->frame = first_frame;
    c->frame_start_us = start_us;
    c->ack_sent = -1;
    for (unsigned i = 0; i < OTC_MAX_SLOTS; i++) {
        otc_ctrl_init(&c->slots[i].ctrl);
    }
}

int otc_cell_slot_of(const otc_cell_t *c, uint8_t pack_id)
{
    for (uint8_t i = 0; i < c->cfg.layout.n_slots; i++) {
        if (c->slots[i].used && c->slots[i].pack_id == pack_id) {
            return i;
        }
    }
    return -1;
}

uint8_t otc_cell_loss(const otc_cell_t *c, uint8_t slot)
{
    uint32_t n = 0;
    for (uint16_t h = c->slots[slot].history; h != 0u; h &= (uint16_t)(h - 1u)) {
        n++;
    }
    return (uint8_t)(n > 15u ? 15u : n);
}

bool otc_cell_send_ctrl(otc_cell_t *c, uint8_t pack_id, uint8_t type, const uint8_t *payload, uint8_t len)
{
    int s = otc_cell_slot_of(c, pack_id);
    return s >= 0 && otc_ctrl_send(&c->slots[s].ctrl, type, payload, len);
}

static uint8_t channel(const otc_cell_t *c)
{
    return otc_hop_channel(otc_hop_seed(c->cfg.net_id, c->cfg.cell_id), c->frame, c->cfg.n_channels);
}

static bool any_free(const otc_cell_t *c)
{
    for (uint8_t i = 0; i < c->cfg.layout.n_slots; i++) {
        if (!c->slots[i].used) {
            return true;
        }
    }
    return false;
}

/* The pack ID for a permanent ID: the one it had before, or the lowest unused. */
static uint8_t pack_id_for(otc_cell_t *c, const uint8_t uid[OTC_UID_BYTES])
{
    for (uint8_t i = 0; i < c->n_ids; i++) {
        if (memcmp(c->ids[i].uid, uid, OTC_UID_BYTES) == 0) {
            return c->ids[i].pack_id;
        }
    }
    if (c->n_ids >= OTC_CELL_MAX_IDS) {
        return OTC_PACK_ID_NONE;
    }
    uint8_t id = 1;
    for (bool taken = true; taken; id++) {
        taken = false;
        for (uint8_t i = 0; i < c->n_ids; i++) {
            taken = taken || c->ids[i].pack_id == id;
        }
        if (!taken) {
            break;
        }
    }
    memcpy(c->ids[c->n_ids].uid, uid, OTC_UID_BYTES);
    c->ids[c->n_ids].pack_id = id;
    c->n_ids++;
    return id;
}

void otc_cell_pair_open(otc_cell_t *c, uint32_t frames, const char *name)
{
    c->pair.open = true;
    c->pair.until = c->frame + frames;
    size_t n = name ? strlen(name) : 0u;
    n = n > OTC_NAME_MAX_BYTES ? OTC_NAME_MAX_BYTES : n;
    memcpy(c->pair.name, name ? name : "", n);
    c->pair.name_len = (uint8_t)n;
}

void otc_cell_pair_close(otc_cell_t *c)
{
    c->pair.open = false;
}

bool otc_cell_pair_is_open(const otc_cell_t *c)
{
    return c->pair.open;
}

bool otc_cell_pair_answer(otc_cell_t *c, uint8_t slot, const uint8_t answer[OTC_PAIR_ANSWER_LEN])
{
    if (slot >= OTC_MAX_SLOTS || !c->slots[slot].used || !c->slots[slot].pairing) {
        return false;
    }
    memcpy(c->slots[slot].answer, answer, OTC_PAIR_ANSWER_LEN);
    c->slots[slot].has_answer = true;
    return true;
}

/* The entry for a pack's answer: its own older one, a free one, or the next in turn. */
static unsigned ack_entry(otc_cell_t *c, const uint8_t uid[OTC_UID_BYTES])
{
    unsigned pick = OTC_CELL_ACK_QUEUE;
    for (unsigned i = 0; i < OTC_CELL_ACK_QUEUE && pick == OTC_CELL_ACK_QUEUE; i++) {
        if (memcmp(c->acks[i].uid, uid, OTC_UID_BYTES) == 0 && c->acks[i].repeats > 0u) {
            pick = i; /* a newer request from the same pack replaces its old answer */
        }
    }
    for (unsigned i = 0; i < OTC_CELL_ACK_QUEUE && pick == OTC_CELL_ACK_QUEUE; i++) {
        if (c->acks[i].repeats == 0u) {
            pick = i;
        }
    }
    if (pick == OTC_CELL_ACK_QUEUE) {
        pick = c->ack_next; /* all busy: the pack will ask again */
    }
    memcpy(c->acks[pick].uid, uid, OTC_UID_BYTES);
    c->acks[pick].repeats = c->cfg.ack_repeats;
    return pick;
}

static void queue_ack(otc_cell_t *c, const otc_join_ack_t *a, uint32_t nonce)
{
    unsigned pick = ack_entry(c, a->uid);
    c->acks[pick].type = OTC_CTRL_JOIN_ACK;
    otc_join_ack_encode(c->acks[pick].buf, sizeof c->acks[pick].buf, a, c->cfg.key, nonce);
}

static void queue_pair_slot(otc_cell_t *c, const otc_pair_slot_t *s)
{
    unsigned pick = ack_entry(c, s->uid);
    c->acks[pick].type = OTC_CTRL_PAIR_SLOT;
    otc_pair_slot_encode(c->acks[pick].buf, sizeof c->acks[pick].buf, s);
}

/* A slot for this pack: its own if it has one, else a free one; -1 if none. */
static int slot_for(otc_cell_t *c, uint8_t id)
{
    int slot = id == OTC_PACK_ID_NONE ? -1 : otc_cell_slot_of(c, id);
    for (uint8_t i = 0; slot < 0 && id != OTC_PACK_ID_NONE && i < c->cfg.layout.n_slots; i++) {
        if (!c->slots[i].used) {
            slot = i;
        }
    }
    return slot;
}

static void handle_pair_hello(otc_cell_t *c, const otc_radio_result_t *res)
{
    otc_pair_hello_t h;
    if (!c->pair.open || !otc_pair_hello_decode(&h, res->data, res->len) || h.version != OTC_PROTO_VERSION ||
        h.net_id != c->cfg.net_id) {
        c->stats.joins_bad++;
        return;
    }
    c->stats.pair_hellos++;
    uint8_t id = pack_id_for(c, h.uid);
    int slot = slot_for(c, id);
    if (slot < 0) {
        c->stats.joins_refused++;
        return;
    }
    otc_cell_slot_t *s = &c->slots[slot];
    memset(s, 0, sizeof *s);
    s->used = true;
    s->pairing = true;
    s->pack_id = id;
    memcpy(s->uid, h.uid, OTC_UID_BYTES);
    otc_ctrl_init(&s->ctrl);
    otc_pair_slot_t a = {.nonce = h.nonce, .pack_id = id, .slot = (uint8_t)slot};
    memcpy(a.uid, h.uid, OTC_UID_BYTES);
    queue_pair_slot(c, &a);
}

static void handle_join(otc_cell_t *c, const otc_radio_result_t *res)
{
    if (res->kind == OTC_RES_RX_OK && otc_pkt_type(res->data, res->len) == OTC_PKT_PAIR_HELLO) {
        handle_pair_hello(c, res);
        return;
    }
    otc_join_req_t r;
    if (res->kind != OTC_RES_RX_OK || !otc_join_req_verify(res->data, res->len, c->cfg.key, c->frame) ||
        !otc_join_req_decode(&r, res->data, res->len) || r.version != OTC_PROTO_VERSION ||
        r.net_id != c->cfg.net_id) {
        if (res->kind == OTC_RES_RX_OK) {
            c->stats.joins_bad++;
        }
        return;
    }
    c->stats.joins_heard++;
    uint8_t id = pack_id_for(c, r.uid);
    int slot = slot_for(c, id);
    if (slot < 0) {
        c->stats.joins_refused++;
        return;
    }
    otc_cell_slot_t *s = &c->slots[slot];
    memset(s, 0, sizeof *s);
    s->used = true;
    s->pack_id = id;
    memcpy(s->uid, r.uid, OTC_UID_BYTES);
    otc_ctrl_init(&s->ctrl); /* a join starts both ends' control numbers again */
    uint8_t key[OTC_KEY_BYTES];
    otc_session_key(c->cfg.key, r.uid, r.nonce, c->frame, id, key);
    otc_aes_init(&s->session, key);
    otc_join_ack_t a = {.pack_id = id, .slot = (uint8_t)slot};
    memcpy(a.uid, r.uid, OTC_UID_BYTES);
    queue_ack(c, &a, r.nonce);
    if (c->hooks.on_join != NULL) {
        c->hooks.on_join(c->hooks.ctx, (uint8_t)slot, id, r.uid);
    }
}

static void build_beacon(otc_cell_t *c, otc_radio_op_t *op)
{
    otc_beacon_t b;
    memset(&b, 0, sizeof b);
    c->join_open = any_free(c);
    b.join_open = c->join_open;
    b.server = c->cfg.server;
    b.no_server = c->cfg.no_server;
    b.version = OTC_PROTO_VERSION;
    b.net_id = c->cfg.net_id;
    b.cell_id = c->cfg.cell_id;
    b.frame = c->frame;
    b.layout = c->cfg.layout;
    for (uint8_t i = 0; i < c->cfg.layout.n_slots; i++) {
        b.slot_pack[i] = c->slots[i].used ? c->slots[i].pack_id : OTC_PACK_ID_NONE;
    }
    c->ack_sent = -1;
    for (unsigned k = 0; k < OTC_CELL_ACK_QUEUE; k++) {
        unsigned i = (c->ack_next + k) % OTC_CELL_ACK_QUEUE;
        if (c->acks[i].repeats > 0u) {
            b.has_ctrl = true;
            b.ctrl = (otc_ctrl_block_t){.type = c->acks[i].type, .len = OTC_JOIN_ACK_BYTES, .data = c->acks[i].buf};
            c->ack_sent = (int8_t)i;
            c->ack_next = (uint8_t)((i + 1u) % OTC_CELL_ACK_QUEUE);
            break;
        }
    }
    if (c->pair.open && (int32_t)(c->frame - c->pair.until) >= 0) {
        c->pair.open = false;
    }
    if (!b.has_ctrl && c->pair.open) {
        b.has_ctrl = true;
        b.ctrl = (otc_ctrl_block_t){.type = OTC_CTRL_PAIR_OPEN, .len = c->pair.name_len, .data = c->pair.name};
    }
    size_t n = otc_beacon_encode(c->tx, sizeof c->tx - OTC_TAG_BYTES, &b);
    n = otc_beacon_seal(c->tx, n, sizeof c->tx, c->cfg.key);
    *op = (otc_radio_op_t){.kind = OTC_OP_TX, .channel = channel(c), .at_us = c->frame_start_us,
                           .data = c->tx, .len = (uint8_t)n};
}

static void rx_window(const otc_cell_t *c, uint32_t start_in_frame, otc_radio_op_t *op)
{
    uint32_t at = c->frame_start_us + start_in_frame;
    *op = (otc_radio_op_t){.kind = OTC_OP_RX, .channel = channel(c), .at_us = at - c->cfg.rx_guard_us,
                           .until_us = at + c->cfg.sync_offset_us + c->cfg.rx_window_us};
}

static bool next_used(otc_cell_t *c)
{
    while (c->index < c->cfg.layout.n_slots && !c->slots[c->index].used) {
        c->index++;
    }
    return c->index < c->cfg.layout.n_slots;
}

void otc_cell_next(otc_cell_t *c, otc_radio_op_t *op)
{
    memset(op, 0, sizeof *op);
    for (;;) {
        switch (c->phase) {
        case CELL_PHASE_BEACON:
            build_beacon(c, op);
            return;
        case CELL_PHASE_JOIN:
            rx_window(c, otc_layout_join_start_us(&c->cfg.layout), op);
            return;
        case CELL_PHASE_UP:
            if (next_used(c)) {
                rx_window(c, otc_layout_up_start_us(&c->cfg.layout, c->index), op);
                return;
            }
            c->phase = CELL_PHASE_DOWN;
            c->index = 0;
            break;
        case CELL_PHASE_DOWN:
            if (next_used(c) && c->slots[c->index].pairing) {
                otc_cell_slot_t *s = &c->slots[c->index];
                otc_pair_down_t pd = {.pack_id = s->pack_id, .seq = (uint16_t)c->frame, .has_answer = s->has_answer};
                memcpy(pd.answer, s->answer, sizeof pd.answer);
                size_t n = otc_pair_down_encode(c->tx, sizeof c->tx, &pd);
                *op = (otc_radio_op_t){.kind = OTC_OP_TX, .channel = channel(c),
                                       .at_us = c->frame_start_us +
                                                otc_layout_down_start_us(&c->cfg.layout, c->index),
                                       .data = c->tx, .len = (uint8_t)n};
                return;
            }
            if (next_used(c)) {
                otc_cell_slot_t *s = &c->slots[c->index];
                otc_downlink_t d;
                memset(&d, 0, sizeof d);
                c->hooks.fill_downlink(c->hooks.ctx, c->frame, c->index, &d);
                d.pack_id = s->pack_id;
                d.seq = (uint16_t)c->frame;
                d.loss = otc_cell_loss(c, c->index);
                d.rssi_step = s->rssi_step;
                d.has_ctrl = otc_ctrl_on_tx(&s->ctrl, &d.ctrl_seq, &d.ctrl_ack, &d.ctrl);
                size_t n = otc_downlink_encode(c->tx, OTC_PKT_PLAIN_MAX, &d);
                if (n == 0u) {
                    d.audio = NULL;
                    d.audio_len = 0;
                    n = otc_downlink_encode(c->tx, OTC_PKT_PLAIN_MAX, &d);
                }
                const otc_pkt_ctx_t ctx = {.dir = OTC_DIR_DOWN, .pack_id = s->pack_id, .frame = c->frame,
                                           .net_id = c->cfg.net_id, .cell_id = c->cfg.cell_id};
                n = otc_pkt_seal(c->tx, n, sizeof c->tx, &s->session, &ctx);
                *op = (otc_radio_op_t){.kind = OTC_OP_TX, .channel = channel(c),
                                       .at_us = c->frame_start_us +
                                                otc_layout_down_start_us(&c->cfg.layout, c->index),
                                       .data = c->tx, .len = (uint8_t)n};
                return;
            }
            c->frame++;
            c->frame_start_us += OTC_FRAME_US;
            c->phase = CELL_PHASE_BEACON;
            break;
        }
    }
}

/* A pack's silence: count it, and free its slot after drop_frames. */
static void slot_missed(otc_cell_t *c, uint8_t slot)
{
    otc_cell_slot_t *s = &c->slots[slot];
    s->history = (uint16_t)((uint32_t)s->history << 1 | 1u);
    c->stats.uplinks_lost++;
    if (!s->pairing && c->hooks.on_uplink_lost != NULL) {
        c->hooks.on_uplink_lost(c->hooks.ctx, c->frame, slot, s->pack_id);
    }
    if (++s->missed >= c->cfg.drop_frames) {
        uint8_t id = s->pack_id;
        bool pairing = s->pairing;
        s->used = false;
        s->pairing = false;
        c->stats.leaves++;
        if (!pairing && c->hooks.on_leave != NULL) {
            c->hooks.on_leave(c->hooks.ctx, slot, id);
        }
    }
}

static void pair_uplink_result(otc_cell_t *c, uint8_t slot, const otc_radio_result_t *res)
{
    otc_cell_slot_t *s = &c->slots[slot];
    otc_pair_up_t u;
    if (res->kind != OTC_RES_RX_OK || !otc_pair_up_decode(&u, res->data, res->len) || u.pack_id != s->pack_id ||
        u.seq != (uint16_t)c->frame) {
        slot_missed(c, slot);
        return;
    }
    c->stats.uplinks++;
    s->missed = 0;
    s->history = (uint16_t)((uint32_t)s->history << 1);
    if (!s->pair_asked) {
        s->pair_asked = true;
        c->stats.pair_requests++;
        if (c->hooks.on_pair_request != NULL) {
            c->hooks.on_pair_request(c->hooks.ctx, slot, s->pack_id, s->uid, u.pub);
        }
    }
}

static void uplink_result(otc_cell_t *c, uint8_t slot, const otc_radio_result_t *res)
{
    otc_cell_slot_t *s = &c->slots[slot];
    if (s->pairing) {
        pair_uplink_result(c, slot, res);
        return;
    }
    otc_uplink_t u;
    size_t len = 0;
    if (res->kind == OTC_RES_RX_OK && res->len <= sizeof c->rx) {
        const otc_pkt_ctx_t ctx = {.dir = OTC_DIR_UP, .pack_id = s->pack_id, .frame = c->frame,
                                   .net_id = c->cfg.net_id, .cell_id = c->cfg.cell_id};
        memcpy(c->rx, res->data, res->len);
        len = otc_pkt_open(c->rx, res->len, &s->session, &ctx);
        c->stats.bad_tags += len == 0u;
    }
    bool ok = len > 0u && otc_uplink_decode(&u, c->rx, len) && u.pack_id == s->pack_id &&
              u.seq == (uint16_t)c->frame;
    if (!ok) {
        slot_missed(c, slot);
        return;
    }
    s->history = (uint16_t)((uint32_t)s->history << 1);
    c->stats.uplinks++;
    s->missed = 0;
    s->rssi_step = otc_rssi_to_step(res->rssi_dbm);
    if (otc_ctrl_on_rx(&s->ctrl, u.ctrl_seq, u.ctrl_ack, u.has_ctrl ? &u.ctrl : NULL) &&
        c->hooks.on_ctrl != NULL) {
        c->hooks.on_ctrl(c->hooks.ctx, slot, s->pack_id, &u.ctrl);
    }
    c->hooks.on_uplink(c->hooks.ctx, c->frame, slot, &u, res->rssi_dbm);
}

void otc_cell_done(otc_cell_t *c, const otc_radio_result_t *res)
{
    if (res->kind == OTC_RES_SKIPPED) {
        c->stats.skipped++;
    }
    switch (c->phase) {
    case CELL_PHASE_BEACON:
        if (res->kind != OTC_RES_SKIPPED) {
            c->stats.beacons++;
            if (c->ack_sent >= 0 && c->acks[c->ack_sent].repeats > 0u) {
                c->acks[c->ack_sent].repeats--;
            }
        }
        c->phase = c->join_open ? CELL_PHASE_JOIN : CELL_PHASE_UP;
        c->index = 0;
        return;
    case CELL_PHASE_JOIN:
        handle_join(c, res);
        c->phase = CELL_PHASE_UP;
        c->index = 0;
        return;
    case CELL_PHASE_UP:
        uplink_result(c, c->index, res);
        c->index++;
        return;
    case CELL_PHASE_DOWN:
        if (res->kind != OTC_RES_SKIPPED) {
            c->stats.downlinks++;
        }
        c->index++;
        return;
    }
}

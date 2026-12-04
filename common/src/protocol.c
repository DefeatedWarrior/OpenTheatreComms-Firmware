#include "otc/protocol.h"

#include <string.h>

#include "otc/frame.h"
#include "otc/mac.h"

/* Every packet goes through buffers of OTC_PKT_MAX_BYTES, beacons (with their tag) included. */
_Static_assert(OTC_BEACON_MAX_BYTES + OTC_TAG_BYTES <= OTC_PKT_MAX_BYTES, "a beacon must fit a packet buffer");
_Static_assert(OTC_JOIN_REQ_BYTES <= OTC_PKT_MAX_BYTES, "a join request must fit a packet buffer");
_Static_assert(OTC_PAIR_HELLO_BYTES <= OTC_JOIN_REQ_BYTES, "a pairing hello must fit the join slot");
_Static_assert(OTC_PAIR_SLOT_BYTES <= OTC_CTRL_PAYLOAD_MAX, "a pairing slot answer must fit a control block");
_Static_assert(OTC_PAIR_DOWN_MAX_BYTES <= OTC_PKT_MAX_BYTES && OTC_PAIR_UP_BYTES <= OTC_PKT_MAX_BYTES,
               "pairing packets must fit a slot");

/* Flag bits in the low nibble of byte 0. */
#define F_CTRL 0x8u /* uplink, downlink: a control block follows the header */
#define F_DTX 0x4u  /* uplink, downlink: no audio in this packet */
#define F_UP_REPLY 0x2u
#define F_DOWN_CALL 0x2u
#define F_BCN_JOIN_OPEN 0x8u
#define F_BCN_SERVER 0x4u
#define F_BCN_NO_SERVER 0x2u
#define F_BCN_CTRL 0x1u

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool pack_id_ok(uint8_t id)
{
    return id >= 1u && id <= OTC_PACK_ID_MAX;
}

static bool ctrl_ok(const otc_ctrl_block_t *c)
{
    return c->len <= OTC_CTRL_PAYLOAD_MAX && (c->len == 0u || c->data != NULL);
}

/* Bytes a control block takes on the wire. */
static size_t ctrl_wire_len(const otc_ctrl_block_t *c)
{
    return 2u + c->len;
}

static size_t ctrl_put(uint8_t *out, const otc_ctrl_block_t *c)
{
    out[0] = (uint8_t)(1u + c->len);
    out[1] = c->type;
    if (c->len > 0u) {
        memcpy(out + 2, c->data, c->len);
    }
    return ctrl_wire_len(c);
}

/* Parse a control block at `in`. Returns the bytes used, or 0 if it is malformed. */
static size_t ctrl_get(otc_ctrl_block_t *c, const uint8_t *in, size_t avail)
{
    if (avail < 2u) {
        return 0;
    }
    size_t blen = in[0];
    if (blen < 1u || blen > OTC_CTRL_MAX_BYTES - 1u || 1u + blen > avail) {
        return 0;
    }
    c->type = in[1];
    c->len = (uint8_t)(blen - 1u);
    c->data = c->len > 0u ? in + 2 : NULL;
    return 1u + blen;
}

otc_pkt_type_t otc_pkt_type(const uint8_t *buf, size_t len)
{
    if (buf == NULL || len == 0u) {
        return OTC_PKT_INVALID;
    }
    switch (buf[0] >> 4) {
    case OTC_PKT_BEACON:
        return OTC_PKT_BEACON;
    case OTC_PKT_JOIN_REQ:
        return OTC_PKT_JOIN_REQ;
    case OTC_PKT_UPLINK:
        return OTC_PKT_UPLINK;
    case OTC_PKT_DOWNLINK:
        return OTC_PKT_DOWNLINK;
    case OTC_PKT_PAIR_HELLO:
        return OTC_PKT_PAIR_HELLO;
    case OTC_PKT_PAIR_UP:
        return OTC_PKT_PAIR_UP;
    case OTC_PKT_PAIR_DOWN:
        return OTC_PKT_PAIR_DOWN;
    default:
        return OTC_PKT_INVALID;
    }
}

/* The parts of the uplink and downlink that are laid out the same way. */
typedef struct {
    uint8_t pack_id;
    uint16_t seq;
    uint8_t b4, b5;
    uint8_t loss, rssi_step, ctrl_seq, ctrl_ack;
    bool has_ctrl;
    otc_ctrl_block_t ctrl;
    const uint8_t *audio;
    uint8_t audio_len;
} audio_pkt_t;

static size_t audio_pkt_encode(uint8_t *out, size_t cap, uint8_t type, uint8_t flags,
                               const audio_pkt_t *p)
{
    if (out == NULL || !pack_id_ok(p->pack_id) || p->loss > 15u || p->rssi_step > 15u ||
        p->ctrl_seq > 15u || p->ctrl_ack > 15u) {
        return 0;
    }
    if (p->has_ctrl && !ctrl_ok(&p->ctrl)) {
        return 0;
    }
    if (p->audio_len > OTC_AUDIO_MAX_BYTES || (p->audio_len > 0u && p->audio == NULL)) {
        return 0;
    }
    size_t total = OTC_HDR_BYTES + (p->has_ctrl ? ctrl_wire_len(&p->ctrl) : 0u) + p->audio_len;
    if (total > cap || total > OTC_PKT_PLAIN_MAX) {
        return 0;
    }
    if (p->has_ctrl) {
        flags |= F_CTRL;
    }
    if (p->audio_len == 0u) {
        flags |= F_DTX;
    }
    out[0] = (uint8_t)((type << 4) | flags);
    out[1] = p->pack_id;
    put16(out + 2, p->seq);
    out[4] = p->b4;
    out[5] = p->b5;
    out[6] = (uint8_t)(p->rssi_step | (p->loss << 4));
    out[7] = (uint8_t)(p->ctrl_ack | (p->ctrl_seq << 4));
    size_t n = OTC_HDR_BYTES;
    if (p->has_ctrl) {
        n += ctrl_put(out + n, &p->ctrl);
    }
    if (p->audio_len > 0u) {
        memcpy(out + n, p->audio, p->audio_len);
        n += p->audio_len;
    }
    return n;
}

static bool audio_pkt_decode(audio_pkt_t *p, uint8_t type, uint8_t *flags, const uint8_t *in,
                             size_t len)
{
    if (in == NULL || len < OTC_HDR_BYTES || len > OTC_PKT_PLAIN_MAX || (in[0] >> 4) != type) {
        return false;
    }
    *flags = in[0] & 0x0fu;
    p->pack_id = in[1];
    if (!pack_id_ok(p->pack_id)) {
        return false;
    }
    p->seq = get16(in + 2);
    p->b4 = in[4];
    p->b5 = in[5];
    p->rssi_step = in[6] & 0x0fu;
    p->loss = in[6] >> 4;
    p->ctrl_ack = in[7] & 0x0fu;
    p->ctrl_seq = in[7] >> 4;
    size_t n = OTC_HDR_BYTES;
    p->has_ctrl = (*flags & F_CTRL) != 0u;
    p->ctrl = (otc_ctrl_block_t){0};
    if (p->has_ctrl) {
        size_t used = ctrl_get(&p->ctrl, in + n, len - n);
        if (used == 0u) {
            return false;
        }
        n += used;
    }
    size_t audio_len = len - n;
    if (audio_len > OTC_AUDIO_MAX_BYTES) {
        return false;
    }
    /* The flag and the length must agree: a mismatch means a corrupt or foreign packet. */
    if (((*flags & F_DTX) != 0u) != (audio_len == 0u)) {
        return false;
    }
    p->audio_len = (uint8_t)audio_len;
    p->audio = audio_len > 0u ? in + n : NULL;
    return true;
}

size_t otc_uplink_encode(uint8_t *out, size_t cap, const otc_uplink_t *u)
{
    if (u == NULL || u->key_mask > 0x0fu || u->call_mask > 0x0fu || u->battery_pct > 100u) {
        return 0;
    }
    audio_pkt_t p = {
        .pack_id = u->pack_id,
        .seq = u->seq,
        .b4 = (uint8_t)(u->key_mask | (u->call_mask << 4)),
        .b5 = (uint8_t)(u->battery_pct | (u->charging ? 0x80u : 0u)),
        .loss = u->loss,
        .rssi_step = u->rssi_step,
        .ctrl_seq = u->ctrl_seq,
        .ctrl_ack = u->ctrl_ack,
        .has_ctrl = u->has_ctrl,
        .ctrl = u->ctrl,
        .audio = u->audio,
        .audio_len = u->audio_len,
    };
    return audio_pkt_encode(out, cap, OTC_PKT_UPLINK, u->reply ? F_UP_REPLY : 0u, &p);
}

bool otc_uplink_decode(otc_uplink_t *u, const uint8_t *in, size_t len)
{
    audio_pkt_t p;
    uint8_t flags;
    if (u == NULL || !audio_pkt_decode(&p, OTC_PKT_UPLINK, &flags, in, len)) {
        return false;
    }
    uint8_t battery = p.b5 & 0x7fu;
    *u = (otc_uplink_t){
        .pack_id = p.pack_id,
        .seq = p.seq,
        .key_mask = p.b4 & 0x0fu,
        .call_mask = p.b4 >> 4,
        .reply = (flags & F_UP_REPLY) != 0u,
        .battery_pct = battery > 100u ? 100u : battery,
        .charging = (p.b5 & 0x80u) != 0u,
        .loss = p.loss,
        .rssi_step = p.rssi_step,
        .ctrl_seq = p.ctrl_seq,
        .ctrl_ack = p.ctrl_ack,
        .has_ctrl = p.has_ctrl,
        .ctrl = p.ctrl,
        .audio = p.audio,
        .audio_len = p.audio_len,
    };
    return true;
}

size_t otc_downlink_encode(uint8_t *out, size_t cap, const otc_downlink_t *d)
{
    if (d == NULL || d->call_keys > 0x0fu || d->activity > 0x0fu || d->caller_id > OTC_PACK_ID_MAX) {
        return 0;
    }
    audio_pkt_t p = {
        .pack_id = d->pack_id,
        .seq = d->seq,
        .b4 = d->caller_id,
        .b5 = (uint8_t)(d->activity | (d->call_keys << 4)),
        .loss = d->loss,
        .rssi_step = d->rssi_step,
        .ctrl_seq = d->ctrl_seq,
        .ctrl_ack = d->ctrl_ack,
        .has_ctrl = d->has_ctrl,
        .ctrl = d->ctrl,
        .audio = d->audio,
        .audio_len = d->audio_len,
    };
    return audio_pkt_encode(out, cap, OTC_PKT_DOWNLINK, d->call ? F_DOWN_CALL : 0u, &p);
}

bool otc_downlink_decode(otc_downlink_t *d, const uint8_t *in, size_t len)
{
    audio_pkt_t p;
    uint8_t flags;
    if (d == NULL || !audio_pkt_decode(&p, OTC_PKT_DOWNLINK, &flags, in, len)) {
        return false;
    }
    if (p.b4 > OTC_PACK_ID_MAX) {
        return false;
    }
    *d = (otc_downlink_t){
        .pack_id = p.pack_id,
        .seq = p.seq,
        .call = (flags & F_DOWN_CALL) != 0u,
        .caller_id = p.b4,
        .call_keys = p.b5 >> 4,
        .activity = p.b5 & 0x0fu,
        .loss = p.loss,
        .rssi_step = p.rssi_step,
        .ctrl_seq = p.ctrl_seq,
        .ctrl_ack = p.ctrl_ack,
        .has_ctrl = p.has_ctrl,
        .ctrl = p.ctrl,
        .audio = p.audio,
        .audio_len = p.audio_len,
    };
    return true;
}

size_t otc_beacon_encode(uint8_t *out, size_t cap, const otc_beacon_t *b)
{
    if (out == NULL || b == NULL || !otc_layout_valid(&b->layout) || (b->server && b->no_server)) {
        return 0;
    }
    if (b->has_ctrl && !ctrl_ok(&b->ctrl)) {
        return 0;
    }
    uint8_t n_slots = b->layout.n_slots;
    for (uint8_t i = 0; i < n_slots; i++) {
        if (b->slot_pack[i] > OTC_PACK_ID_MAX) {
            return 0;
        }
    }
    size_t total = OTC_BEACON_FIXED_BYTES + n_slots + (b->has_ctrl ? ctrl_wire_len(&b->ctrl) : 0u);
    if (total > cap) {
        return 0;
    }
    uint8_t flags = (uint8_t)((b->join_open ? F_BCN_JOIN_OPEN : 0u) | (b->server ? F_BCN_SERVER : 0u) |
                              (b->no_server ? F_BCN_NO_SERVER : 0u) | (b->has_ctrl ? F_BCN_CTRL : 0u));
    out[0] = (uint8_t)((OTC_PKT_BEACON << 4) | flags);
    out[1] = b->version;
    put16(out + 2, b->net_id);
    out[4] = b->cell_id;
    put32(out + 5, b->frame);
    out[9] = n_slots;
    out[10] = (uint8_t)(b->layout.beacon_us / OTC_LAYOUT_UNIT_US);
    out[11] = (uint8_t)(b->layout.join_us / OTC_LAYOUT_UNIT_US);
    out[12] = (uint8_t)(b->layout.up_us / OTC_LAYOUT_UNIT_US);
    out[13] = (uint8_t)(b->layout.gap_us / OTC_LAYOUT_UNIT_US);
    out[14] = (uint8_t)(b->layout.down_us / OTC_LAYOUT_UNIT_US);
    memcpy(out + OTC_BEACON_FIXED_BYTES, b->slot_pack, n_slots);
    size_t n = OTC_BEACON_FIXED_BYTES + n_slots;
    if (b->has_ctrl) {
        n += ctrl_put(out + n, &b->ctrl);
    }
    return n;
}

bool otc_beacon_decode(otc_beacon_t *b, const uint8_t *in, size_t len)
{
    if (b == NULL || in == NULL || len < OTC_BEACON_FIXED_BYTES || len > OTC_BEACON_MAX_BYTES ||
        (in[0] >> 4) != OTC_PKT_BEACON) {
        return false;
    }
    uint8_t flags = in[0] & 0x0fu;
    *b = (otc_beacon_t){
        .join_open = (flags & F_BCN_JOIN_OPEN) != 0u,
        .server = (flags & F_BCN_SERVER) != 0u,
        .no_server = (flags & F_BCN_NO_SERVER) != 0u,
        .version = in[1],
        .net_id = get16(in + 2),
        .cell_id = in[4],
        .frame = get32(in + 5),
        .layout =
            {
                .n_slots = in[9],
                .beacon_us = (uint16_t)(in[10] * OTC_LAYOUT_UNIT_US),
                .join_us = (uint16_t)(in[11] * OTC_LAYOUT_UNIT_US),
                .up_us = (uint16_t)(in[12] * OTC_LAYOUT_UNIT_US),
                .gap_us = (uint16_t)(in[13] * OTC_LAYOUT_UNIT_US),
                .down_us = (uint16_t)(in[14] * OTC_LAYOUT_UNIT_US),
            },
        .has_ctrl = (flags & F_BCN_CTRL) != 0u,
    };
    if ((b->server && b->no_server) || !otc_layout_valid(&b->layout)) {
        return false;
    }
    size_t n = OTC_BEACON_FIXED_BYTES + b->layout.n_slots;
    if (len < n) {
        return false;
    }
    for (uint8_t i = 0; i < b->layout.n_slots; i++) {
        uint8_t id = in[OTC_BEACON_FIXED_BYTES + i];
        if (id > OTC_PACK_ID_MAX) {
            return false;
        }
        b->slot_pack[i] = id;
    }
    if (b->has_ctrl) {
        size_t used = ctrl_get(&b->ctrl, in + n, len - n);
        if (used == 0u) {
            return false;
        }
        n += used;
    }
    return n == len;
}

/* --- joining --- */

#define JOIN_REQ_SIGNED_BYTES 14u
#define JOIN_ACK_SIGNED_BYTES 8u
#define JOIN_ACK_DOMAIN 0xA1u /* first byte of the answer's hash input; no request starts with it */

static uint32_t join_req_tag(const uint8_t *pkt, const uint8_t key[OTC_KEY_BYTES], uint32_t frame)
{
    uint8_t m[JOIN_REQ_SIGNED_BYTES + 4u];
    memcpy(m, pkt, JOIN_REQ_SIGNED_BYTES);
    put32(m + JOIN_REQ_SIGNED_BYTES, frame);
    return otc_mac32(key, m, sizeof m);
}

size_t otc_join_req_encode(uint8_t *out, size_t cap, const otc_join_req_t *r,
                           const uint8_t key[OTC_KEY_BYTES], uint32_t frame)
{
    if (out == NULL || r == NULL || key == NULL || cap < OTC_JOIN_REQ_BYTES) {
        return 0;
    }
    out[0] = (uint8_t)(OTC_PKT_JOIN_REQ << 4);
    out[1] = r->version;
    put16(out + 2, r->net_id);
    memcpy(out + 4, r->uid, OTC_UID_BYTES);
    put32(out + 10, r->nonce);
    put32(out + 14, join_req_tag(out, key, frame));
    return OTC_JOIN_REQ_BYTES;
}

bool otc_join_req_decode(otc_join_req_t *r, const uint8_t *in, size_t len)
{
    if (r == NULL || in == NULL || len != OTC_JOIN_REQ_BYTES || (in[0] >> 4) != OTC_PKT_JOIN_REQ) {
        return false;
    }
    r->version = in[1];
    r->net_id = get16(in + 2);
    memcpy(r->uid, in + 4, OTC_UID_BYTES);
    r->nonce = get32(in + 10);
    r->tag = get32(in + 14);
    return true;
}

bool otc_join_req_verify(const uint8_t *in, size_t len, const uint8_t key[OTC_KEY_BYTES],
                         uint32_t frame)
{
    if (in == NULL || key == NULL || len != OTC_JOIN_REQ_BYTES ||
        (in[0] >> 4) != OTC_PKT_JOIN_REQ) {
        return false;
    }
    return get32(in + 14) == join_req_tag(in, key, frame);
}

static uint32_t join_ack_tag(const uint8_t *payload, const uint8_t key[OTC_KEY_BYTES],
                             uint32_t nonce)
{
    uint8_t m[1u + JOIN_ACK_SIGNED_BYTES + 4u];
    m[0] = JOIN_ACK_DOMAIN;
    memcpy(m + 1, payload, JOIN_ACK_SIGNED_BYTES);
    put32(m + 1 + JOIN_ACK_SIGNED_BYTES, nonce);
    return otc_mac32(key, m, sizeof m);
}

size_t otc_join_ack_encode(uint8_t *out, size_t cap, const otc_join_ack_t *a,
                           const uint8_t key[OTC_KEY_BYTES], uint32_t nonce)
{
    if (out == NULL || a == NULL || key == NULL || cap < OTC_JOIN_ACK_BYTES ||
        !pack_id_ok(a->pack_id) || a->slot >= OTC_MAX_SLOTS) {
        return 0;
    }
    memcpy(out, a->uid, OTC_UID_BYTES);
    out[6] = a->pack_id;
    out[7] = a->slot;
    put32(out + 8, join_ack_tag(out, key, nonce));
    return OTC_JOIN_ACK_BYTES;
}

bool otc_join_ack_decode(otc_join_ack_t *a, const uint8_t *in, size_t len)
{
    if (a == NULL || in == NULL || len != OTC_JOIN_ACK_BYTES || !pack_id_ok(in[6]) ||
        in[7] >= OTC_MAX_SLOTS) {
        return false;
    }
    memcpy(a->uid, in, OTC_UID_BYTES);
    a->pack_id = in[6];
    a->slot = in[7];
    a->tag = get32(in + 8);
    return true;
}

bool otc_join_ack_verify(const uint8_t *in, size_t len, const uint8_t key[OTC_KEY_BYTES],
                         uint32_t nonce)
{
    if (in == NULL || key == NULL || len != OTC_JOIN_ACK_BYTES) {
        return false;
    }
    return get32(in + 8) == join_ack_tag(in, key, nonce);
}

/* --- link quality --- */

uint8_t otc_rssi_to_step(int rssi_dbm)
{
    if (rssi_dbm <= -110) {
        return 0;
    }
    if (rssi_dbm >= -35) {
        return 15;
    }
    return (uint8_t)((rssi_dbm + 110) / 5);
}

int otc_step_to_rssi(uint8_t step)
{
    if (step > 15u) {
        step = 15u;
    }
    return -110 + 5 * (int)step;
}

/* ================= Pairing ================= */

#define PAIR_DOWN_ANSWER_FLAG 0x08u

size_t otc_pair_hello_encode(uint8_t *out, size_t cap, const otc_pair_hello_t *h)
{
    if (out == NULL || h == NULL || cap < OTC_PAIR_HELLO_BYTES) {
        return 0;
    }
    out[0] = (uint8_t)(OTC_PKT_PAIR_HELLO << 4);
    out[1] = h->version;
    put16(out + 2, h->net_id);
    memcpy(out + 4, h->uid, OTC_UID_BYTES);
    put32(out + 10, h->nonce);
    return OTC_PAIR_HELLO_BYTES;
}

bool otc_pair_hello_decode(otc_pair_hello_t *h, const uint8_t *in, size_t len)
{
    if (h == NULL || in == NULL || len != OTC_PAIR_HELLO_BYTES || in[0] != (uint8_t)(OTC_PKT_PAIR_HELLO << 4)) {
        return false;
    }
    h->version = in[1];
    h->net_id = get16(in + 2);
    memcpy(h->uid, in + 4, OTC_UID_BYTES);
    h->nonce = get32(in + 10);
    return true;
}

size_t otc_pair_slot_encode(uint8_t *out, size_t cap, const otc_pair_slot_t *s)
{
    if (out == NULL || s == NULL || cap < OTC_PAIR_SLOT_BYTES || !pack_id_ok(s->pack_id) || s->slot >= OTC_MAX_SLOTS) {
        return 0;
    }
    memcpy(out, s->uid, OTC_UID_BYTES);
    put32(out + 6, s->nonce);
    out[10] = s->pack_id;
    out[11] = s->slot;
    return OTC_PAIR_SLOT_BYTES;
}

bool otc_pair_slot_decode(otc_pair_slot_t *s, const uint8_t *in, size_t len)
{
    if (s == NULL || in == NULL || len != OTC_PAIR_SLOT_BYTES || !pack_id_ok(in[10]) || in[11] >= OTC_MAX_SLOTS) {
        return false;
    }
    memcpy(s->uid, in, OTC_UID_BYTES);
    s->nonce = get32(in + 6);
    s->pack_id = in[10];
    s->slot = in[11];
    return true;
}

size_t otc_pair_up_encode(uint8_t *out, size_t cap, const otc_pair_up_t *u)
{
    if (out == NULL || u == NULL || cap < OTC_PAIR_UP_BYTES || !pack_id_ok(u->pack_id)) {
        return 0;
    }
    out[0] = (uint8_t)(OTC_PKT_PAIR_UP << 4);
    out[1] = u->pack_id;
    put16(out + 2, u->seq);
    memcpy(out + 4, u->pub, OTC_PAIR_PUB_BYTES);
    return OTC_PAIR_UP_BYTES;
}

bool otc_pair_up_decode(otc_pair_up_t *u, const uint8_t *in, size_t len)
{
    if (u == NULL || in == NULL || len != OTC_PAIR_UP_BYTES || in[0] != (uint8_t)(OTC_PKT_PAIR_UP << 4) ||
        !pack_id_ok(in[1])) {
        return false;
    }
    u->pack_id = in[1];
    u->seq = get16(in + 2);
    memcpy(u->pub, in + 4, OTC_PAIR_PUB_BYTES);
    return true;
}

size_t otc_pair_down_encode(uint8_t *out, size_t cap, const otc_pair_down_t *d)
{
    size_t n = d == NULL ? 0u : 4u + (d->has_answer ? OTC_PAIR_ANSWER_LEN : 0u);
    if (out == NULL || d == NULL || cap < n || !pack_id_ok(d->pack_id)) {
        return 0;
    }
    out[0] = (uint8_t)(OTC_PKT_PAIR_DOWN << 4 | (d->has_answer ? PAIR_DOWN_ANSWER_FLAG : 0u));
    out[1] = d->pack_id;
    put16(out + 2, d->seq);
    if (d->has_answer) {
        memcpy(out + 4, d->answer, OTC_PAIR_ANSWER_LEN);
    }
    return n;
}

bool otc_pair_down_decode(otc_pair_down_t *d, const uint8_t *in, size_t len)
{
    if (d == NULL || in == NULL || len < 4u || (in[0] >> 4) != OTC_PKT_PAIR_DOWN || !pack_id_ok(in[1])) {
        return false;
    }
    bool answer = (in[0] & PAIR_DOWN_ANSWER_FLAG) != 0u;
    if (len != 4u + (answer ? OTC_PAIR_ANSWER_LEN : 0u) || (in[0] & 0x07u) != 0u) {
        return false;
    }
    d->pack_id = in[1];
    d->seq = get16(in + 2);
    d->has_answer = answer;
    if (answer) {
        memcpy(d->answer, in + 4, OTC_PAIR_ANSWER_LEN);
    }
    return true;
}

void otc_key_profile_default(otc_key_profile_t keys[OTC_NUM_KEYS])
{
    for (uint8_t k = 0; k < OTC_NUM_KEYS; k++) {
        keys[k] = (otc_key_profile_t){.channel = k, .talk = true, .listen = true};
    }
}

size_t otc_key_profile_encode(uint8_t *out, size_t cap, const otc_key_profile_t keys[OTC_NUM_KEYS])
{
    if (out == NULL || keys == NULL || cap < OTC_KEY_PROFILE_BYTES) {
        return 0;
    }
    for (unsigned k = 0; k < OTC_NUM_KEYS; k++) {
        if (keys[k].channel >= OTC_CHANNELS) {
            return 0;
        }
    }
    for (unsigned k = 0; k < OTC_NUM_KEYS; k++) {
        out[k] = (uint8_t)(keys[k].channel | (keys[k].talk ? OTC_KEY_PROFILE_TALK : 0u) |
                           (keys[k].listen ? OTC_KEY_PROFILE_LISTEN : 0u));
    }
    return OTC_KEY_PROFILE_BYTES;
}

bool otc_key_profile_decode(otc_key_profile_t keys[OTC_NUM_KEYS], const uint8_t *in, size_t len)
{
    const uint8_t known = OTC_KEY_PROFILE_CHANNEL | OTC_KEY_PROFILE_TALK | OTC_KEY_PROFILE_LISTEN;
    if (keys == NULL || in == NULL || len != OTC_KEY_PROFILE_BYTES) {
        return false;
    }
    for (unsigned k = 0; k < OTC_NUM_KEYS; k++) {
        if (in[k] & (uint8_t)~known) {
            return false;
        }
    }
    for (unsigned k = 0; k < OTC_NUM_KEYS; k++) {
        keys[k].channel = in[k] & OTC_KEY_PROFILE_CHANNEL;
        keys[k].talk = (in[k] & OTC_KEY_PROFILE_TALK) != 0u;
        keys[k].listen = (in[k] & OTC_KEY_PROFILE_LISTEN) != 0u;
    }
    return true;
}

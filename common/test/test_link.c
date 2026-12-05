/*
 * The pack link and the base's cell, end to end over a simulated air: joining, audio both
 * ways every frame, control messages, loss, outages, a dead antenna, a full cell, a stranger
 * without the key, and a base restart.
 */
#include <stdio.h>
#include <string.h>

#include "otc/cell.h"
#include "otc/pack_link.h"
#include "otc/pair.h"
#include "otc_test.h"
#include "sim_air.h"

#define MAX_PACKS 13
#define AUDIO_LEN 40u
static const uint8_t KEY[OTC_KEY_BYTES] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
#define NET_ID 0x4f54

/* ---- a pack ---- */

typedef struct {
    otc_pack_link_t link;
    sim_dev_t dev;
    unsigned rng;
    uint8_t audio[AUDIO_LEN];
    uint32_t down_ok, down_bad, down_lost;
    uint32_t ctrl_rx;
    uint8_t ctrl_last;
    bool ctrl_order_ok;
    /* pairing */
    uint8_t pair_priv[32], pair_pub[32];
    bool answered;
    uint16_t answer_net;
    uint8_t answer[OTC_PAIR_ANSWER_LEN];
} pack_t;

static uint8_t up_byte(uint32_t frame, uint8_t pack_id, unsigned i) { return (uint8_t)(frame + pack_id * 7u + i); }
static uint8_t down_byte(uint32_t frame, uint8_t pack_id, unsigned i) { return (uint8_t)(frame * 3u + pack_id + i); }

static void pack_fill_uplink(void *ctx, uint32_t frame, otc_uplink_t *u)
{
    pack_t *p = ctx;
    for (unsigned i = 0; i < AUDIO_LEN; i++) {
        p->audio[i] = up_byte(frame, p->link.pack_id, i);
    }
    u->audio = p->audio;
    u->audio_len = AUDIO_LEN;
    u->key_mask = (uint8_t)(frame & 0xfu);
    u->battery_pct = 77;
}

static void pack_on_downlink(void *ctx, uint32_t frame, const otc_downlink_t *d)
{
    pack_t *p = ctx;
    bool ok = d->audio_len == AUDIO_LEN;
    for (unsigned i = 0; ok && i < AUDIO_LEN; i++) {
        ok = d->audio[i] == down_byte(frame, p->link.pack_id, i);
    }
    if (ok) {
        p->down_ok++;
    } else {
        p->down_bad++;
    }
}

static void pack_on_lost(void *ctx, uint32_t frame)
{
    (void)frame;
    ((pack_t *)ctx)->down_lost++;
}

static void pack_on_ctrl(void *ctx, const otc_ctrl_block_t *b)
{
    pack_t *p = ctx;
    if (b->type == OTC_CTRL_LEVELS && b->len == 1u) {
        p->ctrl_order_ok = p->ctrl_order_ok && b->data[0] == (uint8_t)(p->ctrl_last + 1u);
        p->ctrl_last = b->data[0];
        p->ctrl_rx++;
    }
}

static void pack_on_pair_answer(void *ctx, uint16_t net_id, const uint8_t answer[OTC_PAIR_ANSWER_LEN])
{
    pack_t *p = ctx;
    p->answered = true;
    p->answer_net = net_id;
    memcpy(p->answer, answer, OTC_PAIR_ANSWER_LEN);
}

static uint32_t pack_random(void *ctx)
{
    return otc_test_rand(&((pack_t *)ctx)->rng);
}

static void pack_next(void *obj, uint32_t now, otc_radio_op_t *op) { otc_pack_link_next(&((pack_t *)obj)->link, now, op); }
static void pack_done(void *obj, const otc_radio_result_t *r) { otc_pack_link_done(&((pack_t *)obj)->link, r); }

static void pack_init(pack_t *p, int n, double ppm, const uint8_t key[OTC_KEY_BYTES])
{
    memset(p, 0, sizeof *p);
    otc_pack_link_config_t cfg = otc_pack_link_default_config();
    cfg.net_id = NET_ID;
    memcpy(cfg.key, key, OTC_KEY_BYTES);
    uint8_t uid[OTC_UID_BYTES] = {0x24, 0x6f, 0x28, 0x00, 0x10, (uint8_t)n};
    memcpy(cfg.uid, uid, OTC_UID_BYTES);
    otc_pack_link_hooks_t hooks = {p, pack_fill_uplink, pack_on_downlink, pack_on_lost, pack_on_ctrl, pack_random,
                                   pack_on_pair_answer};
    otc_pack_link_init(&p->link, &cfg, &hooks);
    p->rng = 1000u + (unsigned)n * 77u;
    p->ctrl_order_ok = true;
    p->dev = (sim_dev_t){.obj = p, .next = pack_next, .done = pack_done, .ppm = ppm,
                         .offset = 0x9e3779b9u * (uint32_t)(n + 1), .rssi_dbm = (int16_t)(-60 - n)};
}

/* ---- the base ---- */

typedef struct {
    otc_cell_t cell;
    sim_dev_t dev;
    uint8_t audio[AUDIO_LEN];
    uint32_t up_ok[256], up_bad;
    uint32_t joins, leaves;
    uint32_t ctrl_rx;
    uint8_t ctrl_last;
    bool ctrl_order_ok;
    /* pairing: its key pair, and the code of the last pack it answered */
    uint8_t pair_priv[32], pair_pub[32];
    uint32_t pair_requests;
    uint16_t pair_code;
    bool answer_late; /* hold the answer back, as a slow base would */
    int pending_slot;
    uint8_t pending_uid[OTC_UID_BYTES], pending_pub[32];
} base_t;

static void base_on_uplink(void *ctx, uint32_t frame, uint8_t slot, const otc_uplink_t *u, int16_t rssi)
{
    (void)slot;
    (void)rssi;
    base_t *b = ctx;
    bool ok = u->audio_len == AUDIO_LEN && u->key_mask == (frame & 0xfu) && u->battery_pct == 77u;
    for (unsigned i = 0; ok && i < AUDIO_LEN; i++) {
        ok = u->audio[i] == up_byte(frame, u->pack_id, i);
    }
    if (ok) {
        b->up_ok[u->pack_id]++;
    } else {
        b->up_bad++;
    }
}

static void base_fill_downlink(void *ctx, uint32_t frame, uint8_t slot, otc_downlink_t *d)
{
    base_t *b = ctx;
    uint8_t id = b->cell.slots[slot].pack_id;
    for (unsigned i = 0; i < AUDIO_LEN; i++) {
        b->audio[i] = down_byte(frame, id, i);
    }
    d->audio = b->audio;
    d->audio_len = AUDIO_LEN;
}

static void base_on_join(void *ctx, uint8_t slot, uint8_t id, const uint8_t *uid)
{
    (void)slot, (void)id, (void)uid;
    ((base_t *)ctx)->joins++;
}

static void base_on_leave(void *ctx, uint8_t slot, uint8_t id)
{
    (void)slot, (void)id;
    ((base_t *)ctx)->leaves++;
}

static void base_on_ctrl(void *ctx, uint8_t slot, uint8_t id, const otc_ctrl_block_t *blk)
{
    (void)slot, (void)id;
    base_t *b = ctx;
    if (blk->type == OTC_CTRL_LEVELS && blk->len == 1u) {
        b->ctrl_order_ok = b->ctrl_order_ok && blk->data[0] == (uint8_t)(b->ctrl_last + 1u);
        b->ctrl_last = blk->data[0];
        b->ctrl_rx++;
    }
}

static void base_answer(base_t *b, uint8_t slot, const uint8_t *uid, const uint8_t *pack_pub)
{
    uint8_t shared[32], key[OTC_KEY_BYTES], answer[OTC_PAIR_ANSWER_BYTES];
    otc_x25519(shared, b->pair_priv, pack_pub);
    if (otc_pair_derive(shared, b->pair_pub, pack_pub, key, &b->pair_code)) {
        otc_pair_answer_make(answer, b->pair_pub, key, KEY, NET_ID, uid);
        otc_cell_pair_answer(&b->cell, slot, answer);
    }
}

static void base_on_pair_request(void *ctx, uint8_t slot, uint8_t id, const uint8_t *uid, const uint8_t *pub)
{
    (void)id;
    base_t *b = ctx;
    b->pair_requests++;
    if (b->answer_late) {
        b->pending_slot = slot;
        memcpy(b->pending_uid, uid, OTC_UID_BYTES);
        memcpy(b->pending_pub, pub, 32);
        return;
    }
    base_answer(b, slot, uid, pub);
}

static void base_next(void *obj, uint32_t now, otc_radio_op_t *op)
{
    (void)now;
    otc_cell_next(&((base_t *)obj)->cell, op);
}
static void base_done(void *obj, const otc_radio_result_t *r) { otc_cell_done(&((base_t *)obj)->cell, r); }

static void base_start(base_t *b, sim_air_t *air, uint32_t first_frame)
{
    otc_cell_config_t cfg = otc_cell_default_config();
    cfg.net_id = NET_ID;
    cfg.cell_id = 3;
    memcpy(cfg.key, KEY, OTC_KEY_BYTES);
    otc_cell_hooks_t hooks = {b,           base_on_uplink, NULL, base_fill_downlink, base_on_join, base_on_leave,
                              base_on_ctrl, base_on_pair_request};
    otc_cell_init(&b->cell, &cfg, &hooks, sim_local(&b->dev, air->now_g + 5000.0), first_frame);
    b->dev.has_op = false;
}

static void base_init(base_t *b)
{
    memset(b, 0, sizeof *b);
    b->ctrl_order_ok = true;
    /* Starts 0.3 s before its clock wraps. */
    b->dev = (sim_dev_t){.obj = b, .next = base_next, .done = base_done, .offset = 0xfffb6c20u, .rssi_dbm = -55};
}

/* ---- a world ---- */

static sim_air_t air;
static base_t base;
static pack_t packs[MAX_PACKS];

static void world(int n_packs, const double *ppm)
{
    memset(&air, 0, sizeof air);
    air.rng = 12345;
    air.jitter_us = 2.0;
    base_init(&base);
    sim_add(&air, &base.dev);
    base_start(&base, &air, 0x00fffff0u); /* frame counter about to carry into a new byte */
    for (int i = 0; i < n_packs; i++) {
        pack_init(&packs[i], i, ppm[i], KEY);
        sim_add(&air, &packs[i].dev);
    }
}

static void run_s(double s) { sim_run(&air, air.now_g + s * 1e6); }

static void zero_counts(int n)
{
    memset(base.up_ok, 0, sizeof base.up_ok);
    base.up_bad = 0;
    for (int i = 0; i < n; i++) {
        packs[i].down_ok = packs[i].down_bad = packs[i].down_lost = 0;
    }
}

static int connected(int n)
{
    int c = 0;
    for (int i = 0; i < n; i++) {
        c += packs[i].link.state == OTC_LINK_CONNECTED;
    }
    return c;
}

/* ---- tests ---- */

static void test_two_packs(void)
{
    const double ppm[] = {40, -35};
    world(2, ppm);
    run_s(2.0);
    CHECK_EQ(connected(2), 2);
    CHECK(packs[0].link.pack_id != packs[1].link.pack_id);
    CHECK(packs[0].link.slot != packs[1].link.slot);
    CHECK_EQ(base.joins, 2);
    zero_counts(2);
    air.collisions = 0; /* both may have asked to join in the same frame; none after that */
    run_s(10.0); /* 500 frames */
    for (int i = 0; i < 2; i++) {
        CHECK(base.up_ok[packs[i].link.pack_id] >= 499u);
        CHECK(packs[i].down_ok >= 499u);
        CHECK_EQ(packs[i].down_bad, 0);
        CHECK_EQ(packs[i].link.stats.scans, 0);
        CHECK_EQ(packs[i].link.stats.uplinks_skipped, 0);
        CHECK_EQ(packs[i].link.stats.beacons_missed, 0);
    }
    CHECK_EQ(base.up_bad, 0);
    CHECK_EQ(base.cell.stats.skipped, 0);
    CHECK_EQ(air.collisions, 0);
}

static void test_full_cell(void)
{
    double ppm[MAX_PACKS];
    for (int i = 0; i < MAX_PACKS; i++) {
        ppm[i] = (double)((i * 37) % 101) - 50.0;
    }
    /* As many packs as the default plan has slots, then one more. */
    const int n = otc_cell_default_config().layout.n_slots;
    world(n, ppm);
    /* Everyone switches on at once. */
    double t = 0, first_all = -1;
    for (; t < 10.0; t += 0.1) {
        run_s(0.1);
        if (first_all < 0 && connected(n) == n) {
            first_all = t + 0.1;
        }
    }
    CHECK_EQ(connected(n), n);
    CHECK(first_all > 0 && first_all < 5.0);
    bool slot_taken[OTC_MAX_SLOTS] = {false};
    bool distinct = true;
    for (int i = 0; i < n; i++) {
        distinct = distinct && !slot_taken[packs[i].link.slot];
        slot_taken[packs[i].link.slot] = true;
    }
    CHECK(distinct);
    printf("  %d packs switched on together: all joined after %.1f s (%lu join collisions)\n", n, first_all,
           (unsigned long)air.collisions);
    /* One more finds the cell full: no join slot is opened for it. */
    pack_init(&packs[n], n, 10.0, KEY);
    sim_add(&air, &packs[n].dev);
    zero_counts(n);
    run_s(5.0);
    CHECK_EQ(packs[n].link.state, OTC_LINK_JOIN);
    CHECK_EQ(packs[n].link.stats.joins_sent, 0);
    for (int i = 0; i < n; i++) {
        CHECK(packs[i].down_ok >= 249u);
    }
}

static void test_loss(void)
{
    const double ppm[] = {20, -60};
    world(2, ppm);
    run_s(2.0);
    CHECK_EQ(connected(2), 2);
    packs[0].dev.loss[0] = packs[0].dev.loss[1] = 0.10;
    packs[1].dev.loss[0] = packs[1].dev.loss[1] = 0.25;
    zero_counts(2);
    run_s(30.0); /* 1500 frames */
    for (int i = 0; i < 2; i++) {
        CHECK_EQ(packs[i].link.state, OTC_LINK_CONNECTED);
        CHECK_EQ(packs[i].link.stats.scans, 0);
        CHECK_EQ(packs[i].link.stats.joins_accepted, 1);
        CHECK_EQ(packs[i].down_bad, 0);
    }
    double d0 = packs[0].down_ok / 1500.0, d1 = packs[1].down_ok / 1500.0;
    double u0 = base.up_ok[packs[0].link.pack_id] / 1500.0;
    printf("  downlinks through: %.1f %% at 10 %% loss, %.1f %% at 25 %%; uplinks %.1f %% at 10 %%\n",
           d0 * 100, d1 * 100, u0 * 100);
    CHECK(d0 > 0.86 && d0 < 0.94);
    CHECK(d1 > 0.70 && d1 < 0.80);
    CHECK(u0 > 0.86 && u0 < 0.94);
    CHECK_EQ(base.up_bad, 0);
}

static void test_ctrl(void)
{
    const double ppm[] = {-15};
    world(1, ppm);
    run_s(2.0);
    CHECK_EQ(connected(1), 1);
    packs[0].dev.loss[0] = packs[0].dev.loss[1] = 0.2;
    uint8_t to_pack = 0, to_base = 0;
    for (int f = 0; f < 3000 && (to_pack < 20 || to_base < 20); f++) {
        uint8_t v = (uint8_t)(to_pack + 1u);
        if (to_pack < 20 && otc_cell_send_ctrl(&base.cell, packs[0].link.pack_id, OTC_CTRL_LEVELS, &v, 1)) {
            to_pack++;
        }
        v = (uint8_t)(to_base + 1u);
        if (to_base < 20 && otc_pack_link_send_ctrl(&packs[0].link, OTC_CTRL_LEVELS, &v, 1)) {
            to_base++;
        }
        run_s(0.02);
    }
    run_s(2.0);
    CHECK_EQ(packs[0].ctrl_rx, 20);
    CHECK(packs[0].ctrl_order_ok);
    CHECK_EQ(base.ctrl_rx, 20);
    CHECK(base.ctrl_order_ok);
}

static void test_outages(void)
{
    const double ppm[] = {50, -50};
    world(2, ppm);
    run_s(2.0);
    CHECK_EQ(connected(2), 2);
    uint8_t ids[2] = {packs[0].link.pack_id, packs[1].link.pack_id};

    /* The base goes quiet for 2 s: the packs give up the lock, and come straight back into
     * their slots when it returns (the base held them). */
    base.dev.muted = true;
    run_s(2.0);
    CHECK_EQ(connected(2), 0);
    CHECK_EQ(packs[0].link.state, OTC_LINK_SCAN);
    base.dev.muted = false;
    run_s(2.0);
    CHECK_EQ(connected(2), 2);
    for (int i = 0; i < 2; i++) {
        CHECK_EQ(packs[i].link.stats.scans, 1);
        CHECK_EQ(packs[i].link.stats.joins_accepted, 1); /* resumed, did not join again */
        CHECK_EQ(packs[i].link.pack_id, ids[i]);
    }
    /* Audio flows again after the resume, control numbers and all. */
    zero_counts(2);
    run_s(2.0);
    CHECK(packs[0].down_ok >= 99u && base.up_ok[ids[0]] >= 99u);

    /* 7 s: the base frees both slots; the packs join again and get their old pack IDs. */
    base.dev.muted = true;
    run_s(7.0);
    CHECK_EQ(base.leaves, 2);
    base.dev.muted = false;
    run_s(4.0);
    CHECK_EQ(connected(2), 2);
    for (int i = 0; i < 2; i++) {
        CHECK_EQ(packs[i].link.stats.joins_accepted, 2);
        CHECK_EQ(packs[i].link.pack_id, ids[i]);
    }

    /* One pack goes quiet for 6 s (switched off, out of range): it loses its slot, the other
     * carries on untouched, and it joins again when it comes back. */
    zero_counts(2);
    packs[1].dev.muted = true;
    run_s(6.0);
    CHECK_EQ(base.leaves, 3);
    CHECK(packs[0].down_ok >= 299u);
    packs[1].dev.muted = false;
    run_s(4.0);
    CHECK_EQ(packs[1].link.state, OTC_LINK_CONNECTED);
    CHECK_EQ(packs[1].link.pack_id, ids[1]);
    CHECK_EQ(packs[0].link.stats.joins_accepted, 2);
}

static void test_stranger(void)
{
    static const uint8_t wrong[OTC_KEY_BYTES] = {9};
    const double ppm[] = {0};
    world(1, ppm);
    pack_init(&packs[0], 0, 5.0, wrong);
    run_s(5.0);
    /* It cannot even check the base's beacons, so it never gets as far as asking to join. */
    CHECK_EQ(packs[0].link.state, OTC_LINK_SCAN);
    CHECK_EQ(packs[0].link.stats.joins_sent, 0);
    CHECK(packs[0].link.stats.bad_tags > 0u);
    CHECK_EQ(base.joins, 0);
}

static void test_dead_antenna(void)
{
    const double ppm[] = {30};
    world(1, ppm);
    packs[0].dev.loss[1] = 1.0; /* antenna B is broken: nothing gets through on it */
    run_s(2.0);
    CHECK_EQ(connected(1), 1);
    zero_counts(1);
    run_s(20.0);
    CHECK_EQ(packs[0].link.state, OTC_LINK_CONNECTED);
    CHECK_EQ(otc_pack_link_antenna(&packs[0].link), 0);
    CHECK(packs[0].down_ok >= 990u);
    CHECK_EQ(packs[0].link.stats.scans, 0);
    printf("  antenna B dead: %lu of 1000 downlinks, %lu beacons missed (every other one)\n",
           (unsigned long)packs[0].down_ok, (unsigned long)packs[0].link.stats.beacons_missed);
}

static void test_base_restart(void)
{
    const double ppm[] = {-25, 45};
    world(2, ppm);
    run_s(2.0);
    CHECK_EQ(connected(2), 2);
    /* The base restarts with an empty slot table and another frame counter, at another
     * phase of its clock. The packs see they have no slot and join again. */
    air.now_g += 7300.0;
    base_start(&base, &air, 777);
    run_s(3.0);
    CHECK_EQ(connected(2), 2);
    CHECK(packs[0].link.pack_id != packs[1].link.pack_id);
    CHECK_EQ(base.joins, 4);
    zero_counts(2);
    run_s(2.0);
    CHECK(packs[0].down_ok >= 99u && packs[1].down_ok >= 99u);
}

static void test_replayed_frames(void)
{
    const double ppm[] = {20};
    world(1, ppm);
    run_s(2.0);
    CHECK_EQ(connected(1), 1);
    uint32_t joins = packs[0].link.stats.joins_accepted;
    /* The base's counter goes back 40 frames with the slot table kept, as a recorded beacon
     * would make it look. The pack must not carry on at frames it has sealed already: it
     * notices, drops its session and joins again with a fresh key. */
    base.cell.frame -= 40u;
    run_s(3.0);
    CHECK_EQ(packs[0].link.state, OTC_LINK_CONNECTED);
    CHECK(packs[0].link.stats.stale_beacons > 0u);
    CHECK(packs[0].link.stats.joins_accepted > joins);
    zero_counts(1);
    run_s(2.0);
    CHECK(packs[0].down_ok >= 99u);
}

/* What the pack's application does with the answer: the code, and the network key. */
static bool pack_finish_pairing(pack_t *p, uint16_t *code, uint8_t net_key[OTC_KEY_BYTES])
{
    uint8_t shared[32], key[OTC_KEY_BYTES];
    otc_x25519(shared, p->pair_priv, p->answer);
    return otc_pair_derive(shared, p->answer, p->pair_pub, key, code) &&
           otc_pair_answer_open(p->answer, key, p->answer_net, p->link.cfg.uid, net_key);
}

static void pair_keys(uint8_t priv[32], uint8_t pub[32], uint8_t seed)
{
    for (int i = 0; i < 32; i++) {
        priv[i] = (uint8_t)(seed + i * 29);
    }
    otc_x25519_public(pub, priv);
}

/* A new pack with no key pairs over the air, then joins as an ordinary member. */
static void test_pairing(void)
{
    static const uint8_t none[OTC_KEY_BYTES] = {0};
    const double ppm[] = {15, -20};
    world(1, ppm); /* pack 0 is already a member, talking throughout */
    run_s(2.0);
    CHECK_EQ(connected(1), 1);
    pair_keys(base.pair_priv, base.pair_pub, 3);
    pack_t *p = &packs[1];
    pack_init(p, 1, ppm[1], none);
    sim_add(&air, &p->dev);
    pair_keys(p->pair_priv, p->pair_pub, 101);

    /* Not in pairing mode: the new pack finds nothing to pair with. */
    otc_pack_link_pair_start(&p->link, p->pair_pub);
    run_s(2.0);
    CHECK_EQ(p->link.state, OTC_LINK_SCAN);
    CHECK_EQ(p->link.stats.pair_hellos, 0);

    otc_cell_pair_open(&base.cell, 50 * 60, "Stage L");
    run_s(3.0);
    CHECK(p->answered);
    CHECK_EQ(p->answer_net, NET_ID);
    CHECK(strcmp(p->link.pair_name, "Stage L") == 0);
    CHECK_EQ(base.pair_requests, 1);
    uint16_t code = 0;
    uint8_t net[OTC_KEY_BYTES];
    CHECK(pack_finish_pairing(p, &code, net));
    CHECK_EQ(code, base.pair_code);
    CHECK(memcmp(net, KEY, OTC_KEY_BYTES) == 0);
    CHECK_EQ(base.joins, 1); /* a pairing is not a join */
    printf("  paired: code %04u, after %lu hellos\n", code, (unsigned long)p->link.stats.pair_hellos);

    /* The member's audio went on undisturbed. */
    zero_counts(1);
    run_s(1.0);
    CHECK(packs[0].down_ok >= 49u && base.up_ok[packs[0].link.pack_id] >= 49u);

    /* The application keeps the key and starts the link normally: it joins. */
    memcpy(p->link.cfg.key, net, OTC_KEY_BYTES);
    p->link.cfg.net_id = p->answer_net;
    otc_pack_link_pair_stop(&p->link);
    run_s(3.0);
    CHECK_EQ(p->link.state, OTC_LINK_CONNECTED);
    CHECK_EQ(base.joins, 2);
    zero_counts(2);
    run_s(1.0);
    CHECK(p->down_ok >= 49u);
}

/* The window closes by itself; a slow base answers late; a stranger's tag check. */
static void test_pairing_edges(void)
{
    static const uint8_t none[OTC_KEY_BYTES] = {0};
    const double ppm[] = {0};
    world(0, ppm);
    pair_keys(base.pair_priv, base.pair_pub, 9);
    otc_cell_pair_open(&base.cell, 50, ""); /* one second */
    run_s(1.5);
    CHECK(!otc_cell_pair_is_open(&base.cell));
    pack_t *p = &packs[0];
    pack_init(p, 0, 10, none);
    sim_add(&air, &p->dev);
    pair_keys(p->pair_priv, p->pair_pub, 77);
    otc_pack_link_pair_start(&p->link, p->pair_pub);
    run_s(2.0);
    CHECK(!p->answered);
    CHECK_EQ(p->link.stats.pair_hellos, 0);

    /* Open again, with the base taking a while over its sums: empty answers until then. */
    base.answer_late = true;
    base.pending_slot = -1;
    otc_cell_pair_open(&base.cell, 50 * 30, NULL);
    run_s(2.0);
    CHECK_EQ(base.pair_requests, 1);
    CHECK(!p->answered);
    CHECK(base.pending_slot >= 0);
    base_answer(&base, (uint8_t)base.pending_slot, base.pending_uid, base.pending_pub);
    run_s(0.5);
    CHECK(p->answered);
    uint16_t code;
    uint8_t net[OTC_KEY_BYTES];
    CHECK(pack_finish_pairing(p, &code, net) && code == base.pair_code);

    /* Someone in the middle answering with their own key: the codes differ. */
    uint8_t evil_priv[32], evil_pub[32], shared[32], key[16];
    uint16_t evil_code;
    pair_keys(evil_priv, evil_pub, 200);
    otc_x25519(shared, evil_priv, p->pair_pub);
    CHECK(otc_pair_derive(shared, evil_pub, p->pair_pub, key, &evil_code));
    otc_pair_answer_make(p->answer, evil_pub, key, none, NET_ID, p->link.cfg.uid);
    CHECK(pack_finish_pairing(p, &code, net));
    CHECK(code != base.pair_code); /* what the person comparing the screens catches */

    /* The pairing slot is freed once the pack goes quiet. */
    otc_pack_link_pair_stop(&p->link);
    run_s(6.0);
    CHECK(otc_cell_slot_of(&base.cell, p->link.pack_id) < 0 || !base.cell.slots[0].pairing);
}

int main(void)
{
    test_two_packs();
    test_full_cell();
    test_loss();
    test_ctrl();
    test_outages();
    test_stranger();
    test_dead_antenna();
    test_base_restart();
    test_replayed_frames();
    test_pairing();
    test_pairing_edges();
    return TEST_RESULT();
}

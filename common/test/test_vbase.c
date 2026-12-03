/*
 * The virtual base (vbase.h) against the real pack link, driven the way the beltpack's radio
 * task drives it, with simulated time: the pack joins, sends and hears every frame, and the
 * base's clock drifts and both clocks wrap.
 */
#include <stdio.h>
#include <string.h>

#include "otc/cell.h"
#include "otc/pack_link.h"
#include "otc/vbase.h"
#include "otc_test.h"

static const uint8_t KEY[OTC_KEY_BYTES] = {9, 8, 7, 6, 5, 4, 3, 2, 1, 0, 1, 2, 3, 4, 5, 6};
#define NET_ID 0x0001

static struct {
    otc_pack_link_t link;
    otc_cell_t cell;
    otc_vbase_t vb;
    uint32_t now;
    unsigned rng;
    uint32_t late_every; /* every n-th transmission is this late, to test the skip */
    uint32_t late_us;
    uint32_t tx_count;
    /* what came through */
    uint32_t down_audio_ok, down_frames, up_heard, joined;
    uint8_t echo[12];
    uint16_t echo_seq;
} t;

static uint8_t audio_byte(uint32_t frame, unsigned i) { return (uint8_t)(frame * 5u + i); }

static void fill_uplink(void *ctx, uint32_t frame, otc_uplink_t *u)
{
    (void)ctx;
    static uint8_t a[12];
    for (unsigned i = 0; i < sizeof a; i++) {
        a[i] = audio_byte(frame, i);
    }
    u->audio = a;
    u->audio_len = sizeof a;
    u->key_mask = 1;
}

static void on_downlink(void *ctx, uint32_t frame, const otc_downlink_t *d)
{
    (void)ctx;
    t.down_frames++;
    bool ok = d->audio_len == 12u;
    for (unsigned i = 0; ok && i < 12u; i++) {
        ok = d->audio[i] == audio_byte(frame, i);
    }
    t.down_audio_ok += ok;
}

static void on_lost(void *ctx, uint32_t frame)
{
    (void)ctx;
    (void)frame;
}

static void on_ctrl(void *ctx, const otc_ctrl_block_t *b)
{
    (void)ctx;
    (void)b;
}

static uint32_t rnd(void *ctx)
{
    (void)ctx;
    return otc_test_rand(&t.rng);
}

/* The base echoes each uplink's audio in the same frame's downlink, as the beltpack's test mix. */
static void b_uplink(void *ctx, uint32_t frame, uint8_t slot, const otc_uplink_t *u, int16_t rssi)
{
    (void)ctx;
    (void)slot;
    (void)rssi;
    t.up_heard++;
    t.echo_seq = (uint16_t)frame;
    memcpy(t.echo, u->audio, u->audio_len < 12u ? u->audio_len : 12u);
}

static void b_fill(void *ctx, uint32_t frame, uint8_t slot, otc_downlink_t *d)
{
    (void)ctx;
    (void)slot;
    if (t.echo_seq == (uint16_t)frame) {
        d->audio = t.echo;
        d->audio_len = 12;
    }
}

static void b_join(void *ctx, uint8_t slot, uint8_t pack_id, const uint8_t uid[OTC_UID_BYTES])
{
    (void)ctx;
    (void)slot;
    (void)pack_id;
    (void)uid;
    t.joined++;
}

static void setup(uint32_t pack_start, uint32_t base_start, int32_t ppm, uint32_t loss)
{
    memset(&t, 0, sizeof t);
    t.rng = 99;
    t.now = pack_start;
    otc_pack_link_config_t pc = otc_pack_link_default_config();
    pc.net_id = NET_ID;
    memcpy(pc.key, KEY, sizeof KEY);
    memcpy(pc.uid, "\x02\x00\x00\x00\x00\x07", OTC_UID_BYTES);
    const otc_pack_link_hooks_t ph = {.fill_uplink = fill_uplink,
                                      .on_downlink = on_downlink,
                                      .on_downlink_lost = on_lost,
                                      .on_ctrl = on_ctrl,
                                      .random = rnd};
    otc_pack_link_init(&t.link, &pc, &ph);
    otc_vbase_init(&t.vb, &t.cell, pack_start, base_start, ppm, loss, 1234);
    otc_cell_config_t cc = otc_cell_default_config();
    cc.net_id = NET_ID;
    cc.cell_id = 1;
    memcpy(cc.key, KEY, sizeof KEY);
    const otc_cell_hooks_t ch = {.on_uplink = b_uplink, .fill_downlink = b_fill, .on_join = b_join};
    otc_cell_init(&t.cell, &cc, &ch, otc_vbase_base_time(&t.vb, pack_start) + 20000, 0xfffff0);
}

/* As the beltpack's run_op: wait for the moment, do it, wait for the end. */
static void run(uint32_t seconds)
{
    uint32_t end = t.now + seconds * 1000000u;
    while ((int32_t)(t.now - end) < 0) {
        otc_radio_op_t op;
        otc_radio_result_t res = {.kind = OTC_RES_DONE};
        otc_pack_link_next(&t.link, t.now, &op);
        if ((int32_t)(op.at_us - t.now) > 0) {
            t.now = op.at_us;
        }
        if (op.kind == OTC_OP_TX) {
            uint32_t late = t.late_every && ++t.tx_count % t.late_every == 0 ? t.late_us : 0;
            if (late > 30u) {
                res.kind = OTC_RES_SKIPPED;
            } else {
                otc_vbase_sent(&t.vb, &op, t.now + late);
                t.now += late + otc_vbase_airtime_us(op.len);
            }
        } else {
            otc_vbase_opened(&t.vb, t.now);
            if (otc_vbase_hear(&t.vb, &op, &res)) {
                t.now = res.sync_us - OTC_VBASE_SYNC_US + otc_vbase_airtime_us(res.len);
            } else {
                t.now = op.until_us;
            }
        }
        otc_pack_link_done(&t.link, &res);
    }
}

static void test_clean(int32_t ppm, uint32_t pack_start, uint32_t base_start)
{
    setup(pack_start, base_start, ppm, 0);
    run(2);
    CHECK_EQ(t.link.state, OTC_LINK_CONNECTED);
    CHECK_EQ(t.joined, 1);
    uint32_t before = t.down_audio_ok, down_before = t.down_frames, frames_before = t.link.stats.uplinks;
    run(60);
    uint32_t frames = t.link.stats.uplinks - frames_before;
    uint32_t echoed = t.down_audio_ok - before;
    CHECK(frames >= 2995u && frames <= 3005u); /* 60 s of 20 ms frames, on the base's clock */
    CHECK_EQ(echoed, t.down_frames - down_before); /* every downlink heard carried the echo */
    /* and one came for every uplink: a run can stop between an uplink and its downlink */
    CHECK(echoed + 1u >= frames && echoed <= frames + 1u);
    CHECK_EQ(t.link.stats.beacons_missed, 0);
    CHECK_EQ(t.link.stats.scans, 0);
    printf("  %+d ppm: %u frames, every downlink echoed the pack's own audio\n", (int)ppm, (unsigned)frames);
}

static void test_loss(void)
{
    setup(1000, 5000000, 25, 10);
    run(60);
    CHECK_EQ(t.link.state, OTC_LINK_CONNECTED);
    double through = (double)t.down_audio_ok / (double)t.link.stats.uplinks;
    /* An echo needs the uplink and the downlink: 0.9 x 0.9 */
    CHECK(through > 0.76 && through < 0.86);
    printf("  10 %% loss each way: %.1f %% of frames echoed back\n", through * 100.0);
}

static void test_late(void)
{
    setup(1000, 5000000, -40, 0);
    t.late_every = 50;
    t.late_us = 200;
    run(30);
    CHECK_EQ(t.link.state, OTC_LINK_CONNECTED);
    CHECK(t.link.stats.uplinks_skipped > 20u);
    CHECK_EQ(t.link.stats.scans, 0);
    printf("  a transmission in 50 too late: %u skipped, link kept\n", (unsigned)t.link.stats.uplinks_skipped);
}

int main(void)
{
    test_clean(25, 1000, 5000000);
    test_clean(-100, 1000, 5000000);
    test_clean(100, 0xfffe0000u, 0xfff00000u); /* both clocks wrap in the run */
    test_loss();
    test_late();
    return TEST_RESULT();
}

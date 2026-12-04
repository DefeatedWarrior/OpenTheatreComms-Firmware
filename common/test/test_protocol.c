#include <string.h>

#include "otc/frame.h"
#include "otc/mac.h"
#include "otc/protocol.h"
#include "otc_test.h"

static const uint8_t KEY[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

static otc_uplink_t sample_uplink(const uint8_t *ctrl, const uint8_t *audio)
{
    otc_uplink_t u = {
        .pack_id = 3,
        .seq = 0x1234,
        .key_mask = 0x5,
        .call_mask = 0x2,
        .reply = true,
        .battery_pct = 87,
        .charging = true,
        .loss = 1,
        .rssi_step = 9,
        .ctrl_seq = 2,
        .ctrl_ack = 7,
        .has_ctrl = true,
        .ctrl = {.type = OTC_CTRL_LEVELS, .len = 2, .data = ctrl},
        .audio = audio,
        .audio_len = 3,
    };
    return u;
}

static void test_uplink(void)
{
    const uint8_t ctrl[] = {0xAA, 0xBB};
    const uint8_t audio[] = {1, 2, 3};
    otc_uplink_t u = sample_uplink(ctrl, audio);
    uint8_t buf[OTC_PKT_PLAIN_MAX];

    /* The exact bytes on the air. The Go server's tests use the same vector. */
    static const uint8_t golden[] = {0x4A, 0x03, 0x34, 0x12, 0x25, 0xD7, 0x19, 0x27,
                                     0x03, 0x11, 0xAA, 0xBB, 0x01, 0x02, 0x03};
    size_t n = otc_uplink_encode(buf, sizeof buf, &u);
    CHECK_EQ(n, sizeof golden);
    CHECK(memcmp(buf, golden, sizeof golden) == 0);
    CHECK_EQ(otc_pkt_type(buf, n), OTC_PKT_UPLINK);

    otc_uplink_t d;
    CHECK(otc_uplink_decode(&d, buf, n));
    CHECK_EQ(d.pack_id, 3);
    CHECK_EQ(d.seq, 0x1234);
    CHECK_EQ(d.key_mask, 0x5);
    CHECK_EQ(d.call_mask, 0x2);
    CHECK(d.reply);
    CHECK_EQ(d.battery_pct, 87);
    CHECK(d.charging);
    CHECK_EQ(d.loss, 1);
    CHECK_EQ(d.rssi_step, 9);
    CHECK_EQ(d.ctrl_seq, 2);
    CHECK_EQ(d.ctrl_ack, 7);
    CHECK(d.has_ctrl);
    CHECK_EQ(d.ctrl.type, OTC_CTRL_LEVELS);
    CHECK_EQ(d.ctrl.len, 2);
    CHECK(d.ctrl.data != NULL && memcmp(d.ctrl.data, ctrl, 2) == 0);
    CHECK_EQ(d.audio_len, 3);
    CHECK(d.audio != NULL && memcmp(d.audio, audio, 3) == 0);

    /* Not talking: header only. */
    u.has_ctrl = false;
    u.audio_len = 0;
    u.audio = NULL;
    n = otc_uplink_encode(buf, sizeof buf, &u);
    CHECK_EQ(n, OTC_HDR_BYTES);
    CHECK(otc_uplink_decode(&d, buf, n));
    CHECK_EQ(d.audio_len, 0);
    CHECK(d.audio == NULL);
    CHECK(!d.has_ctrl);
    CHECK_EQ(d.key_mask, 0x5);

    /* Largest packets: full audio alone, and a full control block with the audio that fits. */
    uint8_t big_ctrl[OTC_CTRL_PAYLOAD_MAX];
    uint8_t big_audio[OTC_AUDIO_MAX_BYTES];
    memset(big_ctrl, 0x5A, sizeof big_ctrl);
    memset(big_audio, 0xA5, sizeof big_audio);
    u = sample_uplink(big_ctrl, big_audio);
    u.has_ctrl = false;
    u.audio_len = OTC_AUDIO_MAX_BYTES;
    n = otc_uplink_encode(buf, sizeof buf, &u);
    CHECK_EQ(n, OTC_PKT_PLAIN_MAX);
    CHECK(otc_uplink_decode(&d, buf, n));
    CHECK_EQ(d.audio_len, OTC_AUDIO_MAX_BYTES);
    CHECK_EQ(otc_uplink_encode(buf, OTC_PKT_PLAIN_MAX - 1, &u), 0);
    u.has_ctrl = true;
    u.ctrl.len = OTC_CTRL_PAYLOAD_MAX;
    u.audio_len = OTC_PKT_PLAIN_MAX - OTC_HDR_BYTES - OTC_CTRL_MAX_BYTES;
    n = otc_uplink_encode(buf, sizeof buf, &u);
    CHECK_EQ(n, OTC_PKT_PLAIN_MAX);
    CHECK(otc_uplink_decode(&d, buf, n));
    CHECK_EQ(d.ctrl.len, OTC_CTRL_PAYLOAD_MAX);
    CHECK_EQ(d.audio_len, OTC_PKT_PLAIN_MAX - OTC_HDR_BYTES - OTC_CTRL_MAX_BYTES);
    u.audio_len++;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
}

static void test_uplink_rejects(void)
{
    const uint8_t ctrl[] = {0xAA, 0xBB};
    const uint8_t audio[OTC_AUDIO_MAX_BYTES + 1] = {0};
    uint8_t buf[OTC_PKT_PLAIN_MAX + 8];
    otc_uplink_t u;
    otc_uplink_t d;

    u = sample_uplink(ctrl, audio);
    u.pack_id = 0;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
    u = sample_uplink(ctrl, audio);
    u.pack_id = 255;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
    u = sample_uplink(ctrl, audio);
    u.key_mask = 0x10;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
    u = sample_uplink(ctrl, audio);
    u.battery_pct = 101;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
    u = sample_uplink(ctrl, audio);
    u.ctrl_seq = 16;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
    u = sample_uplink(ctrl, audio);
    u.audio_len = OTC_AUDIO_MAX_BYTES + 1;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
    u = sample_uplink(ctrl, audio);
    u.ctrl.len = OTC_CTRL_PAYLOAD_MAX + 1;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);
    u = sample_uplink(ctrl, audio);
    u.audio = NULL;
    CHECK_EQ(otc_uplink_encode(buf, sizeof buf, &u), 0);

    u = sample_uplink(ctrl, audio);
    size_t n = otc_uplink_encode(buf, sizeof buf, &u);
    CHECK(n > 0);
    CHECK(!otc_uplink_decode(&d, buf, OTC_HDR_BYTES - 1)); /* too short */
    CHECK(!otc_uplink_decode(&d, buf, OTC_HDR_BYTES));     /* control flag set, block missing */
    CHECK(!otc_uplink_decode(&d, buf, OTC_HDR_BYTES + 2)); /* control block cut short */
    CHECK(!otc_downlink_decode(&(otc_downlink_t){0}, buf, n)); /* wrong type */

    uint8_t bad[OTC_PKT_PLAIN_MAX];
    memcpy(bad, buf, n);
    bad[0] |= 0x4; /* says "no audio" but audio follows */
    CHECK(!otc_uplink_decode(&d, bad, n));
    memcpy(bad, buf, n);
    bad[8] = 0; /* control length 0 */
    CHECK(!otc_uplink_decode(&d, bad, n));
    memcpy(bad, buf, n);
    bad[8] = 200; /* control length past the end */
    CHECK(!otc_uplink_decode(&d, bad, n));
    memcpy(bad, buf, n);
    bad[1] = 0; /* no pack ID */
    CHECK(!otc_uplink_decode(&d, bad, n));

    /* A battery reading over 100 from a faulty pack is clamped, not dropped. */
    memcpy(bad, buf, n);
    bad[5] = 0x80 | 127;
    CHECK(otc_uplink_decode(&d, bad, n));
    CHECK_EQ(d.battery_pct, 100);
    CHECK(d.charging);
}

static void test_downlink(void)
{
    otc_downlink_t dl = {
        .pack_id = 3,
        .seq = 0x1234,
        .call = true,
        .caller_id = 7,
        .call_keys = 0x4,
        .activity = 0x9,
        .loss = 0,
        .rssi_step = 12,
        .ctrl_seq = 0,
        .ctrl_ack = 2,
    };
    uint8_t buf[OTC_PKT_PLAIN_MAX];
    static const uint8_t golden[] = {0x56, 0x03, 0x34, 0x12, 0x07, 0x49, 0x0C, 0x02};
    size_t n = otc_downlink_encode(buf, sizeof buf, &dl);
    CHECK_EQ(n, sizeof golden);
    CHECK(memcmp(buf, golden, sizeof golden) == 0);
    CHECK_EQ(otc_pkt_type(buf, n), OTC_PKT_DOWNLINK);

    otc_downlink_t d;
    CHECK(otc_downlink_decode(&d, buf, n));
    CHECK_EQ(d.pack_id, 3);
    CHECK_EQ(d.seq, 0x1234);
    CHECK(d.call);
    CHECK_EQ(d.caller_id, 7);
    CHECK_EQ(d.call_keys, 0x4);
    CHECK_EQ(d.activity, 0x9);
    CHECK_EQ(d.rssi_step, 12);
    CHECK_EQ(d.ctrl_ack, 2);
    CHECK_EQ(d.audio_len, 0);

    /* A control block and as much audio as fits beside it. */
    const uint8_t ctrl[] = {1, 2, 3, 4, 5};
    const uint8_t audio[OTC_PKT_PLAIN_MAX - OTC_HDR_BYTES - 2 - sizeof ctrl] = {9, 8, 7};
    dl.audio = audio;
    dl.audio_len = sizeof audio;
    dl.has_ctrl = true;
    dl.ctrl = (otc_ctrl_block_t){.type = OTC_CTRL_KEY_PROFILE, .len = sizeof ctrl, .data = ctrl};
    dl.ctrl_seq = 15;
    n = otc_downlink_encode(buf, sizeof buf, &dl);
    CHECK_EQ(n, OTC_HDR_BYTES + 2 + sizeof ctrl + sizeof audio);
    CHECK(otc_downlink_decode(&d, buf, n));
    CHECK_EQ(d.ctrl_seq, 15);
    CHECK_EQ(d.ctrl.type, OTC_CTRL_KEY_PROFILE);
    CHECK_EQ(d.ctrl.len, sizeof ctrl);
    CHECK(memcmp(d.ctrl.data, ctrl, sizeof ctrl) == 0);
    CHECK_EQ(d.audio_len, sizeof audio);
    CHECK(memcmp(d.audio, audio, sizeof audio) == 0);
    /* One byte more is over the packet cap, even with room in the buffer: the link then
     * sends the control block without the audio. */
    uint8_t roomy[OTC_PKT_PLAIN_MAX + 8];
    const uint8_t more[sizeof audio + 1] = {0};
    dl.audio = more;
    dl.audio_len = sizeof more;
    CHECK_EQ(otc_downlink_encode(roomy, sizeof roomy, &dl), 0);
    dl.audio = audio;
    dl.audio_len = sizeof audio;

    dl.call_keys = 0x10;
    CHECK_EQ(otc_downlink_encode(buf, sizeof buf, &dl), 0);
    dl.call_keys = 0;
    dl.caller_id = 255;
    CHECK_EQ(otc_downlink_encode(buf, sizeof buf, &dl), 0);
}

static otc_beacon_t sample_beacon(void)
{
    otc_beacon_t b = {
        .join_open = true,
        .no_server = true,
        .version = OTC_PROTO_VERSION,
        .net_id = 0xBEEF,
        .cell_id = 2,
        .frame = 0x01020304,
        .layout = {.beacon_us = 500, .join_us = 900, .up_us = 900, .gap_us = 1500, .down_us = 900,
                   .n_slots = 3},
        .slot_pack = {1, 0, 5},
    };
    return b;
}

static void test_beacon(void)
{
    otc_beacon_t b = sample_beacon();
    uint8_t buf[OTC_BEACON_MAX_BYTES + 4];
    static const uint8_t golden[] = {0x1A, 0x00, 0xEF, 0xBE, 0x02, 0x04, 0x03, 0x02, 0x01,
                                     0x03, 0x19, 0x2D, 0x2D, 0x4B, 0x2D, 0x01, 0x00, 0x05};
    size_t n = otc_beacon_encode(buf, sizeof buf, &b);
    CHECK_EQ(n, sizeof golden);
    CHECK(memcmp(buf, golden, sizeof golden) == 0);
    CHECK_EQ(otc_pkt_type(buf, n), OTC_PKT_BEACON);

    otc_beacon_t d;
    CHECK(otc_beacon_decode(&d, buf, n));
    CHECK(d.join_open);
    CHECK(!d.server);
    CHECK(d.no_server);
    CHECK_EQ(d.version, OTC_PROTO_VERSION);
    CHECK_EQ(d.net_id, 0xBEEF);
    CHECK_EQ(d.cell_id, 2);
    CHECK_EQ(d.frame, 0x01020304);
    CHECK_EQ(d.layout.n_slots, 3);
    CHECK_EQ(d.layout.beacon_us, 500);
    CHECK_EQ(d.layout.join_us, 900);
    CHECK_EQ(d.layout.up_us, 900);
    CHECK_EQ(d.layout.gap_us, 1500);
    CHECK_EQ(d.layout.down_us, 900);
    CHECK_EQ(d.slot_pack[0], 1);
    CHECK_EQ(d.slot_pack[1], 0);
    CHECK_EQ(d.slot_pack[2], 5);
    CHECK(!d.has_ctrl);

    CHECK(!otc_beacon_decode(&d, buf, n - 1)); /* slot map cut short */
    buf[n] = 0;
    CHECK(!otc_beacon_decode(&d, buf, n + 1)); /* stray byte after the end */

    /* With a join answer on board, and every slot in use. */
    otc_join_ack_t ack = {.uid = {1, 2, 3, 4, 5, 6}, .pack_id = 9, .slot = 11};
    uint8_t ack_bytes[OTC_JOIN_ACK_BYTES];
    CHECK_EQ(otc_join_ack_encode(ack_bytes, sizeof ack_bytes, &ack, KEY, 0xCAFEF00D),
             OTC_JOIN_ACK_BYTES);
    b.layout.n_slots = OTC_MAX_SLOTS;
    b.layout.up_us = 700;
    b.layout.down_us = 700;
    for (unsigned i = 0; i < OTC_MAX_SLOTS; i++) {
        b.slot_pack[i] = (uint8_t)(i + 1);
    }
    b.has_ctrl = true;
    b.ctrl = (otc_ctrl_block_t){.type = OTC_CTRL_JOIN_ACK, .len = OTC_JOIN_ACK_BYTES, .data = ack_bytes};
    n = otc_beacon_encode(buf, sizeof buf, &b);
    CHECK_EQ(n, OTC_BEACON_FIXED_BYTES + OTC_MAX_SLOTS + 2 + OTC_JOIN_ACK_BYTES);
    CHECK(n <= OTC_BEACON_MAX_BYTES);
    CHECK(otc_beacon_decode(&d, buf, n));
    CHECK(d.has_ctrl);
    CHECK_EQ(d.ctrl.type, OTC_CTRL_JOIN_ACK);
    CHECK_EQ(d.slot_pack[11], 12);
    otc_join_ack_t got;
    CHECK(otc_join_ack_decode(&got, d.ctrl.data, d.ctrl.len));
    CHECK_EQ(got.pack_id, 9);
    CHECK_EQ(got.slot, 11);
    CHECK(memcmp(got.uid, ack.uid, OTC_UID_BYTES) == 0);
    CHECK(otc_join_ack_verify(d.ctrl.data, d.ctrl.len, KEY, 0xCAFEF00D));
    CHECK(!otc_join_ack_verify(d.ctrl.data, d.ctrl.len, KEY, 0xCAFEF00E)); /* another request's answer */

    /* Things a base must never send, and a pack must never act on. */
    b = sample_beacon();
    b.server = true; /* both "server mixing" and "server gone" */
    CHECK_EQ(otc_beacon_encode(buf, sizeof buf, &b), 0);
    b = sample_beacon();
    b.layout.up_us = 910; /* not a multiple of 20 us */
    CHECK_EQ(otc_beacon_encode(buf, sizeof buf, &b), 0);
    b = sample_beacon();
    b.layout.n_slots = 12; /* 12 x 1800 us does not fit in 20 ms */
    CHECK_EQ(otc_beacon_encode(buf, sizeof buf, &b), 0);
    b = sample_beacon();
    b.slot_pack[1] = 255;
    CHECK_EQ(otc_beacon_encode(buf, sizeof buf, &b), 0);

    b = sample_beacon();
    n = otc_beacon_encode(buf, sizeof buf, &b);
    buf[9] = 12; /* corrupt slot count: layout no longer fits */
    CHECK(!otc_beacon_decode(&d, buf, n));
    n = otc_beacon_encode(buf, sizeof buf, &b);
    buf[12] = 0; /* zero-length uplink slot */
    CHECK(!otc_beacon_decode(&d, buf, n));
}

static void test_join(void)
{
    otc_join_req_t r = {.version = OTC_PROTO_VERSION,
                        .net_id = 0xBEEF,
                        .uid = {0x24, 0x6F, 0x28, 0x01, 0x02, 0x03},
                        .nonce = 0x11223344};
    uint8_t buf[OTC_JOIN_REQ_BYTES];
    const uint32_t frame = 123456;
    CHECK_EQ(otc_join_req_encode(buf, sizeof buf, &r, KEY, frame), OTC_JOIN_REQ_BYTES);
    CHECK_EQ(otc_join_req_encode(buf, sizeof buf - 1, &r, KEY, frame), 0);
    CHECK_EQ(otc_pkt_type(buf, sizeof buf), OTC_PKT_JOIN_REQ);

    otc_join_req_t d;
    CHECK(otc_join_req_decode(&d, buf, sizeof buf));
    CHECK_EQ(d.version, OTC_PROTO_VERSION);
    CHECK_EQ(d.net_id, 0xBEEF);
    CHECK(memcmp(d.uid, r.uid, OTC_UID_BYTES) == 0);
    CHECK_EQ(d.nonce, 0x11223344);
    CHECK(!otc_join_req_decode(&d, buf, sizeof buf - 1));

    CHECK(otc_join_req_verify(buf, sizeof buf, KEY, frame));
    CHECK(!otc_join_req_verify(buf, sizeof buf, KEY, frame + 1)); /* replayed in a later frame */
    uint8_t other_key[16];
    memcpy(other_key, KEY, sizeof other_key);
    other_key[15] ^= 1;
    CHECK(!otc_join_req_verify(buf, sizeof buf, other_key, frame)); /* a stranger */
    for (size_t i = 0; i < sizeof buf; i++) {
        uint8_t t[OTC_JOIN_REQ_BYTES];
        memcpy(t, buf, sizeof t);
        t[i] ^= 0x01;
        CHECK(!otc_join_req_verify(t, sizeof t, KEY, frame)); /* any changed byte */
    }

    otc_join_ack_t a = {.uid = {1, 2, 3, 4, 5, 6}, .pack_id = 0, .slot = 0};
    uint8_t abuf[OTC_JOIN_ACK_BYTES];
    CHECK_EQ(otc_join_ack_encode(abuf, sizeof abuf, &a, KEY, 1), 0); /* no pack ID */
    a.pack_id = 1;
    a.slot = OTC_MAX_SLOTS;
    CHECK_EQ(otc_join_ack_encode(abuf, sizeof abuf, &a, KEY, 1), 0); /* no such slot */
}

static void test_siphash(void)
{
    /* Test vectors from the SipHash reference implementation: key 00..0f, message 00, 01, ... */
    uint8_t msg[15];
    for (unsigned i = 0; i < sizeof msg; i++) {
        msg[i] = (uint8_t)i;
    }
    CHECK(otc_siphash24(KEY, msg, 0) == 0x726fdb47dd0e0e31ull);
    CHECK(otc_siphash24(KEY, msg, 1) == 0x74f839c593dc67fdull);
    CHECK(otc_siphash24(KEY, msg, 8) == 0x93f5f5799a932462ull);
    CHECK(otc_siphash24(KEY, msg, 15) == 0xa129ca6149be45e5ull);
    CHECK_EQ(otc_mac32(KEY, msg, 15), 0x49be45e5u);
}

static void test_rssi(void)
{
    CHECK_EQ(otc_rssi_to_step(-130), 0);
    CHECK_EQ(otc_rssi_to_step(-110), 0);
    CHECK_EQ(otc_rssi_to_step(-106), 0);
    CHECK_EQ(otc_rssi_to_step(-105), 1);
    CHECK_EQ(otc_rssi_to_step(-60), 10);
    CHECK_EQ(otc_rssi_to_step(-35), 15);
    CHECK_EQ(otc_rssi_to_step(0), 15);
    CHECK_EQ(otc_step_to_rssi(0), -110);
    CHECK_EQ(otc_step_to_rssi(10), -60);
    CHECK_EQ(otc_step_to_rssi(15), -35);
    CHECK_EQ(otc_step_to_rssi(99), -35);
}

/* Noise in, no crash out: every decoder must cope with any bytes of any length. The build
 * runs this under the address and undefined-behaviour sanitizers. */
static void test_garbage(void)
{
    unsigned rng = 12345;
    uint8_t buf[160];
    int accepted = 0;
    for (int i = 0; i < 200000; i++) {
        size_t len = otc_test_rand(&rng) % (sizeof buf + 1);
        for (size_t j = 0; j < len; j++) {
            buf[j] = (uint8_t)otc_test_rand(&rng);
        }
        if (len > 0 && (i & 1)) {
            /* Half the time, make the type valid so the parsers get past the first check. */
            static const uint8_t types[] = {OTC_PKT_BEACON, OTC_PKT_JOIN_REQ, OTC_PKT_UPLINK,
                                            OTC_PKT_DOWNLINK};
            buf[0] = (uint8_t)((types[otc_test_rand(&rng) % 4] << 4) | (buf[0] & 0x0f));
        }
        otc_uplink_t u;
        otc_downlink_t d;
        otc_beacon_t b;
        otc_join_req_t r;
        otc_join_ack_t a;
        if (otc_uplink_decode(&u, buf, len)) {
            accepted++;
            CHECK(u.audio_len <= OTC_AUDIO_MAX_BYTES && u.ctrl.len <= OTC_CTRL_PAYLOAD_MAX);
            CHECK(u.audio_len == 0 || (u.audio >= buf && u.audio + u.audio_len <= buf + len));
        }
        if (otc_downlink_decode(&d, buf, len)) {
            accepted++;
            CHECK(d.audio_len == 0 || (d.audio >= buf && d.audio + d.audio_len <= buf + len));
        }
        if (otc_beacon_decode(&b, buf, len)) {
            accepted++;
            CHECK(otc_layout_valid(&b.layout));
        }
        accepted += otc_join_req_decode(&r, buf, len);
        accepted += otc_join_ack_decode(&a, buf, len);
        (void)otc_join_req_verify(buf, len, KEY, 0);
        (void)otc_join_ack_verify(buf, len, KEY, 0);
        (void)otc_pkt_type(buf, len);
    }
    CHECK(accepted > 100); /* the test did reach the parsers' insides */
}

static void test_pairing_packets(void)
{
    uint8_t buf[OTC_PKT_MAX_BYTES];
    otc_pair_hello_t h = {.version = 0, .net_id = 0x1234, .uid = {1, 2, 3, 4, 5, 6}, .nonce = 0xdeadbeef}, h2;
    CHECK_EQ(otc_pair_hello_encode(buf, sizeof buf, &h), OTC_PAIR_HELLO_BYTES);
    CHECK_EQ(otc_pkt_type(buf, OTC_PAIR_HELLO_BYTES), OTC_PKT_PAIR_HELLO);
    CHECK(otc_pair_hello_decode(&h2, buf, OTC_PAIR_HELLO_BYTES) && h2.nonce == h.nonce && h2.net_id == h.net_id &&
          memcmp(h2.uid, h.uid, 6) == 0);
    CHECK(!otc_pair_hello_decode(&h2, buf, OTC_PAIR_HELLO_BYTES - 1));
    CHECK(!otc_join_req_decode(&(otc_join_req_t){0}, buf, OTC_PAIR_HELLO_BYTES)); /* never mistaken for a join */

    otc_pair_slot_t s = {.uid = {1, 2, 3, 4, 5, 6}, .nonce = 7, .pack_id = 0, .slot = 1}, s2;
    CHECK_EQ(otc_pair_slot_encode(buf, sizeof buf, &s), 0); /* pack ID 0 */
    s.pack_id = 9;
    s.slot = OTC_MAX_SLOTS;
    CHECK_EQ(otc_pair_slot_encode(buf, sizeof buf, &s), 0);
    s.slot = 3;
    CHECK_EQ(otc_pair_slot_encode(buf, sizeof buf, &s), OTC_PAIR_SLOT_BYTES);
    CHECK(otc_pair_slot_decode(&s2, buf, OTC_PAIR_SLOT_BYTES) && s2.pack_id == 9 && s2.slot == 3 && s2.nonce == 7);

    otc_pair_up_t u = {.pack_id = 9, .seq = 300}, u2;
    memset(u.pub, 0xab, sizeof u.pub);
    CHECK_EQ(otc_pair_up_encode(buf, sizeof buf, &u), OTC_PAIR_UP_BYTES);
    CHECK(otc_pair_up_decode(&u2, buf, OTC_PAIR_UP_BYTES) && u2.seq == 300 && u2.pub[31] == 0xab);
    CHECK(!otc_uplink_decode(&(otc_uplink_t){0}, buf, OTC_PAIR_UP_BYTES));

    otc_pair_down_t d = {.pack_id = 9, .seq = 5, .has_answer = false}, d2;
    CHECK_EQ(otc_pair_down_encode(buf, sizeof buf, &d), 4);
    CHECK(otc_pair_down_decode(&d2, buf, 4) && !d2.has_answer);
    CHECK(!otc_pair_down_decode(&d2, buf, 5));
    d.has_answer = true;
    memset(d.answer, 0x5a, sizeof d.answer);
    CHECK_EQ(otc_pair_down_encode(buf, sizeof buf, &d), OTC_PAIR_DOWN_MAX_BYTES);
    CHECK(otc_pair_down_decode(&d2, buf, OTC_PAIR_DOWN_MAX_BYTES) && d2.has_answer && d2.answer[55] == 0x5a);
    CHECK(!otc_pair_down_decode(&d2, buf, 4));
    CHECK(!otc_downlink_decode(&(otc_downlink_t){0}, buf, OTC_PAIR_DOWN_MAX_BYTES));
}

/* Key profiles: the default, the exact bytes, and what is refused. Every one of the 256 byte
 * values either decodes and encodes back to itself or is refused. */
static void test_key_profile(void)
{
    otc_key_profile_t keys[OTC_NUM_KEYS], back[OTC_NUM_KEYS];
    uint8_t buf[OTC_KEY_PROFILE_BYTES + 1];
    otc_key_profile_default(keys);
    CHECK_EQ(otc_key_profile_encode(buf, sizeof buf, keys), OTC_KEY_PROFILE_BYTES);
    CHECK_EQ(buf[0], 0x30);
    CHECK_EQ(buf[1], 0x31);
    CHECK_EQ(buf[2], 0x32);
    CHECK_EQ(buf[3], 0x33);

    keys[1] = (otc_key_profile_t){.channel = 15, .talk = false, .listen = true}; /* listen only */
    keys[2] = (otc_key_profile_t){.channel = 4, .talk = true, .listen = false};  /* talk only */
    keys[3] = (otc_key_profile_t){.channel = 9, .talk = false, .listen = false}; /* no channel */
    CHECK_EQ(otc_key_profile_encode(buf, OTC_KEY_PROFILE_BYTES, keys), OTC_KEY_PROFILE_BYTES);
    CHECK_EQ(buf[1], 0x2f);
    CHECK_EQ(buf[2], 0x14);
    CHECK_EQ(buf[3], 0x09);
    CHECK(otc_key_profile_decode(back, buf, OTC_KEY_PROFILE_BYTES));
    for (int k = 0; k < (int)OTC_NUM_KEYS; k++) {
        CHECK_EQ(back[k].channel, keys[k].channel);
        CHECK_EQ(back[k].talk, keys[k].talk);
        CHECK_EQ(back[k].listen, keys[k].listen);
    }

    CHECK_EQ(otc_key_profile_encode(buf, OTC_KEY_PROFILE_BYTES - 1, keys), 0); /* no room */
    keys[0].channel = 16;
    CHECK_EQ(otc_key_profile_encode(buf, sizeof buf, keys), 0); /* no such channel */
    CHECK(!otc_key_profile_decode(back, buf, OTC_KEY_PROFILE_BYTES - 1));
    CHECK(!otc_key_profile_decode(back, buf, OTC_KEY_PROFILE_BYTES + 1));
    CHECK(!otc_key_profile_decode(back, NULL, OTC_KEY_PROFILE_BYTES));

    for (int v = 0; v < 256; v++) {
        for (int k = 0; k < (int)OTC_NUM_KEYS; k++) {
            uint8_t in[OTC_KEY_PROFILE_BYTES] = {0x30, 0x31, 0x32, 0x33}, again[OTC_KEY_PROFILE_BYTES];
            in[k] = (uint8_t)v;
            bool ok = otc_key_profile_decode(back, in, sizeof in);
            CHECK_EQ(ok, (v & 0xc0) == 0);
            if (ok) {
                CHECK_EQ(otc_key_profile_encode(again, sizeof again, back), OTC_KEY_PROFILE_BYTES);
                CHECK(memcmp(again, in, sizeof in) == 0);
            }
        }
    }
}

int main(void)
{
    test_uplink();
    test_uplink_rejects();
    test_downlink();
    test_beacon();
    test_join();
    test_siphash();
    test_rssi();
    test_garbage();
    test_pairing_packets();
    test_key_profile();
    return TEST_RESULT();
}

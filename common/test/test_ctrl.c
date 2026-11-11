#include <string.h>

#include "otc/ctrl.h"
#include "otc_test.h"

/* One packet from `from` to `to`, built and parsed through the real uplink format so the
 * 4-bit header fields are exercised too. If `lost`, it is built but never arrives.
 * Returns true if `to` accepted a new control message, which is copied to out. */
static bool exchange(otc_ctrl_t *from, otc_ctrl_t *to, bool lost, uint8_t *out_type, uint8_t *out,
                     uint8_t *out_len)
{
    otc_uplink_t u = {.pack_id = 1};
    u.has_ctrl = otc_ctrl_on_tx(from, &u.ctrl_seq, &u.ctrl_ack, &u.ctrl);
    uint8_t buf[OTC_PKT_MAX_BYTES];
    size_t n = otc_uplink_encode(buf, sizeof buf, &u);
    CHECK(n > 0);
    if (lost) {
        return false;
    }
    otc_uplink_t d;
    CHECK(otc_uplink_decode(&d, buf, n));
    bool fresh = otc_ctrl_on_rx(to, d.ctrl_seq, d.ctrl_ack, d.has_ctrl ? &d.ctrl : NULL);
    if (fresh) {
        *out_type = d.ctrl.type;
        *out_len = d.ctrl.len;
        if (d.ctrl.len > 0) {
            memcpy(out, d.ctrl.data, d.ctrl.len);
        }
    }
    return fresh;
}

static void test_basic(void)
{
    otc_ctrl_t a, b;
    otc_ctrl_init(&a);
    otc_ctrl_init(&b);
    uint8_t type = 0, len = 0, got[OTC_CTRL_PAYLOAD_MAX];

    /* Nothing queued: packets flow, nothing is delivered. */
    CHECK(!exchange(&a, &b, false, &type, got, &len));
    CHECK(!exchange(&b, &a, false, &type, got, &len));
    CHECK(!otc_ctrl_busy(&a));

    const uint8_t msg[] = {10, 20, 30};
    CHECK(otc_ctrl_send(&a, OTC_CTRL_LEVELS, msg, sizeof msg));
    CHECK(otc_ctrl_busy(&a));
    CHECK(!otc_ctrl_send(&a, OTC_CTRL_NAME, msg, sizeof msg)); /* one at a time */

    CHECK(exchange(&a, &b, false, &type, got, &len));
    CHECK_EQ(type, OTC_CTRL_LEVELS);
    CHECK_EQ(len, sizeof msg);
    CHECK(memcmp(got, msg, sizeof msg) == 0);
    CHECK(otc_ctrl_busy(&a)); /* not acknowledged yet */

    /* It keeps going out until the acknowledgement comes back, but is delivered only once. */
    CHECK(!exchange(&a, &b, false, &type, got, &len));
    CHECK(!exchange(&b, &a, false, &type, got, &len));
    CHECK(!otc_ctrl_busy(&a));
    CHECK(!exchange(&a, &b, false, &type, got, &len)); /* and now it has stopped */

    /* Empty payloads and oversize payloads. */
    CHECK(otc_ctrl_send(&a, OTC_CTRL_CONFIG, NULL, 0));
    CHECK(exchange(&a, &b, false, &type, got, &len));
    CHECK_EQ(type, OTC_CTRL_CONFIG);
    CHECK_EQ(len, 0);
    CHECK(!exchange(&b, &a, false, &type, got, &len));
    uint8_t big[OTC_CTRL_PAYLOAD_MAX + 1] = {0};
    CHECK(!otc_ctrl_send(&a, OTC_CTRL_NAME, big, sizeof big));
    CHECK(otc_ctrl_send(&a, OTC_CTRL_NAME, big, OTC_CTRL_PAYLOAD_MAX));
}

/* Both ends send a stream of messages at once over a link that drops 40 % of packets each
 * way. Every message must arrive exactly once and in order, including across the point where
 * the 4-bit numbers wrap. */
static void test_lossy(void)
{
    otc_ctrl_t a, b;
    otc_ctrl_init(&a);
    otc_ctrl_init(&b);
    unsigned rng = 99;
    int a_sent = 0, b_sent = 0, a_got = 0, b_got = 0;
    const int total = 100;
    uint32_t worst_repeats = 0;

    for (int frame = 0; frame < 5000 && (a_got < total || b_got < total); frame++) {
        if (!otc_ctrl_busy(&a) && a_sent < total) {
            uint8_t m[2] = {(uint8_t)a_sent, 0xA0};
            CHECK(otc_ctrl_send(&a, OTC_CTRL_LEVELS, m, sizeof m));
            a_sent++;
        }
        if (!otc_ctrl_busy(&b) && b_sent < total) {
            uint8_t m[2] = {(uint8_t)b_sent, 0xB0};
            CHECK(otc_ctrl_send(&b, OTC_CTRL_KEY_PROFILE, m, sizeof m));
            b_sent++;
        }
        uint8_t type, len, got[OTC_CTRL_PAYLOAD_MAX];
        if (exchange(&a, &b, otc_test_rand(&rng) % 100 < 40, &type, got, &len)) {
            CHECK_EQ(type, OTC_CTRL_LEVELS);
            CHECK_EQ(got[0], b_got); /* in order, none skipped, none repeated */
            CHECK_EQ(got[1], 0xA0);
            b_got++;
        }
        if (exchange(&b, &a, otc_test_rand(&rng) % 100 < 40, &type, got, &len)) {
            CHECK_EQ(type, OTC_CTRL_KEY_PROFILE);
            CHECK_EQ(got[0], a_got);
            CHECK_EQ(got[1], 0xB0);
            a_got++;
        }
        if (a.tx_repeats > worst_repeats) {
            worst_repeats = a.tx_repeats;
        }
    }
    CHECK_EQ(a_got, total);
    CHECK_EQ(b_got, total);
    CHECK(worst_repeats > 1); /* the link really did lose packets */
}

int main(void)
{
    test_basic();
    test_lossy();
    return TEST_RESULT();
}

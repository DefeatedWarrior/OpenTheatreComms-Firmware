#include "otc/frame.h"
#include "otc/hop.h"
#include "otc_test.h"

static void test_layout(void)
{
    otc_layout_t l = {.beacon_us = 500, .join_us = 900, .up_us = 900, .gap_us = 1500,
                      .down_us = 900, .n_slots = 8};
    CHECK(otc_layout_valid(&l));
    CHECK_EQ(otc_layout_total_us(&l), 500 + 900 + 1500 + 8 * 1800);
    CHECK_EQ(otc_layout_join_start_us(&l), 500);
    CHECK_EQ(otc_layout_up_start_us(&l, 0), 1400);
    CHECK_EQ(otc_layout_up_start_us(&l, 7), 1400 + 7 * 900);
    CHECK_EQ(otc_layout_gap_start_us(&l), 1400 + 8 * 900);
    CHECK_EQ(otc_layout_down_start_us(&l, 0), 1400 + 8 * 900 + 1500);
    CHECK_EQ(otc_layout_down_start_us(&l, 7), 1400 + 8 * 900 + 1500 + 7 * 900);
    /* The last downlink must end inside the frame. */
    CHECK(otc_layout_down_start_us(&l, 7) + l.down_us <= OTC_FRAME_US);

    /* With 0.9 ms slots, 9 pairs fit and 10 do not: (20000 - 2900) / 1800 = 9.5. */
    CHECK_EQ(otc_layout_max_slots(&l), 9);
    l.n_slots = 9;
    CHECK(otc_layout_valid(&l));
    l.n_slots = 10;
    CHECK(!otc_layout_valid(&l));

    /* Shorter slots reach the cap of 12. */
    l.up_us = 700;
    l.down_us = 700;
    CHECK_EQ(otc_layout_max_slots(&l), 12);
    l.n_slots = 12;
    CHECK(otc_layout_valid(&l));

    l.n_slots = 0;
    CHECK(!otc_layout_valid(&l));
    l.n_slots = 13;
    CHECK(!otc_layout_valid(&l));
    l.n_slots = 4;
    l.gap_us = 0;
    CHECK(!otc_layout_valid(&l));
    l.gap_us = 5120; /* over the largest value a beacon can carry */
    CHECK(!otc_layout_valid(&l));
    l.gap_us = 5100;
    CHECK(otc_layout_valid(&l));
    l.beacon_us = 510; /* not a multiple of 20 us */
    CHECK(!otc_layout_valid(&l));
    CHECK(!otc_layout_valid(NULL));
}

static void test_band(void)
{
    otc_band_t band = {OTC_BAND_DEFAULT_FIRST_HZ, OTC_BAND_DEFAULT_STEP_HZ, OTC_BAND_DEFAULT_COUNT};
    CHECK_EQ(otc_band_freq_hz(&band, 0), 918000000);
    CHECK_EQ(otc_band_freq_hz(&band, 6), 927000000);
    CHECK_EQ(otc_band_freq_hz(&band, 7), 0);
    /* Every default channel, with its 1.33 MHz bandwidth, stays inside 917 to 928 MHz. */
    for (uint8_t ch = 0; ch < band.count; ch++) {
        uint32_t f = otc_band_freq_hz(&band, ch);
        CHECK(f - 666500 >= 917000000 && f + 666500 <= 928000000);
    }
}

static void test_hop(void)
{
    CHECK_EQ(otc_hop_channel(1, 12345, 0), 0);
    CHECK_EQ(otc_hop_channel(1, 12345, 1), 0);
    CHECK_EQ(otc_hop_channel(1, 10, 2), 0);
    CHECK_EQ(otc_hop_channel(1, 11, 2), 1);

    static const uint32_t seeds[] = {0, 1, 0x1234, 0xDEADBEEF};
    for (unsigned s = 0; s < 4; s++) {
        for (uint8_t n = 3; n <= OTC_HOP_MAX_CHANNELS; n++) {
            int prev = -1;
            for (uint32_t run = 0; run < 400; run++) {
                unsigned seen = 0;
                for (uint8_t pos = 0; pos < n; pos++) {
                    uint8_t ch = otc_hop_channel(seeds[s], run * n + pos, n);
                    CHECK(ch < n);
                    CHECK(ch != prev); /* never the same channel twice running */
                    prev = ch;
                    seen |= 1u << ch;
                }
                CHECK_EQ(seen, (1u << n) - 1u); /* every channel once per run */
            }
        }
    }

    /* Two cells with different seeds rarely land on the same channel: about 1 frame in 7. */
    int same = 0;
    int order_changes = 0;
    for (uint32_t f = 0; f < 7000; f++) {
        same += otc_hop_channel(0x1111, f, 7) == otc_hop_channel(0x2222, f, 7);
        if (f >= 7) {
            order_changes += otc_hop_channel(0x1111, f, 7) != otc_hop_channel(0x1111, f - 7, 7);
        }
    }
    CHECK(same > 700 && same < 1300);
    CHECK(order_changes > 4000); /* the order really is reshuffled from run to run */

    /* Fixed values, so the C and Go versions cannot drift apart. */
    static const uint8_t golden[14] = {2, 4, 5, 1, 3, 0, 6, 5, 3, 2, 6, 1, 4, 0};
    for (uint32_t f = 0; f < 14; f++) {
        CHECK_EQ(otc_hop_channel(0x1234, f, 7), golden[f]);
    }
}

int main(void)
{
    test_layout();
    test_band();
    test_hop();
    return TEST_RESULT();
}

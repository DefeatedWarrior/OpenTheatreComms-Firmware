#include <math.h>
#include <string.h>

#include "otc/jitter.h"
#include "otc/resync.h"
#include "otc_test.h"

/* --- jitter buffer --- */

static otc_jitter_t j;

/* A packet whose bytes say which frame it is. */
static void put(uint16_t seq)
{
    uint8_t data[4] = {(uint8_t)seq, (uint8_t)(seq >> 8), 0xAB, 0xCD};
    otc_jitter_put(&j, seq, data, sizeof data);
}

static otc_jitter_result_t get(int *seq)
{
    const uint8_t *data;
    uint8_t len;
    otc_jitter_result_t r = otc_jitter_get(&j, &data, &len);
    *seq = data != NULL && len == 4 ? data[0] | (data[1] << 8) : -1;
    return r;
}

static void test_jitter_in_order(void)
{
    int seq;
    otc_jitter_init(&j, 1);
    CHECK_EQ(get(&seq), OTC_JITTER_EMPTY);
    for (uint16_t s = 100; s < 200; s++) {
        put(s);
        CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
        CHECK_EQ(seq, s);
    }
    CHECK_EQ(j.stats.played, 100);
    CHECK_EQ(j.stats.lost, 0);

    /* Depth 2: nothing plays until two frames are in hand, then it runs one frame behind. */
    otc_jitter_init(&j, 2);
    put(10);
    CHECK_EQ(get(&seq), OTC_JITTER_EMPTY);
    put(11);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 10);
    put(12);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 11);
    /* Out of range depths are brought into range. */
    otc_jitter_init(&j, 0);
    CHECK_EQ(j.depth, 1);
    otc_jitter_init(&j, 99);
    CHECK_EQ(j.depth, OTC_JITTER_MAX_DEPTH);
}

static void test_jitter_loss(void)
{
    int seq;
    /* Depth 2, frame 22 never arrives: it is rebuilt from 23, then 23 plays normally. */
    otc_jitter_init(&j, 2);
    put(20);
    put(21);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME); /* 20 */
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME); /* 21; the tick in which 22 should have come */
    put(23);
    CHECK_EQ(get(&seq), OTC_JITTER_RECOVER);
    CHECK_EQ(seq, 23); /* handed the following packet to recover from */
    put(24);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 23); /* and it is still there to be played in its own turn */
    CHECK_EQ(j.stats.recovered, 1);
    CHECK_EQ(j.stats.lost, 0);

    /* Two in a row missing (25, 26): the first cannot be recovered, the second can. */
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME); /* 24 */
    CHECK_EQ(get(&seq), OTC_JITTER_LOST);  /* 25: nothing after it yet */
    put(27);
    CHECK_EQ(get(&seq), OTC_JITTER_RECOVER); /* 26 from 27 */
    CHECK_EQ(seq, 27);
    put(28);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 27);
    CHECK_EQ(j.stats.lost, 1);

    /* Depth 1 has no following packet to hand when a frame goes missing: always concealed. */
    otc_jitter_init(&j, 1);
    put(50);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(get(&seq), OTC_JITTER_LOST);
    put(52);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 52);
}

static void test_jitter_edges(void)
{
    int seq;
    const uint8_t *data;
    uint8_t len;

    /* A frame the sender marked silent plays as "frame, no data", and cannot rebuild the
     * frame before it. */
    otc_jitter_init(&j, 2);
    put(1);
    otc_jitter_put(&j, 2, NULL, 0);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME); /* 1 */
    CHECK_EQ(otc_jitter_get(&j, &data, &len), OTC_JITTER_FRAME);
    CHECK(data == NULL && len == 0);
    otc_jitter_put(&j, 4, NULL, 0); /* 3 is lost, 4 is silent */
    CHECK_EQ(get(&seq), OTC_JITTER_LOST);

    /* Late and duplicate packets are counted and ignored. */
    otc_jitter_init(&j, 1);
    put(10);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    put(10);
    CHECK_EQ(j.stats.late, 1);
    put(11);
    put(11);
    CHECK_EQ(j.stats.duplicates, 1);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 11);
    /* Oversize or malformed packets are refused. */
    uint8_t big[OTC_CODEC_MAX_BYTES + 1] = {0};
    otc_jitter_put(&j, 12, big, sizeof big);
    otc_jitter_put(&j, 12, NULL, 5);
    CHECK_EQ(get(&seq), OTC_JITTER_LOST);

    /* Sequence numbers wrap from 65535 to 0 without a hiccup. */
    otc_jitter_init(&j, 2);
    for (uint32_t s = 65530; s < 65546; s++) {
        put((uint16_t)s);
        otc_jitter_result_t r = get(&seq);
        if (s > 65530) {
            CHECK_EQ(r, OTC_JITTER_FRAME);
            CHECK_EQ(seq, (uint16_t)(s - 1));
        }
    }
    CHECK_EQ(j.stats.lost, 0);

    /* The talker stops: a few concealed frames, then silence, not concealment for ever. */
    otc_jitter_init(&j, 1);
    put(7);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    int concealed = 0;
    otc_jitter_result_t r;
    while ((r = get(&seq)) == OTC_JITTER_LOST) {
        concealed++;
    }
    CHECK_EQ(r, OTC_JITTER_EMPTY);
    CHECK_EQ(concealed, OTC_JITTER_GIVE_UP - 1);
    CHECK_EQ(get(&seq), OTC_JITTER_EMPTY);
    /* And starts again later, from wherever the numbering has got to. */
    put(900);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 900);

    /* A jump while playing (the sender restarted): pick up from the new place. */
    put(901);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    put(5000);
    CHECK_EQ(j.stats.restarts, 1);
    CHECK_EQ(get(&seq), OTC_JITTER_FRAME);
    CHECK_EQ(seq, 5000);
}

/* --- drift-correcting buffer --- */

static otc_resync_t r;

static void test_resync_steady(void)
{
    /* Same rate both sides: samples come out exactly as they went in, `target` later. */
    otc_resync_init(&r, 160);
    int16_t in[160], out[160];
    int16_t next_in = 0, next_out = 0;
    int mismatches = 0;
    for (int i = 0; i < 160; i++) {
        in[i] = next_in++;
    }
    otc_resync_push(&r, in, 160); /* prime to the target */
    for (int block = 0; block < 2000; block++) {
        for (int i = 0; i < 160; i++) {
            in[i] = next_in++;
        }
        otc_resync_push(&r, in, 160);
        otc_resync_pull(&r, out, 160);
        for (int i = 0; i < 160; i++) {
            mismatches += out[i] != next_out++;
        }
    }
    CHECK_EQ(mismatches, 0);
    CHECK_EQ(r.stats.inserted + r.stats.dropped + r.stats.underruns + r.stats.overruns, 0);
}

/* Writer and reader differ by `ppm`. Returns nothing; checks the buffer holds its level by
 * making about the right number of one-sample corrections, and that a tone passing through
 * comes out without clicks. */
static void run_drift(int ppm)
{
    otc_resync_init(&r, 160);
    static int16_t in[400], out[160];
    double phase = 0, owed = 0; /* samples the writer has produced but not yet handed over */
    int max_step = 0, min_fill = 9999, max_fill = 0;
    int16_t last = 0;
    const int blocks = 60 * 100; /* a minute of 10 ms blocks */
    /* Start at the target level, as the firmware does. */
    for (int i = 0; i < 160; i++) {
        in[i] = (int16_t)(8000 * sin(phase));
        phase += 2 * M_PI * 300.0 / 16000.0;
    }
    otc_resync_push(&r, in, 160);
    for (int block = 0; block < blocks; block++) {
        owed += 160.0 * (1.0 + ppm / 1e6);
        int n = (int)owed;
        owed -= n;
        for (int i = 0; i < n; i++) {
            in[i] = (int16_t)(8000 * sin(phase));
            phase += 2 * M_PI * 300.0 / 16000.0;
        }
        otc_resync_push(&r, in, (uint16_t)n);
        otc_resync_pull(&r, out, 160);
        if (block > 0) {
            for (int i = 0; i < 160; i++) {
                int step = out[i] - last;
                step = step < 0 ? -step : step;
                max_step = step > max_step ? step : max_step;
                last = out[i];
            }
        } else {
            last = out[159];
        }
        min_fill = r.count < min_fill ? r.count : min_fill;
        max_fill = r.count > max_fill ? r.count : max_fill;
    }
    /* A minute at 16 kHz is 960000 samples: `ppm` parts in a million of that is the drift. */
    int drift = (int)(960000.0 * (ppm < 0 ? -ppm : ppm) / 1e6);
    uint32_t corrections = ppm > 0 ? r.stats.dropped : r.stats.inserted;
    uint32_t wrong_way = ppm > 0 ? r.stats.inserted : r.stats.dropped;
    printf("%+d ppm for a minute: %u corrections (drift %d samples), fill %d..%d\n", ppm, corrections,
           drift, min_fill, max_fill);
    CHECK(corrections + 2 * OTC_RESYNC_DEADBAND >= (uint32_t)drift && corrections <= (uint32_t)drift + 2);
    CHECK_EQ(wrong_way, 0);
    CHECK_EQ(r.stats.underruns + r.stats.overruns, 0);
    CHECK(min_fill > 100 && max_fill < 240); /* held near the target of 160 */
    /* A 300 Hz tone at 8000 moves at most 942 per sample; a click would be far more. */
    CHECK(max_step < 1100);
}

static void test_resync_limits(void)
{
    int16_t in[OTC_RESYNC_CAPACITY + 50], out[OTC_RESYNC_MAX_PULL];
    for (int i = 0; i < OTC_RESYNC_CAPACITY + 50; i++) {
        in[i] = (int16_t)(i + 1);
    }
    /* Empty: silence, and it is counted. */
    otc_resync_init(&r, 160);
    memset(out, 0x55, sizeof out);
    otc_resync_pull(&r, out, 160);
    CHECK_EQ(out[0], 0);
    CHECK_EQ(out[159], 0);
    CHECK_EQ(r.stats.underruns, 1);
    /* Part-filled: what there is, then silence. */
    otc_resync_push(&r, in, 100);
    otc_resync_pull(&r, out, 160);
    CHECK_EQ(out[0], 1);
    CHECK_EQ(out[99], 100);
    CHECK_EQ(out[100], 0);
    CHECK_EQ(r.count, 0);
    /* Overfull: the oldest samples go, the newest stay. */
    otc_resync_init(&r, 160);
    otc_resync_push(&r, in, 1000);
    otc_resync_push(&r, in, 1000);
    CHECK_EQ(r.count, OTC_RESYNC_CAPACITY);
    CHECK_EQ(r.stats.overruns, 1);
    otc_resync_push(&r, in, OTC_RESYNC_CAPACITY + 50); /* more than it holds in one go */
    CHECK_EQ(r.count, OTC_RESYNC_CAPACITY);
    CHECK_EQ(r.buf[(r.head + r.count - 1) % OTC_RESYNC_CAPACITY], OTC_RESYNC_CAPACITY + 50);
    /* Oversize pulls are refused rather than overrunning the caller's buffer. */
    uint16_t before = r.count;
    otc_resync_pull(&r, out, OTC_RESYNC_MAX_PULL + 1);
    CHECK_EQ(r.count, before);
}

int main(void)
{
    test_jitter_in_order();
    test_jitter_loss();
    test_jitter_edges();
    test_resync_steady();
    run_drift(+100);
    run_drift(-100);
    run_drift(+20);
    test_resync_limits();
    return TEST_RESULT();
}

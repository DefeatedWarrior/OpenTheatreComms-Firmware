#include <stdlib.h>

#include "otc/frame.h"
#include "otc/sync.h"
#include "otc_test.h"

/* A simulated base and pack. The base's frames start every 20000 base microseconds; the pack's
 * clock runs `ppm` fast relative to the base and starts just before its 32-bit wrap. */
typedef struct {
    double ppm;
    uint32_t offset;
    unsigned rng;
    int jitter_us; /* timestamps are off by up to this much either way */
} world_t;

static uint32_t local_at(const world_t *w, double base_us)
{
    double local = base_us * (1.0 + w->ppm / 1e6);
    return w->offset + (uint32_t)(int64_t)(local + 0.5);
}

static const otc_layout_t LAYOUT = {
    .beacon_us = 400, .join_us = 600, .up_us = 700, .gap_us = 2000, .down_us = 700, .n_slots = 12};

static double base_start(uint32_t frame) { return (double)frame * OTC_FRAME_US; }

/* The pack hears frame `f`'s beacon: its sync word, timestamped with jitter. */
static uint32_t beacon_stamp(world_t *w, uint32_t f, const otc_sync_config_t *cfg)
{
    int j = w->jitter_us ? (int)(otc_test_rand(&w->rng) % (unsigned)(2 * w->jitter_us + 1)) - w->jitter_us : 0;
    return local_at(w, base_start(f) + cfg->sync_offset_us) + (uint32_t)j;
}

static int32_t diff(uint32_t a, uint32_t b) { return (int32_t)(a - b); }

typedef struct {
    int32_t worst_up_us, worst_down_us;
    int windows_missed; /* a real sync word fell outside the window the plan opened */
    int plans;
} score_t;

/* Plan frame f and compare with the truth. */
static void score_frame(const otc_sync_t *s, world_t *w, uint32_t f, uint8_t slot, score_t *sc)
{
    otc_frame_plan_t p;
    if (!otc_sync_plan(s, f, slot, &p)) {
        return;
    }
    sc->plans++;
    int32_t up = diff(p.up_us, local_at(w, base_start(f) + otc_layout_up_start_us(&LAYOUT, slot)));
    double down_base = base_start(f) + otc_layout_down_start_us(&LAYOUT, slot);
    int32_t down = diff(p.down_open_us + p.guard_us, local_at(w, down_base));
    sc->worst_up_us = abs(up) > sc->worst_up_us ? abs(up) : sc->worst_up_us;
    sc->worst_down_us = abs(down) > sc->worst_down_us ? abs(down) : sc->worst_down_us;
    /* Both real sync words (beacon, downlink), at their worst jitter, must land in the windows. */
    for (int e = -w->jitter_us; e <= w->jitter_us; e += w->jitter_us ? 2 * w->jitter_us : 1) {
        uint32_t bsync = local_at(w, base_start(f) + s->cfg.sync_offset_us) + (uint32_t)e;
        uint32_t dsync = local_at(w, down_base + s->cfg.sync_offset_us) + (uint32_t)e;
        if (diff(bsync, p.beacon_open_us) < 0 || diff(p.beacon_close_us, bsync) < 0 ||
            diff(dsync, p.down_open_us) < 0 || diff(p.down_close_us, dsync) < 0) {
            sc->windows_missed++;
            break;
        }
    }
}

static void run(otc_sync_t *s, world_t *w, uint32_t first, uint32_t frames, unsigned loss_pct, score_t *sc,
                uint32_t score_from)
{
    for (uint32_t f = first; f < first + frames; f++) {
        if (f >= score_from) {
            score_frame(s, w, f, 7, sc);
        }
        if (loss_pct && otc_test_rand(&w->rng) % 100 < loss_pct) {
            otc_sync_missed(s);
        } else {
            otc_sync_beacon(s, beacon_stamp(w, f, &s->cfg), f, &LAYOUT);
        }
    }
}

static void test_locks_and_learns_the_rate(double ppm)
{
    otc_sync_config_t cfg = otc_sync_default_config();
    otc_sync_t s;
    otc_sync_init(&s, &cfg);
    world_t w = {.ppm = ppm, .offset = 0xFFFF0000u, .rng = 5, .jitter_us = 2};
    score_t sc = {0};
    run(&s, &w, 1000, 400, 0, &sc, 1100);
    int32_t ppb = otc_sync_rate_ppb(&s);
    printf("%+.0f ppm crystal: measured %+.1f ppm, worst uplink error %ld us, downlink %ld us, %d windows missed\n",
           ppm, ppb / 1000.0, (long)sc.worst_up_us, (long)sc.worst_down_us, sc.windows_missed);
    CHECK(s.locked);
    CHECK_EQ(sc.plans, 300);
    CHECK(abs(ppb - (int32_t)(ppm * 1000)) < 5000); /* within 5 ppm */
    CHECK(sc.worst_up_us <= 3);
    CHECK(sc.worst_down_us <= 3);
    CHECK_EQ(sc.windows_missed, 0);
}

/* Beacons stop: the windows widen enough to keep catching where they would be, for half a
 * second, then the lock is given up. */
static void test_coasts_then_gives_up(void)
{
    otc_sync_config_t cfg = otc_sync_default_config();
    otc_sync_t s;
    otc_sync_init(&s, &cfg);
    world_t w = {.ppm = 45, .offset = 123, .rng = 9, .jitter_us = 2};
    score_t sc = {0};
    run(&s, &w, 0, 200, 0, &sc, 1000000);
    for (uint32_t f = 200; f < 200 + cfg.max_coast_frames; f++) {
        score_frame(&s, &w, f, 11, &sc);
        CHECK(otc_sync_missed(&s));
    }
    otc_frame_plan_t p;
    CHECK(otc_sync_plan(&s, 200 + cfg.max_coast_frames, 0, &p));
    printf("after %lu missed beacons: guard %lu us, worst uplink error %ld us, %d windows missed\n",
           (unsigned long)cfg.max_coast_frames, (unsigned long)p.guard_us, (long)sc.worst_up_us, sc.windows_missed);
    CHECK_EQ(sc.windows_missed, 0);
    CHECK(sc.worst_up_us < 15);
    CHECK(p.guard_us > cfg.guard_us);
    CHECK(!otc_sync_missed(&s)); /* one too many */
    CHECK(!s.locked);
    CHECK(!otc_sync_plan(&s, 226, 0, &p));
    /* And it locks again from the next beacon it hears. */
    otc_sync_beacon(&s, beacon_stamp(&w, 300, &cfg), 300, &LAYOUT);
    CHECK(s.locked);
    CHECK(otc_sync_plan(&s, 301, 0, &p));
}

static void test_random_loss(void)
{
    otc_sync_config_t cfg = otc_sync_default_config();
    otc_sync_t s;
    otc_sync_init(&s, &cfg);
    world_t w = {.ppm = -30, .offset = 0xFFFFF000u, .rng = 77, .jitter_us = 3};
    score_t sc = {0};
    run(&s, &w, 0, 100, 0, &sc, 1000000);
    run(&s, &w, 100, 3000, 20, &sc, 100);
    printf("20 %% of beacons lost over a minute: worst uplink error %ld us, %d windows missed, %lu relocks\n",
           (long)sc.worst_up_us, sc.windows_missed, (unsigned long)s.relocks);
    CHECK(s.locked);
    CHECK_EQ(sc.windows_missed, 0);
    CHECK(sc.worst_up_us <= 5);
    CHECK_EQ(s.relocks, 0);
}

/* The base restarts with its frames 5 ms later: the pack drops the old lock and takes the new. */
static void test_base_restart(void)
{
    otc_sync_config_t cfg = otc_sync_default_config();
    otc_sync_t s;
    otc_sync_init(&s, &cfg);
    world_t w = {.ppm = 20, .offset = 0, .rng = 3, .jitter_us = 1};
    score_t sc = {0};
    run(&s, &w, 0, 100, 0, &sc, 1000000);
    w.offset += 5000;
    otc_sync_beacon(&s, beacon_stamp(&w, 100, &cfg), 100, &LAYOUT);
    CHECK_EQ(s.relocks, 1);
    CHECK(s.locked);
    run(&s, &w, 101, 100, 0, &sc, 101);
    CHECK_EQ(sc.windows_missed, 0);
    CHECK(sc.worst_up_us <= 3);
}

/* A crystal beyond what is allowed: the measured rate stops at the limit. */
static void test_rate_limit(void)
{
    otc_sync_config_t cfg = otc_sync_default_config();
    otc_sync_t s;
    otc_sync_init(&s, &cfg);
    world_t w = {.ppm = 300, .rng = 1};
    score_t sc = {0};
    run(&s, &w, 0, 300, 0, &sc, 1000000);
    CHECK_EQ(otc_sync_rate_ppb(&s), (int32_t)cfg.max_ppm * 1000);
}

static void test_plan_refusals(void)
{
    otc_sync_config_t cfg = otc_sync_default_config();
    otc_sync_t s;
    otc_sync_init(&s, &cfg);
    otc_frame_plan_t p;
    CHECK(!otc_sync_plan(&s, 0, 0, &p)); /* not locked */
    otc_layout_t small = LAYOUT;
    small.n_slots = 3;
    otc_sync_beacon(&s, 1000, 50, &small);
    CHECK(otc_sync_plan(&s, 51, 2, &p));
    CHECK(!otc_sync_plan(&s, 51, 3, &p));                          /* no such slot */
    CHECK(!otc_sync_plan(&s, 49, 0, &p));                          /* before the anchor */
    CHECK(!otc_sync_plan(&s, 50 + cfg.max_coast_frames + 2, 0, &p)); /* too far ahead */
    CHECK(otc_sync_plan(&s, 50, 0, &p));
    CHECK_EQ(p.start_us, 1000 - cfg.sync_offset_us);
    CHECK(!otc_sync_missed(&(otc_sync_t){0})); /* never locked */
}

int main(void)
{
    test_locks_and_learns_the_rate(40);
    test_locks_and_learns_the_rate(-60);
    test_locks_and_learns_the_rate(0);
    test_coasts_then_gives_up();
    test_random_loss();
    test_base_restart();
    test_rate_limit();
    test_plan_refusals();
    return TEST_RESULT();
}

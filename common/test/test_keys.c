#include "otc/keys.h"
#include "otc_test.h"

static const otc_key_timing_t T = OTC_KEY_TIMING_DEFAULT; /* hold 400, double 350, call 1000 */

static otc_key_t k;
static uint32_t now;

static void start(otc_key_mode_t mode, uint32_t t0)
{
    otc_key_init(&k, mode);
    now = t0;
    otc_key_update(&k, &T, false, now);
}

static void at(uint32_t dt, bool pressed)
{
    now += dt;
    otc_key_update(&k, &T, pressed, now);
}

/* A tap: down for 100 ms, starting `gap` ms after the last event. */
static void tap(uint32_t gap)
{
    at(gap, true);
    at(100, false);
}

static void test_momentary(void)
{
    start(OTC_KEY_MOMENTARY, 1000);
    CHECK(!otc_key_talk(&k));
    at(10, true);
    CHECK(otc_key_talk(&k));
    at(5000, true);
    CHECK(otc_key_talk(&k));
    at(1, false);
    CHECK(!otc_key_talk(&k));
    tap(1000);
    CHECK(!otc_key_talk(&k));
    CHECK(!otc_key_call(&k));
}

static void test_latch(void)
{
    start(OTC_KEY_LATCH, 1000);
    at(10, true);
    CHECK(otc_key_talk(&k)); /* opens on the press, not the release */
    at(100, false);
    CHECK(otc_key_talk(&k));
    at(2000, true); /* a long press toggles just the same */
    CHECK(!otc_key_talk(&k));
    at(3000, false);
    CHECK(!otc_key_talk(&k));
}

static void test_auto(void)
{
    /* Tap: latches. */
    start(OTC_KEY_AUTO, 1000);
    at(10, true);
    CHECK(otc_key_talk(&k));
    at(100, false);
    CHECK(otc_key_talk(&k));
    /* Tap again, well after the double-tap window: unlatches. */
    at(2000, true);
    CHECK(otc_key_talk(&k));
    at(100, false);
    CHECK(!otc_key_talk(&k));
    CHECK(!otc_key_call(&k));

    /* Hold: talk only while held. */
    at(2000, true);
    CHECK(otc_key_talk(&k));
    at(399, true);
    at(1, false); /* 400 ms: a hold, just */
    CHECK(!otc_key_talk(&k));
    at(2000, true);
    at(399, false); /* 399 ms: a tap, just */
    CHECK(otc_key_talk(&k));

    /* A hold on a latched key also closes it on release. */
    at(2000, true);
    CHECK(otc_key_talk(&k));
    at(3000, false);
    CHECK(!otc_key_talk(&k));
}

/* A double-tap calls, and leaves the key as it was before the first tap. */
static void test_double_tap(void)
{
    static const otc_key_mode_t modes[] = {OTC_KEY_LATCH, OTC_KEY_AUTO, OTC_KEY_MOMENTARY};
    for (unsigned m = 0; m < 3; m++) {
        for (int open_first = 0; open_first < 2; open_first++) {
            if (modes[m] == OTC_KEY_MOMENTARY && open_first) {
                continue;
            }
            start(modes[m], 50000);
            if (open_first) {
                tap(10);
                at(5000, false);
                CHECK(otc_key_talk(&k));
            }
            bool before = otc_key_talk(&k);
            tap(10);
            CHECK(!otc_key_call(&k));
            at(200, true); /* second press, 200 ms after the first release */
            CHECK(otc_key_call(&k));
            at(100, false);
            CHECK(otc_key_call(&k)); /* still signalling: minimum 1 s */
            CHECK_EQ(otc_key_talk(&k), before);
            at(899, false);
            CHECK(otc_key_call(&k));
            at(1, false);
            CHECK(!otc_key_call(&k));
            CHECK_EQ(otc_key_talk(&k), before);
        }
    }

    /* Too slow to be a double-tap: two separate taps. */
    start(OTC_KEY_AUTO, 1000);
    tap(10);
    tap(351);
    CHECK(!otc_key_call(&k));
    CHECK(!otc_key_talk(&k));
    /* On the limit: counts. */
    start(OTC_KEY_AUTO, 1000);
    tap(10);
    at(350, true);
    CHECK(otc_key_call(&k));

    /* The call lasts as long as the second press is held. */
    start(OTC_KEY_LATCH, 1000);
    tap(10);
    at(100, true);
    at(5000, true);
    CHECK(otc_key_call(&k));
    at(1, false);
    CHECK(!otc_key_call(&k)); /* past the minimum already */

    /* A hold followed by a tap is not a double-tap. */
    start(OTC_KEY_AUTO, 1000);
    at(10, true);
    at(600, false);
    tap(100);
    CHECK(!otc_key_call(&k));

    /* Three quick taps: one call, not two. The third tap starts afresh. */
    start(OTC_KEY_MOMENTARY, 1000);
    tap(10);
    tap(100);
    CHECK(otc_key_call(&k));
    at(1500, false);
    CHECK(!otc_key_call(&k));
    start(OTC_KEY_MOMENTARY, 1000);
    tap(10);
    tap(100);
    tap(100);
    at(1200, false);
    CHECK(!otc_key_call(&k));
    tap(100); /* long after: a first tap again */
    CHECK(!otc_key_call(&k));
}

static void test_force_and_mode(void)
{
    /* Remote "all mics off" on a latched key. */
    start(OTC_KEY_LATCH, 1000);
    tap(10);
    CHECK(otc_key_talk(&k));
    otc_key_force_off(&k);
    CHECK(!otc_key_talk(&k));
    at(2000, true);
    CHECK(otc_key_talk(&k)); /* the next press opens it again */

    /* On a held momentary key: closed until released and pressed again. */
    start(OTC_KEY_MOMENTARY, 1000);
    at(10, true);
    otc_key_force_off(&k);
    CHECK(!otc_key_talk(&k));
    at(100, true);
    CHECK(!otc_key_talk(&k));
    at(100, false);
    at(1000, true);
    CHECK(otc_key_talk(&k));

    /* On a key held in auto mode: releasing it quickly must not latch it. */
    start(OTC_KEY_AUTO, 1000);
    at(10, true);
    otc_key_force_off(&k);
    at(100, false);
    CHECK(!otc_key_talk(&k));

    /* A mode change closes the key, even one that is down at the time. */
    start(OTC_KEY_LATCH, 1000);
    tap(10);
    CHECK(otc_key_talk(&k));
    otc_key_set_mode(&k, OTC_KEY_MOMENTARY);
    CHECK(!otc_key_talk(&k));
    start(OTC_KEY_MOMENTARY, 1000);
    at(10, true);
    otc_key_set_mode(&k, OTC_KEY_AUTO);
    CHECK(!otc_key_talk(&k));
    at(100, false);
    CHECK(!otc_key_talk(&k));
    at(1000, true);
    CHECK(otc_key_talk(&k));

    /* A key with no channel does nothing. */
    start(OTC_KEY_OFF, 1000);
    tap(10);
    tap(100);
    CHECK(!otc_key_talk(&k));
    CHECK(!otc_key_call(&k));
}

/* The millisecond counter wraps after 49 days; nothing may misbehave across the wrap. */
static void test_time_wrap(void)
{
    start(OTC_KEY_AUTO, 0xFFFFFFFFu - 150);
    tap(10);                  /* released at wrap - 40 */
    CHECK(otc_key_talk(&k));
    at(200, true);            /* pressed after the wrap, 200 ms later: a double-tap */
    CHECK(now < 1000);
    CHECK(otc_key_call(&k));
    at(100, false);
    CHECK(!otc_key_talk(&k));
    at(900, false);
    CHECK(!otc_key_call(&k));
}

int main(void)
{
    test_momentary();
    test_latch();
    test_auto();
    test_double_tap();
    test_force_and_mode();
    test_time_wrap();
    return TEST_RESULT();
}

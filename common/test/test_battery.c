#include "otc/battery.h"
#include "otc_test.h"

static otc_battery_guard_t g;
static uint32_t now;

/* Readings every 2 s, as the UI task takes them, for `ms`; true if it said "switch off". */
static bool feed(uint16_t mv, bool usb, uint32_t ms)
{
    bool off = false;
    for (uint32_t t = 0; t < ms; t += 2000) {
        now += 2000;
        off = otc_battery_guard_update(&g, mv, usb, now);
    }
    return off;
}

/* Below the threshold for 10 s without a break: off, and it stays decided. */
static void test_empty(void)
{
    otc_battery_guard_init(&g, 3300, OTC_BATTERY_HOLD_MS);
    now = 1000;
    CHECK(!feed(3700, false, 60000));
    CHECK(!feed(3290, false, 8000)); /* first low reading starts the clock: 4 readings, 6 s */
    CHECK(feed(3290, false, 6000));
    CHECK(feed(3400, false, 2000)); /* a recovered reading does not undo it */
}

/* Transmit bursts: dips below the threshold that do not last are not an empty cell. */
static void test_dips(void)
{
    otc_battery_guard_init(&g, 3300, OTC_BATTERY_HOLD_MS);
    now = 0;
    for (int i = 0; i < 100; i++) {
        CHECK(!feed(3250, false, 8000));
        CHECK(!feed(3320, false, 2000)); /* one good reading starts the count again */
    }
}

/* On USB it never switches off, however low; unplugged, the count starts afresh. */
static void test_usb(void)
{
    otc_battery_guard_init(&g, 3300, OTC_BATTERY_HOLD_MS);
    now = 0;
    CHECK(!feed(3000, true, 600000));
    CHECK(!feed(3000, false, 8000));
    CHECK(!feed(3000, true, 2000));
    CHECK(!feed(3000, false, 8000));
    CHECK(feed(3000, false, 4000));
}

/* A reading no running cell could give is a gauge fault, not an empty battery. */
static void test_faulty_gauge(void)
{
    otc_battery_guard_init(&g, 3300, OTC_BATTERY_HOLD_MS);
    now = 0;
    CHECK(!feed(0, false, 600000));
    CHECK(!feed(OTC_BATTERY_MV_MIN - 1, false, 600000));
    CHECK(feed(OTC_BATTERY_MV_MIN, false, 12000));
}

/* The threshold is a setting and may change between readings; the clock wraps. */
static void test_setting_and_wrap(void)
{
    otc_battery_guard_init(&g, 3300, OTC_BATTERY_HOLD_MS);
    now = 0xffffffffu - 5000u;
    CHECK(!feed(3350, false, 30000));
    g.off_mv = 3400; /* raised: 3350 is now low */
    CHECK(!feed(3350, false, 8000));
    CHECK(feed(3350, false, 4000));
}

int main(void)
{
    test_empty();
    test_dips();
    test_usb();
    test_faulty_gauge();
    test_setting_and_wrap();
    return TEST_RESULT();
}

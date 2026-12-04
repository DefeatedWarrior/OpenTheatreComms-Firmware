/*
 * The battery guard: tells a pack running on its cell when to switch itself off, cleanly and
 * before the cell's protection cuts the power under it (which loses unsaved settings, and on
 * the way down browns out the regulator, the radio and the codec).
 *
 * Fed each fuel-gauge reading. The cell must stay below the threshold for a while without a
 * break, because the radio's transmit bursts pull its voltage down for moments. On USB power
 * it never switches off. A reading below OTC_BATTERY_MV_MIN cannot come from a cell that is
 * still running the pack, so it is taken as a gauge fault and ignored: a faulty part must
 * never switch a pack off mid-show.
 *
 * Portable C11, no heap, tested on the Mac (common/test/test_battery.c).
 */
#ifndef OTC_BATTERY_H
#define OTC_BATTERY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_BATTERY_MV_MIN 2500u        /* below this a reading is a gauge fault */
#define OTC_BATTERY_HOLD_MS 10000u      /* low this long, every reading, before switching off */
#define OTC_BATTERY_OFF_MV_DEFAULT 3300u

typedef struct {
    uint16_t off_mv;      /* switch off below this (a stored setting; may change at any time) */
    uint32_t hold_ms;
    bool low;             /* every reading since low_since_ms was below off_mv */
    uint32_t low_since_ms;
    bool empty;           /* decided: switch off */
} otc_battery_guard_t;

void otc_battery_guard_init(otc_battery_guard_t *g, uint16_t off_mv, uint32_t hold_ms);

/* One gauge reading. True once it is time to switch off, and from then on. */
bool otc_battery_guard_update(otc_battery_guard_t *g, uint16_t cell_mv, bool usb, uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* OTC_BATTERY_H */

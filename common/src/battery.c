#include "otc/battery.h"

#include <string.h>

void otc_battery_guard_init(otc_battery_guard_t *g, uint16_t off_mv, uint32_t hold_ms)
{
    memset(g, 0, sizeof *g);
    g->off_mv = off_mv;
    g->hold_ms = hold_ms;
}

bool otc_battery_guard_update(otc_battery_guard_t *g, uint16_t cell_mv, bool usb, uint32_t now_ms)
{
    if (g->empty) {
        return true;
    }
    if (usb || cell_mv < OTC_BATTERY_MV_MIN) {
        g->low = false; /* powered from USB, or a reading not to be trusted: start again */
        return false;
    }
    if (cell_mv >= g->off_mv) {
        g->low = false;
        return false;
    }
    if (!g->low) {
        g->low = true;
        g->low_since_ms = now_ms;
    }
    g->empty = now_ms - g->low_since_ms >= g->hold_ms;
    return g->empty;
}

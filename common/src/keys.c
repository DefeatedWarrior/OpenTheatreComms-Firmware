#include "otc/keys.h"

#include <string.h>

void otc_key_init(otc_key_t *k, otc_key_mode_t mode)
{
    memset(k, 0, sizeof *k);
    k->mode = mode;
}

void otc_key_set_mode(otc_key_t *k, otc_key_mode_t mode)
{
    bool pressed = k->pressed;
    otc_key_init(k, mode);
    /* A key that is down while its mode changes does nothing until it is released. */
    k->pressed = pressed;
    k->forced_off = pressed;
}

void otc_key_force_off(otc_key_t *k)
{
    k->latched = false;
    k->forced_off = k->pressed;
}

static void on_press(otc_key_t *k, const otc_key_timing_t *t, uint32_t now_ms)
{
    k->press_is_call = k->last_was_tap && (uint32_t)(now_ms - k->release_ms) <= t->double_ms;
    if (k->press_is_call) {
        k->call = true;
        k->call_start_ms = now_ms;
    }
    k->latched_at_press = k->latched;
    if (k->mode == OTC_KEY_LATCH) {
        k->latched = !k->latched;
    }
    k->press_ms = now_ms;
}

static void on_release(otc_key_t *k, const otc_key_timing_t *t, uint32_t now_ms)
{
    bool tap = (uint32_t)(now_ms - k->press_ms) < t->hold_ms;
    if (k->mode == OTC_KEY_AUTO) {
        /* A tap on a closed key latches it. Anything else ends with the key closed. */
        k->latched = tap && !k->latched_at_press && !k->forced_off;
    }
    /* The second tap of a double-tap does not start another double-tap. */
    k->last_was_tap = tap && !k->press_is_call;
    k->press_is_call = false;
    k->forced_off = false;
    k->release_ms = now_ms;
}

void otc_key_update(otc_key_t *k, const otc_key_timing_t *t, bool pressed, uint32_t now_ms)
{
    if (k->mode == OTC_KEY_OFF) {
        k->pressed = pressed;
        return;
    }
    if (pressed && !k->pressed) {
        k->pressed = true;
        on_press(k, t, now_ms);
    } else if (!pressed && k->pressed) {
        k->pressed = false;
        on_release(k, t, now_ms);
    }
    /* A call ends once the second press is released and the minimum time has passed. */
    if (k->call && !k->press_is_call && (uint32_t)(now_ms - k->call_start_ms) >= t->call_min_ms) {
        k->call = false;
    }
}

bool otc_key_talk(const otc_key_t *k)
{
    if (k->forced_off) {
        return false;
    }
    switch (k->mode) {
    case OTC_KEY_LATCH:
        return k->latched;
    case OTC_KEY_MOMENTARY:
        return k->pressed;
    case OTC_KEY_AUTO:
        return k->pressed || k->latched;
    default:
        return false;
    }
}

bool otc_key_call(const otc_key_t *k)
{
    return k->mode != OTC_KEY_OFF && k->call;
}

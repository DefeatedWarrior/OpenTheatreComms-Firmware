/*
 * Talk key behaviour, shared by the beltpack's four keys and the base station's four keys.
 *
 *   latching   each press toggles talk
 *   momentary  talk while held
 *   auto       a tap latches, a hold is momentary, any press on a latched key unlatches it
 *
 * A double-tap sends a call on that key. The call lasts while the second press is held and
 * for at least call_min_ms, so a quick double-tap is still seen.
 *
 * Time is a free-running millisecond counter; wrap-around is handled.
 */
#ifndef OTC_KEYS_H
#define OTC_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OTC_KEY_LATCH = 0,
    OTC_KEY_MOMENTARY = 1,
    OTC_KEY_AUTO = 2,
    OTC_KEY_OFF = 3, /* key does nothing (no channel assigned) */
} otc_key_mode_t;

/* Thresholds. All are settings. */
typedef struct {
    uint16_t hold_ms;     /* a press shorter than this is a tap */
    uint16_t double_ms;   /* a second press within this of a tap's release is a double-tap */
    uint16_t call_min_ms; /* shortest call signal */
} otc_key_timing_t;

#define OTC_KEY_TIMING_DEFAULT {400, 350, 1000}

typedef struct {
    otc_key_mode_t mode;
    bool pressed;
    bool latched;
    bool latched_at_press;
    bool last_was_tap;
    bool press_is_call; /* the current press is the second tap of a double-tap */
    bool forced_off;    /* closed by otc_key_force_off() or a mode change until released */
    bool call;
    uint32_t press_ms;
    uint32_t release_ms;
    uint32_t call_start_ms;
} otc_key_t;

void otc_key_init(otc_key_t *k, otc_key_mode_t mode);

/* Change mode. Closes the key and cancels any call. */
void otc_key_set_mode(otc_key_t *k, otc_key_mode_t mode);

/* Feed the debounced key state. Call on every change, and at least once per frame so call
 * signals time out. */
void otc_key_update(otc_key_t *k, const otc_key_timing_t *t, bool pressed, uint32_t now_ms);

/* Close the key regardless of latch state (remote "all mics off"). A held momentary key
 * stays closed until it is released and pressed again. */
void otc_key_force_off(otc_key_t *k);

bool otc_key_talk(const otc_key_t *k);
bool otc_key_call(const otc_key_t *k);

#ifdef __cplusplus
}
#endif

#endif /* OTC_KEYS_H */

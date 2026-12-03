/*
 * The beltpack's user interface: talk keys, dials, buttons, menu, lights, motor and the OLED
 * screens. Pure logic with no hardware calls, so it runs and is tested on the Mac; the
 * beltpack's UI task feeds it the raw inputs every 20 ms and carries out what it asks.
 *
 *   Talk keys    latching, momentary or auto (keys.h); a double-tap calls.
 *   Dials        each sets the listen level of the last-used of its two keys (left: keys 1-2,
 *                right: keys 3-4). Turned while Menu is held: the master earpiece volume.
 *   Function     held: talk back to the last caller (Reply).
 *   Menu         tapped: open or close the menu. In the menu a dial moves, Function picks
 *                or confirms, Back goes back a step.
 *   Back         leave the menu; outside it, clear the caller.
 *
 * The talk keys always work, menu open or not: the menu never blocks talking.
 * No heap; one otc_ui_t holds everything.
 */
#ifndef OTC_UI_H
#define OTC_UI_H

#include <stdbool.h>
#include <stdint.h>

#include "otc/drv/gfx.h"
#include "otc/keys.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_UI_KEYS 4
#define OTC_UI_LEVEL_MAX 15 /* listen levels 0 (off) .. 15 (full), as in the mixer */
#define OTC_UI_LABEL_MAX 5  /* characters of a key label that fit its column */
#define OTC_UI_TICK_MS 20

/* Timings, ms. */
#define OTC_UI_TAP_MS 600            /* Menu released sooner than this, with no turn, is a tap */
#define OTC_UI_OVERLAY_MS 1500       /* a level or volume change stays on screen this long */
#define OTC_UI_MENU_IDLE_MS 20000    /* the menu closes after this long untouched */
#define OTC_UI_CALL_SHOWN_MS 10000   /* the caller stays on screen this long after a call */
#define OTC_UI_FLASH_MS 250          /* half period of a flashing light */
#define OTC_UI_BUZZ_ON_MS 150        /* an incoming call: three 150 ms buzzes, 100 ms apart */
#define OTC_UI_BUZZ_PERIOD_MS 250
#define OTC_UI_BUZZ_MS 650
#define OTC_UI_LOW_BATTERY_PCT 15
#define OTC_UI_ITEMS 6               /* menu entries */
#define OTC_UI_MENU_ROWS 6           /* entries on screen at once */

/* Lights, in this order (the UI task maps them to the LED driver's outputs). */
enum { OTC_UI_LED_KEY1, OTC_UI_LED_KEY2, OTC_UI_LED_KEY3, OTC_UI_LED_KEY4, OTC_UI_LED_LINK, OTC_UI_LED_BATTERY,
       OTC_UI_LEDS };

/* Settings the UI shows and changes. The pack stores them and applies them. */
typedef enum {
    OTC_UI_SET_VOLUME,   /* earpiece, dB */
    OTC_UI_SET_LEVEL1,   /* listen level of key 1 .. 4 */
    OTC_UI_SET_LEVEL2,
    OTC_UI_SET_LEVEL3,
    OTC_UI_SET_LEVEL4,
    OTC_UI_SET_SIDETONE, /* 0 off, 1..8 */
    OTC_UI_SET_HEADSET,  /* 0 by jack sense, 1 XLR, 2 3.5 mm */
    OTC_UI_SET_BOOST,    /* mic boost of the headset in use, dB */
    OTC_UI_SET_BRIGHT,   /* screen and lights, 1..8 */
    OTC_UI_SET_COUNT
} otc_ui_setting_t;

typedef struct {
    int32_t value[OTC_UI_SET_COUNT];
    int32_t min[OTC_UI_SET_COUNT], max[OTC_UI_SET_COUNT];
} otc_ui_settings_t;

typedef enum {
    OTC_UI_LINK_NO_RADIO, /* the radio chip is not working */
    OTC_UI_LINK_SEARCHING,
    OTC_UI_LINK_JOINING,
    OTC_UI_LINK_CONNECTED,
} otc_ui_link_t;

/* What the rest of the pack reports, refreshed every tick. */
typedef struct {
    otc_ui_link_t link;
    uint8_t pack_id, cell_id;
    uint8_t signal;      /* 0..4 bars */
    int8_t battery_pct;  /* -1: unknown (no gauge or no cell) */
    bool charging, charged, usb;
    bool called;         /* the base says someone is calling this pack */
    uint8_t caller_id;   /* pack ID of the caller or the last talker on Reply, 0 if none */
    uint8_t call_keys;   /* keys to flash for that call (bit n = key n+1) */
    uint8_t activity;    /* someone is talking on key n+1's channel */
    bool jack;           /* the 3.5 mm headset is in use (else XLR) */
} otc_ui_status_t;

/* Raw inputs for one tick. Keys and buttons already debounced. */
typedef struct {
    bool key[OTC_UI_KEYS];
    bool back, func, menu;
    int8_t dial[2]; /* clicks since the last tick, positive = clockwise */
} otc_ui_input_t;

typedef struct {
    uint8_t r, g, b;
} otc_ui_rgb_t;

/* What the UI wants this tick. */
typedef struct {
    uint8_t talk_mask; /* keys talking (bit n = key n+1) */
    uint8_t call_mask; /* keys calling */
    bool reply;        /* talking to the last caller */
    otc_ui_rgb_t led[OTC_UI_LEDS];
    bool motor;
    uint32_t changed;  /* settings changed this tick (bit n = otc_ui_setting_t n): store and apply */
} otc_ui_out_t;

typedef enum { OTC_UI_HOME, OTC_UI_MENU, OTC_UI_EDIT } otc_ui_screen_t;

typedef struct {
    otc_ui_settings_t set;
    otc_key_t keys[OTC_UI_KEYS];
    otc_key_timing_t timing;
    char label[OTC_UI_KEYS][OTC_UI_LABEL_MAX + 1];
    uint32_t now_ms;
    otc_ui_input_t last_in;
    otc_ui_status_t st;
    /* dials */
    uint8_t selected[2];    /* key each dial sets: 0 or 1 (left), 2 or 3 (right) */
    uint32_t level_shown_until;
    int8_t level_key;       /* key whose level is shown big, -1 none */
    /* Menu button */
    bool menu_used_for_volume;
    uint32_t menu_down_ms;
    uint32_t volume_shown_until;
    /* menu */
    otc_ui_screen_t screen;
    uint8_t menu_pos, menu_top;
    uint32_t menu_idle_since;
    /* calls */
    uint8_t last_caller;
    bool was_called;
    uint32_t call_seen_ms;  /* when the current or last incoming call started */
    bool call_shown;
    uint32_t motor_until, motor_start;
    /* this tick's outputs, for drawing */
    uint8_t talk_mask, call_mask;
    bool replying;
} otc_ui_t;

/* Start with these settings (values within their limits) and every key in `mode`. */
void otc_ui_init(otc_ui_t *ui, const otc_ui_settings_t *set, otc_key_mode_t mode, uint32_t now_ms);

/* A key's label (from its key profile; "CH 1" .. "CH 4" until one arrives) and mode. */
void otc_ui_set_key(otc_ui_t *ui, uint8_t key, const char *label, otc_key_mode_t mode);

/* A setting changed elsewhere (the console, or the headset swapped so Mic boost now means
 * the other one). Clamped to its limits; not reported back as a change. */
void otc_ui_set_value(otc_ui_t *ui, otc_ui_setting_t which, int32_t value);

/* One tick: inputs and status in, wishes out. */
void otc_ui_tick(otc_ui_t *ui, const otc_ui_input_t *in, const otc_ui_status_t *st, uint32_t now_ms,
                 otc_ui_out_t *out);

/* Draw the current screen. */
void otc_ui_draw(const otc_ui_t *ui, otc_fb_t *fb);

#ifdef __cplusplus
}
#endif

#endif /* OTC_UI_H */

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
 *   Back + Menu  held together for a second: lock or unlock the dials, Menu and Back.
 *
 * The talk keys (and Reply) always work, menu open or locked: nothing here blocks talking.
 * Left alone for the "dim after" time, the screen and the ready lights dim; anything wakes
 * them.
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
#define OTC_UI_NAME_MAX 10  /* characters of the pack's name shown in the status bar */
#define OTC_UI_VERSION_MAX 15
#define OTC_UI_TICK_MS 20

/* Timings, ms. */
/* The buttons keep the names printed on the case; what they do (otc_ui_input_t):
 * Menu opens the menu and, inside it, goes back a step; Back picks (held: confirms); Fn = Shift. */
#define OTC_UI_REPLY_MS 300          /* Fn held alone this long starts Reply, so a Shift combo never does */
#define OTC_UI_OVERLAY_MS 1500       /* a level or volume change stays on screen this long */
#define OTC_UI_MENU_IDLE_MS 20000    /* the menu closes after this long untouched */
#define OTC_UI_CALL_SHOWN_MS 10000   /* the caller stays on screen this long after a call */
#define OTC_UI_FLASH_MS 250          /* half period of a flashing light */
#define OTC_UI_BUZZ_ON_MS 150        /* an incoming call: three 150 ms buzzes, 100 ms apart */
#define OTC_UI_BUZZ_PERIOD_MS 250
#define OTC_UI_BUZZ_MS 650
#define OTC_UI_LOW_BATTERY_PCT 15
#define OTC_UI_ITEMS 14              /* menu entries */
#define OTC_UI_MENU_ROWS 6           /* entries on screen at once */
#define OTC_UI_LOCK_MS 1000          /* Fn and Menu held together this long: lock or unlock */
#define OTC_UI_NOTICE_MS 2000        /* a notice ("Locked") stays this long */
#define OTC_UI_SPLASH_MS 1500        /* the start-up screen */
#define OTC_UI_DIM_STEP_MS 10000     /* the dim setting counts in these */
#define OTC_UI_TALK_OFF_BUZZ_MS 300
#define OTC_UI_POPUP_MS 1500         /* "TALK CH 3" in big letters when talk, a call or Reply starts */
#define OTC_UI_CONFIRM_MS 2000       /* Back (OK) held this long on a confirm page (setup, factory reset) */
#define OTC_UI_GAME_HOLD_MS 2000     /* Fn and Back held together this long on Info: the hidden game */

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
    OTC_UI_SET_DIM,      /* dim after this many 10 s untouched, 0 = never */
    OTC_UI_SET_MODE1,    /* key 1 .. 4 mode, an otc_key_mode_t */
    OTC_UI_SET_MODE2,
    OTC_UI_SET_MODE3,
    OTC_UI_SET_MODE4,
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
    int16_t hours_left;  /* battery time left at the present drain, -1 unknown */
    uint8_t talker[OTC_UI_KEYS]; /* pack talking on each key's channel, 0 unknown */
    char name[OTC_UI_NAME_MAX + 1]; /* this pack's name from the base, "" for none */
} otc_ui_status_t;

/* Raw inputs for one tick. Keys and buttons already debounced. */
typedef struct {
    bool key[OTC_UI_KEYS];
    bool back, func, menu; /* by their printed names: Menu opens the menu and goes back, Back picks, Fn = Shift */
    int8_t dial[2]; /* clicks since the last tick, positive = clockwise */
} otc_ui_input_t;

typedef struct {
    uint8_t r, g, b;
} otc_ui_rgb_t;

/* What the UI wants this tick. */
/* What the menu's confirm pages ask for. */
typedef enum {
    OTC_UI_ACTION_NONE,
    OTC_UI_ACTION_SETUP,         /* restart into setup mode (Wi-Fi hotspot and set-up pages) */
    OTC_UI_ACTION_FACTORY_RESET, /* erase settings and pairing, then restart */
    OTC_UI_ACTION_PAIR,          /* "Pair to base": the UI task runs the pairing screens (ui_pair.h) */
    OTC_UI_ACTION_WELCOME_SKIP,  /* the first-run screen was left with Skip: do not show it again */
} otc_ui_action_t;

typedef struct {
    uint8_t talk_mask; /* keys talking (bit n = key n+1) */
    uint8_t call_mask; /* keys calling */
    bool reply;        /* talking to the last caller */
    otc_ui_rgb_t led[OTC_UI_LEDS];
    bool motor;
    bool dim;          /* nothing has happened for the dim time: dim the screen */
    uint32_t changed;  /* settings changed this tick (bit n = otc_ui_setting_t n): store and apply */
    otc_ui_action_t action; /* chosen this tick: the UI task carries it out */
} otc_ui_out_t;

typedef enum { OTC_UI_HOME, OTC_UI_MENU, OTC_UI_EDIT, OTC_UI_GAME, OTC_UI_WELCOME } otc_ui_screen_t;

#define OTC_UI_WELCOME_CHOICES 3 /* Pair to base, Web setup, Skip */

/* The hidden game (ui_game.c), "Cable Run": steer a cable round the stage with the dials,
 * collecting rolls of gaffer tape; it grows with each and speeds up. A grid game, so the
 * screen's 10 frames a second is plenty. */
#define OTC_UI_GAME_COLS 31
#define OTC_UI_GAME_ROWS 13
#define OTC_UI_GAME_CELLS (OTC_UI_GAME_COLS * OTC_UI_GAME_ROWS)
typedef enum { OTC_UI_GAME_READY, OTC_UI_GAME_RUN, OTC_UI_GAME_OVER } otc_ui_game_state_t;
typedef struct {
    otc_ui_game_state_t state;
    uint16_t body[OTC_UI_GAME_CELLS]; /* cells (row * COLS + col), a ring: head at body[head] */
    uint16_t head, length;
    uint8_t dir;          /* 0 right, 1 down, 2 left, 3 up */
    int8_t turns[2];      /* turns waiting for the next step: +1 right, -1 left, 0 none */
    uint16_t food;        /* the tape roll's cell */
    uint32_t next_step_ms;
    uint32_t rng;
    uint32_t score, best; /* rolls collected; best is kept until power-off */
    uint32_t over_ms;     /* when the run ended */
} otc_ui_game_t;

typedef struct {
    otc_ui_settings_t set;
    otc_key_t keys[OTC_UI_KEYS];
    otc_key_timing_t timing;
    char label[OTC_UI_KEYS][OTC_UI_LABEL_MAX + 1];
    uint8_t talk_keys, listen_keys; /* from the key profiles: keys that may talk, keys that listen */
    uint32_t now_ms;
    otc_ui_input_t last_in;
    otc_ui_status_t st;
    /* dials */
    uint8_t selected[2];    /* key each dial sets: 0 or 1 (left), 2 or 3 (right) */
    uint32_t level_shown_until;
    int8_t level_key;       /* key whose level is shown big, -1 none */
    /* Fn (Shift) */
    bool shift_used;        /* Fn went with another control this press: it is not Reply */
    uint32_t shift_down_ms;
    uint32_t volume_shown_until;
    /* menu */
    otc_ui_screen_t screen;
    uint8_t menu_pos, menu_top;
    /* calls */
    uint8_t last_caller;
    bool was_called;
    uint32_t call_seen_ms;  /* when the current or last incoming call started */
    bool call_shown;
    uint32_t motor_until, motor_start;
    /* this tick's outputs, for drawing */
    uint8_t talk_mask, call_mask;
    bool replying;
    uint32_t popup_until;   /* the big talk banner shows until then */
    /* lock */
    bool locked, lock_combo_done;
    uint32_t lock_combo_ms;
    /* notices, dimming, start-up */
    char notice[22];
    uint32_t notice_until;
    uint32_t active_ms;     /* the last time anything happened */
    bool dim;
    uint32_t splash_until;
    char version[OTC_UI_VERSION_MAX + 1];
    bool ok_armed;          /* Back (OK) pressed on a confirm page, held since ok_down_ms */
    uint32_t ok_down_ms;
    bool game_armed;        /* Fn and Back held together on Info since game_down_ms */
    uint32_t game_down_ms;
    otc_ui_game_t game;
    uint8_t welcome_pos;    /* the choice under the cursor on the first-run screen */
    otc_ui_action_t action; /* confirmed, waiting to go out */
} otc_ui_t;

/* Start with these settings (clamped to their limits; key modes come from them). The start-up
 * screen shows `version` for OTC_UI_SPLASH_MS. */
void otc_ui_init(otc_ui_t *ui, const otc_ui_settings_t *set, const char *version, uint32_t now_ms);

/* A key's label ("CH 1" .. "CH 4" until a key profile gives another). */
void otc_ui_set_key_label(otc_ui_t *ui, uint8_t key, const char *label);

/* A key's profile, from the base (until one comes, key n talks and listens on channel n-1):
 * the channel it is on (0..15) and whether it talks and listens there. Its label becomes
 * "CH 1" .. "CH 16". A key that only listens shows its level but neither talks nor calls
 * ("Listen only" when pressed); one that only talks shows no level, and its dial passes it
 * by; one that does neither has no channel: blank, dark, and pressing it does nothing. */
void otc_ui_set_key_profile(otc_ui_t *ui, uint8_t key, uint8_t channel, bool talk, bool listen);

/* The base switched talk keys off ("all talk off"; bit n = key n+1): close them, buzz, and
 * say so. */
void otc_ui_talk_off(otc_ui_t *ui, uint8_t keys);

/* Say something on screen for OTC_UI_NOTICE_MS ("Battery empty"); it also wakes a dim screen. */
void otc_ui_notice(otc_ui_t *ui, const char *text);

/* A setting changed elsewhere (the console, or the headset swapped so Mic boost now means
 * the other one). Clamped to its limits; not reported back as a change. */
void otc_ui_set_value(otc_ui_t *ui, otc_ui_setting_t which, int32_t value);

/* One tick: inputs and status in, wishes out. */
void otc_ui_tick(otc_ui_t *ui, const otc_ui_input_t *in, const otc_ui_status_t *st, uint32_t now_ms,
                 otc_ui_out_t *out);

/* The first-run screen (a new or factory-reset pack that is not paired): Pair to base, Web
 * setup or Skip, picked with a dial and Back. Its choice comes out as the PAIR, SETUP or
 * WELCOME_SKIP action, and it does not close by itself. */
void otc_ui_welcome(otc_ui_t *ui);

/* Draw the current screen. */
void otc_ui_draw(const otc_ui_t *ui, otc_fb_t *fb);

#ifdef __cplusplus
}
#endif

#endif /* OTC_UI_H */

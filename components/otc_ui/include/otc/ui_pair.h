/*
 * The "Pair to base" screens (docs/OPERATING.md, "Pairing a pack"): looking for a base in
 * pairing mode, the 4-digit code to compare with the base's, hold Enter to accept, and how it
 * ended. Pure logic and drawing, tested on the Mac; the UI task does the radio and the
 * sums and tells it what happened.
 *
 *   Searching   until the radio finds a base in pairing mode and its answer arrives
 *               (otc_ui_pair_found). Menu cancels; gives up after OTC_UI_PAIR_SEARCH_MS.
 *   Confirm     "Code 1234": the same code must be on the base. Enter held 2 s accepts, Menu
 *               refuses; left alone for OTC_UI_PAIR_CONFIRM_MS it is refused.
 *   Done / Failed  says so for a moment (or until Menu), then back to the show.
 */
#ifndef OTC_UI_PAIR_H
#define OTC_UI_PAIR_H

#include <stdbool.h>
#include <stdint.h>

#include "otc/drv/gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_UI_PAIR_SEARCH_MS 120000u  /* no base found in this long: give up */
#define OTC_UI_PAIR_CONFIRM_MS 60000u  /* the code left unanswered this long: refused */
#define OTC_UI_PAIR_HOLD_MS 2000u      /* Enter held this long accepts */
#define OTC_UI_PAIR_DONE_MS 2500u      /* "Paired" or the failure stays this long */
#define OTC_UI_PAIR_NAME_MAX 12

typedef enum {
    OTC_UI_PAIR_SEARCHING,
    OTC_UI_PAIR_CONFIRM,
    OTC_UI_PAIR_DONE,
    OTC_UI_PAIR_FAILED,
} otc_ui_pair_state_t;

/* What the UI task should do after a tick. */
typedef enum {
    OTC_UI_PAIR_NOTHING,
    OTC_UI_PAIR_ACCEPT, /* the person confirmed the code: store the network, then otc_ui_pair_done */
    OTC_UI_PAIR_CANCEL, /* stop pairing, keep the old network (the screen says why) */
    OTC_UI_PAIR_EXIT,   /* back to the show's screens */
} otc_ui_pair_do_t;

typedef struct {
    otc_ui_pair_state_t state;
    uint32_t since_ms;  /* when this state began */
    char base[OTC_UI_PAIR_NAME_MAX + 1]; /* the base's name, once one is heard */
    uint16_t code;
    char why[22];       /* Failed: what went wrong */
    bool cancel_was, accept_was, accept_armed;
    uint32_t accept_down_ms;
    uint32_t now_ms;
} otc_ui_pair_t;

void otc_ui_pair_start(otc_ui_pair_t *p, uint32_t now_ms);
/* A base in pairing mode was heard ("" until one is). */
void otc_ui_pair_seen(otc_ui_pair_t *p, const char *base);
/* Its answer checked out: show the code. */
void otc_ui_pair_found(otc_ui_pair_t *p, uint16_t code, uint32_t now_ms);
/* The new network is stored, or something went wrong. */
void otc_ui_pair_done(otc_ui_pair_t *p, uint32_t now_ms);
void otc_ui_pair_fail(otc_ui_pair_t *p, const char *why, uint32_t now_ms);

/* One tick: `cancel` is the Menu button, `accept` the Enter button (held to accept). */
otc_ui_pair_do_t otc_ui_pair_tick(otc_ui_pair_t *p, bool cancel, bool accept, uint32_t now_ms);

void otc_ui_draw_pair(const otc_ui_pair_t *p, otc_fb_t *fb);

#ifdef __cplusplus
}
#endif

#endif /* OTC_UI_PAIR_H */

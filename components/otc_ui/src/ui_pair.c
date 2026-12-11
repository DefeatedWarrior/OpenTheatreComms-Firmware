#include "otc/ui_pair.h"

#include <stdio.h>
#include <string.h>

static void enter(otc_ui_pair_t *p, otc_ui_pair_state_t s, uint32_t now_ms)
{
    p->state = s;
    p->since_ms = now_ms;
    p->accept_armed = false;
}

void otc_ui_pair_start(otc_ui_pair_t *p, uint32_t now_ms)
{
    memset(p, 0, sizeof *p);
    /* Buttons count as held: the Fn press that chose "Pair to base" must not confirm anything. */
    p->cancel_was = p->accept_was = true;
    p->now_ms = now_ms;
    enter(p, OTC_UI_PAIR_SEARCHING, now_ms);
}

void otc_ui_pair_seen(otc_ui_pair_t *p, const char *base)
{
    snprintf(p->base, sizeof p->base, "%s", base ? base : "");
}

void otc_ui_pair_found(otc_ui_pair_t *p, uint16_t code, uint32_t now_ms)
{
    p->code = code;
    enter(p, OTC_UI_PAIR_CONFIRM, now_ms);
}

void otc_ui_pair_done(otc_ui_pair_t *p, uint32_t now_ms)
{
    enter(p, OTC_UI_PAIR_DONE, now_ms);
}

void otc_ui_pair_fail(otc_ui_pair_t *p, const char *why, uint32_t now_ms)
{
    snprintf(p->why, sizeof p->why, "%s", why);
    enter(p, OTC_UI_PAIR_FAILED, now_ms);
}

otc_ui_pair_do_t otc_ui_pair_tick(otc_ui_pair_t *p, bool cancel, bool accept, uint32_t now_ms)
{
    bool cancel_pressed = cancel && !p->cancel_was, accept_pressed = accept && !p->accept_was;
    p->cancel_was = cancel;
    p->accept_was = accept;
    p->now_ms = now_ms;
    uint32_t in_state = now_ms - p->since_ms;
    switch (p->state) {
    case OTC_UI_PAIR_SEARCHING:
        if (cancel_pressed) {
            otc_ui_pair_fail(p, "Cancelled", now_ms);
            return OTC_UI_PAIR_CANCEL;
        }
        if (in_state >= OTC_UI_PAIR_SEARCH_MS) {
            otc_ui_pair_fail(p, "No base found", now_ms);
            return OTC_UI_PAIR_CANCEL;
        }
        return OTC_UI_PAIR_NOTHING;
    case OTC_UI_PAIR_CONFIRM:
        if (cancel_pressed) {
            otc_ui_pair_fail(p, "Not paired", now_ms);
            return OTC_UI_PAIR_CANCEL;
        }
        if (accept_pressed) {
            p->accept_armed = true;
            p->accept_down_ms = now_ms;
        } else if (!accept) {
            p->accept_armed = false;
        } else if (p->accept_armed && now_ms - p->accept_down_ms >= OTC_UI_PAIR_HOLD_MS) {
            p->accept_armed = false;
            return OTC_UI_PAIR_ACCEPT; /* the UI task stores it, then calls done or fail */
        }
        if (!p->accept_armed && in_state >= OTC_UI_PAIR_CONFIRM_MS) {
            otc_ui_pair_fail(p, "Timed out", now_ms);
            return OTC_UI_PAIR_CANCEL;
        }
        return OTC_UI_PAIR_NOTHING;
    case OTC_UI_PAIR_DONE:
    case OTC_UI_PAIR_FAILED:
    default:
        return cancel_pressed || in_state >= OTC_UI_PAIR_DONE_MS ? OTC_UI_PAIR_EXIT : OTC_UI_PAIR_NOTHING;
    }
}

/* --- drawing --- */

static int width(const char *s, int scale)
{
    int n = (int)strlen(s);
    return n > 0 ? (n * OTC_FONT_W - 1) * scale : 0;
}

static void centered(otc_fb_t *fb, int y, const char *s, int scale)
{
    otc_fb_text(fb, (OTC_FB_WIDTH - width(s, scale)) / 2, y, s, scale, true);
}

static void title(otc_fb_t *fb, const char *s)
{
    otc_fb_fill(fb, 0, 0, OTC_FB_WIDTH, 10, true);
    otc_fb_text(fb, 2, 1, s, 1, false);
}

void otc_ui_draw_pair(const otc_ui_pair_t *p, otc_fb_t *fb)
{
    char buf[24];
    otc_fb_clear(fb);
    title(fb, "Pair to base");
    switch (p->state) {
    case OTC_UI_PAIR_SEARCHING: {
        if (p->base[0]) {
            snprintf(buf, sizeof buf, "Found %s", p->base);
            centered(fb, 18, buf, 1);
            centered(fb, 30, "Swapping keys...", 1);
        } else {
            /* A dot that walks, so it is plainly still looking. */
            int dots = (int)((p->now_ms / 500u) % 4u);
            snprintf(buf, sizeof buf, "Searching%.*s", dots, "...");
            otc_fb_text(fb, 2, 14, buf, 1, true);
            otc_fb_text(fb, 2, 26, "Put the base into", 1, true);
            otc_fb_text(fb, 2, 35, "pairing mode.", 1, true);
        }
        otc_fb_text(fb, 2, 55, "Menu: cancel", 1, true);
        break;
    }
    case OTC_UI_PAIR_CONFIRM: {
        snprintf(buf, sizeof buf, "%s", p->base[0] ? p->base : "Base");
        centered(fb, 12, buf, 1);
        snprintf(buf, sizeof buf, "%04u", (unsigned)p->code);
        centered(fb, 22, buf, 3);
        if (p->accept_armed) {
            /* How far through the hold, as a bar across the bottom. */
            uint32_t held = p->now_ms - p->accept_down_ms;
            int w = (int)((held > OTC_UI_PAIR_HOLD_MS ? OTC_UI_PAIR_HOLD_MS : held) * (OTC_FB_WIDTH - 4) /
                          OTC_UI_PAIR_HOLD_MS);
            otc_fb_rect(fb, 1, 54, OTC_FB_WIDTH - 2, 9, true);
            otc_fb_fill(fb, 2, 55, w, 7, true);
        } else {
            otc_fb_text(fb, 2, 47, "Same on base?", 1, true);
            otc_fb_text(fb, 2, 56, "Hold Enter / Menu:no", 1, true);
        }
        break;
    }
    case OTC_UI_PAIR_DONE:
        centered(fb, 20, "Paired", 2);
        if (p->base[0]) {
            snprintf(buf, sizeof buf, "with %s", p->base);
            centered(fb, 42, buf, 1);
        }
        break;
    case OTC_UI_PAIR_FAILED:
    default:
        centered(fb, 24, p->why, 1);
        centered(fb, 40, "Pairing unchanged", 1);
        break;
    }
}

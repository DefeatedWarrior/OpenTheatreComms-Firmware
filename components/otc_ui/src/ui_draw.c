/*
 * The screens, on the 128x64 OLED:
 *
 *   Home   status bar (signal and pack number, or link state; battery), then one 32-pixel
 *          column per key: its label (shown inverted while talking), its listen level as a
 *          bar, and a mark under the key each dial sets. The bottom line shows the call,
 *          the reply, or the level being set.
 *   Volume while Menu is held and turned: the earpiece volume, big.
 *   Menu   a list with each entry's current value; Edit shows one value big.
 */
#include <stdio.h>
#include <string.h>

#include "otc/ui.h"
#include "ui_private.h"

#define W OTC_FB_WIDTH
#define COL (W / OTC_UI_KEYS)

static bool before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static int text_width(const char *s, int scale)
{
    return (int)strlen(s) * OTC_FONT_W * scale - scale; /* no spacing after the last */
}

static void text_centered(otc_fb_t *fb, int cx, int y, const char *s, int scale, bool on)
{
    otc_fb_text(fb, cx - text_width(s, scale) / 2, y, s, scale, on);
}

static void text_right(otc_fb_t *fb, int right, int y, const char *s, bool on)
{
    otc_fb_text(fb, right - text_width(s, 1), y, s, 1, on);
}

/* A horizontal bar filled `v` of the way from lo to hi. */
static void hbar(otc_fb_t *fb, int x, int y, int w, int h, int32_t v, int32_t lo, int32_t hi)
{
    otc_fb_rect(fb, x, y, w, h, true);
    int fill = hi > lo ? (int)((v - lo) * (w - 4) / (hi - lo)) : 0;
    otc_fb_fill(fb, x + 2, y + 2, fill, h - 4, true);
}

static void value_text(const otc_ui_t *ui, int which, char *buf, size_t n)
{
    int32_t v = ui->set.value[which];
    switch (which) {
    case OTC_UI_SET_VOLUME:
        snprintf(buf, n, "%d dB", (int)v);
        break;
    case OTC_UI_SET_BOOST:
        snprintf(buf, n, "%d dB", (int)v);
        break;
    case OTC_UI_SET_SIDETONE:
        if (v == 0) {
            snprintf(buf, n, "Off");
        } else {
            snprintf(buf, n, "%d", (int)v);
        }
        break;
    case OTC_UI_SET_HEADSET: {
        static const char *const names[] = {"Auto", "XLR", "3.5mm"};
        snprintf(buf, n, "%s", v >= 0 && v <= 2 ? names[v] : "?");
        break;
    }
    default:
        snprintf(buf, n, "%d", (int)v);
        break;
    }
}

static void status_bar(const otc_ui_t *ui, otc_fb_t *fb)
{
    const otc_ui_status_t *st = &ui->st;
    char buf[16];
    if (st->link == OTC_UI_LINK_CONNECTED) {
        for (int b = 0; b < 4; b++) {
            int h = 2 * (b + 1);
            if (b < st->signal) {
                otc_fb_fill(fb, b * 3, 7 - h, 2, h, true);
            } else {
                otc_fb_pixel(fb, b * 3, 6, true);
            }
        }
        snprintf(buf, sizeof buf, "P%u", (unsigned)st->pack_id);
        otc_fb_text(fb, 14, 0, buf, 1, true);
    } else {
        static const char *const names[] = {"No radio", "Searching", "Joining", ""};
        otc_fb_text(fb, 0, 0, names[st->link], 1, true);
    }
    /* Battery: an outline with a nub, filled to the charge. */
    int x = W - 14;
    otc_fb_rect(fb, x, 0, 12, 7, true);
    otc_fb_fill(fb, x + 12, 2, 2, 3, true);
    if (st->battery_pct >= 0) {
        otc_fb_fill(fb, x + 2, 2, st->battery_pct * 8 / 100, 3, true);
        snprintf(buf, sizeof buf, "%s%d%%", st->charging ? "+" : "", st->battery_pct);
    } else {
        snprintf(buf, sizeof buf, "%s", st->usb ? "USB" : "");
    }
    text_right(fb, x - 2, 0, buf, true);
}

static void home(const otc_ui_t *ui, otc_fb_t *fb)
{
    status_bar(ui, fb);
    char buf[24];

    /* Volume, big, while it is being set. */
    if (before(ui->now_ms, ui->volume_shown_until)) {
        text_centered(fb, W / 2, 12, "Volume", 1, true);
        value_text(ui, OTC_UI_SET_VOLUME, buf, sizeof buf);
        text_centered(fb, W / 2, 24, buf, 2, true);
        hbar(fb, 8, 46, W - 16, 10, ui->set.value[OTC_UI_SET_VOLUME], ui->set.min[OTC_UI_SET_VOLUME],
             ui->set.max[OTC_UI_SET_VOLUME]);
        return;
    }

    const int bar_top = 21, bar_h = 26;
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        int x = k * COL, cx = x + COL / 2;
        bool talk = ui->talk_mask & (1u << k);
        if (talk) {
            otc_fb_fill(fb, x + 1, 10, COL - 2, 9, true);
        }
        text_centered(fb, cx, 11, ui->label[k], 1, !talk);
        if (ui->keys[k].mode == OTC_KEY_OFF) {
            continue;
        }
        int32_t lvl = ui->set.value[OTC_UI_SET_LEVEL1 + k];
        int fill = (int)(lvl * (bar_h - 4) / OTC_UI_LEVEL_MAX);
        otc_fb_rect(fb, cx - 5, bar_top, 10, bar_h, true);
        if (ui->level_key == k) { /* the one being turned: a second outline */
            otc_fb_rect(fb, cx - 7, bar_top - 2, 14, bar_h + 4, true);
        }
        otc_fb_fill(fb, cx - 3, bar_top + bar_h - 2 - fill, 6, fill, true);
        if (ui->selected[k / 2] == k) {
            otc_fb_fill(fb, cx - 5, bar_top + bar_h + 3, 10, 2, true);
        }
    }

    /* Bottom line: what matters most right now. */
    buf[0] = 0;
    if (ui->level_key >= 0) {
        snprintf(buf, sizeof buf, "%s level %d", ui->label[ui->level_key],
                 (int)ui->set.value[OTC_UI_SET_LEVEL1 + ui->level_key]);
    } else if (ui->replying) {
        snprintf(buf, sizeof buf, "Reply: Pack %u", (unsigned)ui->last_caller);
    } else if (ui->call_shown && ui->last_caller) {
        snprintf(buf, sizeof buf, "Call: Pack %u", (unsigned)ui->last_caller);
    } else if (ui->call_shown) {
        snprintf(buf, sizeof buf, "Call");
    }
    bool invert = ui->replying || (ui->st.called && ui->level_key < 0);
    if (buf[0]) {
        if (invert) {
            otc_fb_fill(fb, 0, 55, W, 9, true);
        }
        text_centered(fb, W / 2, 56, buf, 1, !invert);
    }
}

static void menu(const otc_ui_t *ui, otc_fb_t *fb)
{
    otc_fb_fill(fb, 0, 0, W, 9, true);
    otc_fb_text(fb, 2, 1, "Menu", 1, false);
    char buf[16];
    for (int r = 0; r < OTC_UI_MENU_ROWS && ui->menu_top + r < OTC_UI_ITEMS; r++) {
        int i = ui->menu_top + r, y = 10 + r * 9;
        bool sel = i == ui->menu_pos;
        if (sel) {
            otc_fb_fill(fb, 0, y, W, 9, true);
        }
        otc_fb_text(fb, 2, y + 1, otc_ui_items[i].name, 1, !sel);
        if (otc_ui_items[i].setting >= 0) {
            value_text(ui, otc_ui_items[i].setting, buf, sizeof buf);
            text_right(fb, W - 2, y + 1, buf, !sel);
        }
    }
}

static void info(const otc_ui_t *ui, otc_fb_t *fb)
{
    const otc_ui_status_t *st = &ui->st;
    char buf[24];
    if (st->link == OTC_UI_LINK_CONNECTED) {
        snprintf(buf, sizeof buf, "Pack %u  Cell %u", (unsigned)st->pack_id, (unsigned)st->cell_id);
    } else {
        snprintf(buf, sizeof buf, "Not connected");
    }
    otc_fb_text(fb, 2, 12, buf, 1, true);
    snprintf(buf, sizeof buf, "Signal %u/4", (unsigned)st->signal);
    otc_fb_text(fb, 2, 22, buf, 1, true);
    if (st->battery_pct >= 0) {
        snprintf(buf, sizeof buf, "Battery %d%%%s", st->battery_pct, st->charging ? " +" : "");
    } else {
        snprintf(buf, sizeof buf, "Battery ?");
    }
    otc_fb_text(fb, 2, 32, buf, 1, true);
    snprintf(buf, sizeof buf, "Headset %s", st->jack ? "3.5mm" : "XLR");
    otc_fb_text(fb, 2, 42, buf, 1, true);
}

static void edit(const otc_ui_t *ui, otc_fb_t *fb)
{
    const otc_ui_item_t *item = &otc_ui_items[ui->menu_pos];
    otc_fb_fill(fb, 0, 0, W, 9, true);
    otc_fb_text(fb, 2, 1, item->name, 1, false);
    if (item->setting < 0) {
        info(ui, fb);
        text_centered(fb, W / 2, 56, "Back: done", 1, true);
        return;
    }
    char buf[16];
    value_text(ui, item->setting, buf, sizeof buf);
    text_centered(fb, W / 2, 16, buf, 2, true);
    if (item->setting != OTC_UI_SET_HEADSET) {
        hbar(fb, 8, 37, W - 16, 10, ui->set.value[item->setting], ui->set.min[item->setting],
             ui->set.max[item->setting]);
    }
    text_centered(fb, W / 2, 56, "Turn to set, Fn: done", 1, true);
}

void otc_ui_draw(const otc_ui_t *ui, otc_fb_t *fb)
{
    otc_fb_clear(fb);
    switch (ui->screen) {
    case OTC_UI_HOME:
        home(ui, fb);
        break;
    case OTC_UI_MENU:
        menu(ui, fb);
        break;
    case OTC_UI_EDIT:
        edit(ui, fb);
        break;
    }
}

/*
 * The screens, on the 128x64 OLED:
 *
 *   Home   status bar (signal and pack number, or link state; battery), then a tile per key,
 *          laid out as the dials pair them (keys 1-2 on the left, 3-4 on the right): its
 *          label, level and level bar, filled in while talking, a mark on the key each dial
 *          sets, a thick outline on the one being turned. The bottom line shows notices,
 *          the level being set, the call, the reply, a weak signal or who is talking.
 *          Over it, for OTC_UI_POPUP_MS when talk, a call or Reply starts (and for as long as
 *          someone is calling this pack): a banner in big letters, "TALK CH 3".
 *   Volume while Menu is held and turned: the earpiece volume, big.
 *   Menu   a list with each entry's current value; Edit shows one value big.
 *   Start  for OTC_UI_SPLASH_MS: the name and the firmware version.
 */
#include <stdio.h>
#include <string.h>

#include "otc/ui.h"
#include "ui_private.h"

#define W OTC_FB_WIDTH
#define TILES_TOP 10
#define TILE_W (W / 2 - 2)
#define TILE_H 21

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
    case OTC_UI_SET_DIM:
        if (v == 0) {
            snprintf(buf, n, "Never");
        } else {
            snprintf(buf, n, "%d s", (int)(v * (OTC_UI_DIM_STEP_MS / 1000)));
        }
        break;
    case OTC_UI_SET_MODE1:
    case OTC_UI_SET_MODE2:
    case OTC_UI_SET_MODE3:
    case OTC_UI_SET_MODE4: {
        static const char *const names[] = {"Latch", "Hold", "Auto", "Off"};
        snprintf(buf, n, "%s", v >= 0 && v <= 3 ? names[v] : "?");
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
        if (st->name[0]) {
            snprintf(buf, sizeof buf, "%.*s", OTC_UI_NAME_MAX, st->name);
        } else {
            snprintf(buf, sizeof buf, "P%u", (unsigned)st->pack_id);
        }
        otc_fb_text(fb, 14, 0, buf, 1, true);
    } else {
        static const char *const names[] = {"No radio", "Searching", "Joining", ""};
        otc_fb_text(fb, 0, 0, names[st->link], 1, true);
    }
    /* From the right: the battery, an outline with a nub filled to the charge; the charge; a USB
     * mark while on USB power; a padlock when locked. Each goes left of the one before. */
    int x = W - 14;
    otc_fb_rect(fb, x, 0, 12, 7, true);
    otc_fb_fill(fb, x + 12, 2, 2, 3, true);
    int left = x - 2;
    if (st->battery_pct >= 0) {
        otc_fb_fill(fb, x + 2, 2, st->battery_pct * 8 / 100, 3, true);
        snprintf(buf, sizeof buf, "%s%d%%", st->charging ? "+" : "", st->battery_pct);
        text_right(fb, left, 0, buf, true);
        left -= text_width(buf, 1) + 2;
    }
    if (st->usb) {
        /* The USB trident on its side, pointing right, 11 x 7. */
        static const char *const mark[7] = {".......##..", ".....####..", "#...#....#.", "###########",
                                            "#....#...#.", "......####.", "........##."};
        left -= 11;
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 11; c++) {
                if (mark[r][c] == '#') {
                    otc_fb_pixel(fb, left + c, r, true);
                }
            }
        }
        left -= 2;
    }
    if (ui->locked) {
        otc_fb_rect(fb, left - 7, 3, 7, 5, true);
        otc_fb_rect(fb, left - 6, 0, 5, 4, true);
    }
}

/* One key's tile: keys 1-2 down the left, 3-4 down the right. */
static void tile(const otc_ui_t *ui, otc_fb_t *fb, int k)
{
    const int w = TILE_W, h = TILE_H;
    int x = (k / 2) * (W / 2) + 1, y = TILES_TOP + (k % 2) * (h + 2);
    bool talk = ui->talk_mask & (1u << k), on = !talk;
    if (talk) {
        otc_fb_fill(fb, x, y, w, h, true);
    } else {
        otc_fb_rect(fb, x, y, w, h, true);
        if (ui->level_key == k) { /* the one being turned: a thick outline */
            otc_fb_rect(fb, x + 1, y + 1, w - 2, h - 2, true);
        }
    }
    if (ui->selected[k / 2] == k) { /* the dial's key: a corner triangle */
        for (int i = 0; i < 5; i++) {
            otc_fb_fill(fb, x + 2, y + 2 + i, 5 - i, 1, on);
        }
    }
    otc_fb_text(fb, x + 9, y + 3, ui->label[k], 1, on);
    /* No level for a key that does not listen (its profile) or one switched off (its mode). */
    if (!(ui->listen_keys & (1u << k)) || ui->set.value[OTC_UI_SET_MODE1 + k] == OTC_KEY_OFF) {
        return;
    }
    char n[4];
    int32_t lvl = ui->set.value[OTC_UI_SET_LEVEL1 + k];
    snprintf(n, sizeof n, "%d", (int)lvl);
    otc_fb_text(fb, x + w - 3 - text_width(n, 1), y + 3, n, 1, on);
    otc_fb_rect(fb, x + 4, y + 12, w - 8, 7, on);
    otc_fb_fill(fb, x + 6, y + 14, (int)(lvl * (w - 12) / OTC_UI_LEVEL_MAX), 3, on);
}

/* What is going on, in big letters, over the tiles. */
static void popup(const otc_ui_t *ui, otc_fb_t *fb)
{
    char buf[24];
    const otc_ui_status_t *st = &ui->st;
    buf[0] = 0;
    if (st->called) {
        if (st->caller_id) {
            snprintf(buf, sizeof buf, "P%u CALLS", (unsigned)st->caller_id);
        } else {
            snprintf(buf, sizeof buf, "CALL");
        }
    } else if (before(ui->now_ms, ui->popup_until)) {
        uint8_t keys = ui->call_mask ? ui->call_mask : ui->talk_mask;
        const char *verb = ui->call_mask ? "CALL" : "TALK";
        int n = 0, first = -1;
        for (int k = 0; k < OTC_UI_KEYS; k++) {
            if (keys & (1u << k)) {
                first = first < 0 ? k : first;
                n++;
            }
        }
        if (ui->replying) {
            snprintf(buf, sizeof buf, "REPLY P%u", (unsigned)ui->last_caller);
        } else if (n == 1) {
            snprintf(buf, sizeof buf, "%s %s", verb, ui->label[first]);
        } else if (n > 1) {
            int len = snprintf(buf, sizeof buf, "%s ", verb);
            for (int k = 0; k < OTC_UI_KEYS; k++) {
                if (keys & (1u << k)) {
                    len += snprintf(buf + len, sizeof buf - (size_t)len, "%s%d", len > 5 ? "+" : "", k + 1);
                }
            }
        }
    }
    if (!buf[0]) {
        return;
    }
    /* Ten big characters fit; anything longer falls back to normal size. */
    int scale = text_width(buf, 2) <= W - 6 ? 2 : 1;
    otc_fb_fill(fb, 0, TILES_TOP, W, 2 * TILE_H + 2, false); /* the tiles make way */
    otc_fb_fill(fb, 1, 18, W - 2, 26, true);
    text_centered(fb, W / 2, scale == 2 ? 23 : 27, buf, scale, false);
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

    for (int k = 0; k < OTC_UI_KEYS; k++) {
        tile(ui, fb, k);
    }

    /* Bottom line: what matters most right now. */
    buf[0] = 0;
    bool invert = false;
    const otc_ui_status_t *st = &ui->st;
    if (before(ui->now_ms, ui->notice_until)) {
        snprintf(buf, sizeof buf, "%s", ui->notice);
        invert = true;
    } else if (ui->level_key >= 0) {
        snprintf(buf, sizeof buf, "%s level %d", ui->label[ui->level_key],
                 (int)ui->set.value[OTC_UI_SET_LEVEL1 + ui->level_key]);
    } else if (ui->replying) {
        snprintf(buf, sizeof buf, "Reply: Pack %u", (unsigned)ui->last_caller);
    } else if (ui->call_shown && ui->last_caller) {
        snprintf(buf, sizeof buf, "Call: Pack %u", (unsigned)ui->last_caller);
    } else if (ui->call_shown) {
        snprintf(buf, sizeof buf, "Call");
    } else if (st->link == OTC_UI_LINK_CONNECTED && st->signal <= 1) {
        snprintf(buf, sizeof buf, "Weak signal");
    } else {
        /* Who is talking, on the first key with someone on it. */
        for (int k = 0; k < OTC_UI_KEYS; k++) {
            if ((st->activity & (1u << k)) && st->talker[k]) {
                snprintf(buf, sizeof buf, "P%u on %s", (unsigned)st->talker[k], ui->label[k]);
                break;
            }
        }
    }
    invert = invert || ui->replying || (st->called && ui->level_key < 0);
    if (buf[0]) {
        if (invert) {
            otc_fb_fill(fb, 0, 55, W, 9, true);
        }
        text_centered(fb, W / 2, 56, buf, 1, !invert);
    }
    popup(ui, fb);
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
    /* More above or below: a small arrow in the title bar. */
    if (ui->menu_top > 0) {
        otc_fb_text(fb, W - 20, 1, "^", 1, false);
    }
    if (ui->menu_top + OTC_UI_MENU_ROWS < OTC_UI_ITEMS) {
        otc_fb_text(fb, W - 10, 1, "v", 1, false);
    }
}

static void info(const otc_ui_t *ui, otc_fb_t *fb)
{
    const otc_ui_status_t *st = &ui->st;
    char buf[48];
    if (st->link == OTC_UI_LINK_CONNECTED) {
        snprintf(buf, sizeof buf, "%s%sPack %u Cell %u", st->name, st->name[0] ? " " : "", (unsigned)st->pack_id,
                 (unsigned)st->cell_id);
    } else {
        snprintf(buf, sizeof buf, "Not connected");
    }
    otc_fb_text(fb, 2, 11, buf, 1, true);
    snprintf(buf, sizeof buf, "Signal %u/4", (unsigned)st->signal);
    otc_fb_text(fb, 2, 20, buf, 1, true);
    if (st->battery_pct < 0) {
        snprintf(buf, sizeof buf, "Battery ?");
    } else if (st->charging) {
        snprintf(buf, sizeof buf, "Battery %d%% charging", st->battery_pct);
    } else if (st->hours_left >= 0) {
        snprintf(buf, sizeof buf, "Batt %d%%, %d h left", st->battery_pct, st->hours_left);
    } else {
        snprintf(buf, sizeof buf, "Battery %d%%", st->battery_pct);
    }
    otc_fb_text(fb, 2, 29, buf, 1, true);
    snprintf(buf, sizeof buf, "Headset %s", st->jack ? "3.5mm" : "XLR");
    otc_fb_text(fb, 2, 38, buf, 1, true);
    snprintf(buf, sizeof buf, "Firmware %s", ui->version);
    otc_fb_text(fb, 2, 47, buf, 1, true);
}

/* Setup mode or factory reset: what it does, and a bar that fills while Enter is held. */
static void confirm(const otc_ui_t *ui, otc_fb_t *fb, int page)
{
    if (page == OTC_UI_PAGE_SETUP) {
        otc_fb_text(fb, 2, 13, "Restart into setup:", 1, true);
        otc_fb_text(fb, 2, 22, "Wi-Fi and web page.", 1, true);
        otc_fb_text(fb, 2, 31, "No audio until done.", 1, true);
    } else {
        otc_fb_text(fb, 2, 13, "Erase all settings", 1, true);
        otc_fb_text(fb, 2, 22, "and the network", 1, true);
        otc_fb_text(fb, 2, 31, "pairing, restart.", 1, true);
    }
    uint32_t held = ui->ok_armed ? ui->now_ms - ui->ok_down_ms : 0u;
    if (held > OTC_UI_CONFIRM_MS) {
        held = OTC_UI_CONFIRM_MS;
    }
    hbar(fb, 8, 42, W - 16, 6, (int32_t)held, 0, OTC_UI_CONFIRM_MS);
    text_centered(fb, W / 2, 56, "Hold Enter: go, Menu", 1, true);
}

static void edit(const otc_ui_t *ui, otc_fb_t *fb)
{
    const otc_ui_item_t *item = &otc_ui_items[ui->menu_pos];
    otc_fb_fill(fb, 0, 0, W, 9, true);
    otc_fb_text(fb, 2, 1, item->name, 1, false);
    if (item->setting == OTC_UI_PAGE_INFO) {
        info(ui, fb);
        return;
    }
    if (item->setting < 0) {
        confirm(ui, fb, item->setting);
        return;
    }
    char buf[16];
    value_text(ui, item->setting, buf, sizeof buf);
    text_centered(fb, W / 2, 16, buf, 2, true);
    if (item->setting != OTC_UI_SET_HEADSET && item->setting < OTC_UI_SET_MODE1) {
        hbar(fb, 8, 37, W - 16, 10, ui->set.value[item->setting], ui->set.min[item->setting],
             ui->set.max[item->setting]);
    }
    text_centered(fb, W / 2, 56, "Turn, then Enter", 1, true);
}

static void welcome(const otc_ui_t *ui, otc_fb_t *fb)
{
    static const char *const choice[OTC_UI_WELCOME_CHOICES] = {"Pair to base", "Web setup", "Skip for now"};
    otc_fb_fill(fb, 0, 0, W, 9, true);
    otc_fb_text(fb, 2, 1, "New pack: set up", 1, false);
    for (int i = 0; i < OTC_UI_WELCOME_CHOICES; i++) {
        int y = 13 + i * 11;
        bool sel = i == ui->welcome_pos;
        if (sel) {
            otc_fb_fill(fb, 0, y - 1, W, 10, true);
        }
        otc_fb_text(fb, 4, y, choice[i], 1, !sel);
    }
    text_centered(fb, W / 2, 56, "Turn, then Enter", 1, true);
}

static void splash(const otc_ui_t *ui, otc_fb_t *fb)
{
    text_centered(fb, W / 2, 6, "OpenTheatreComms", 1, true);
    text_centered(fb, W / 2, 22, ui->st.name[0] ? ui->st.name : "Beltpack", 2, true);
    text_centered(fb, W / 2, 48, ui->version, 1, true);
}

void otc_ui_draw(const otc_ui_t *ui, otc_fb_t *fb)
{
    otc_fb_clear(fb);
    if (before(ui->now_ms, ui->splash_until)) {
        splash(ui, fb);
        return;
    }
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
    case OTC_UI_GAME:
        otc_ui_game_draw(ui, fb);
        break;
    case OTC_UI_WELCOME:
        welcome(ui, fb);
        break;
    }
}

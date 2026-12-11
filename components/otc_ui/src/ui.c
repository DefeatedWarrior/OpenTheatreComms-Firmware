#include "otc/ui.h"

#include <stdio.h>
#include <string.h>

#include "ui_private.h"

const otc_ui_item_t otc_ui_items[OTC_UI_ITEMS] = {
    {"Volume", OTC_UI_SET_VOLUME},     {"Sidetone", OTC_UI_SET_SIDETONE}, {"Headset", OTC_UI_SET_HEADSET},
    {"Mic boost", OTC_UI_SET_BOOST},   {"Brightness", OTC_UI_SET_BRIGHT}, {"Dim after", OTC_UI_SET_DIM},
    {"Key 1 mode", OTC_UI_SET_MODE1}, {"Key 2 mode", OTC_UI_SET_MODE2}, {"Key 3 mode", OTC_UI_SET_MODE3},
    {"Key 4 mode", OTC_UI_SET_MODE4}, {"Info", OTC_UI_PAGE_INFO}, {"Pair to base", OTC_UI_PAGE_PAIR},
    {"Setup mode", OTC_UI_PAGE_SETUP}, {"Factory reset", OTC_UI_PAGE_RESET},
};

static int32_t clamp(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Wrap-safe "a is before b". */
static bool before(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) < 0;
}

static void notice(otc_ui_t *ui, const char *text)
{
    snprintf(ui->notice, sizeof ui->notice, "%s", text);
    ui->notice_until = ui->now_ms + OTC_UI_NOTICE_MS;
}

void otc_ui_notice(otc_ui_t *ui, const char *text)
{
    notice(ui, text);
}

/* Keys follow their mode settings; a key its profile does not let talk is off. */
static void sync_modes(otc_ui_t *ui)
{
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        otc_key_mode_t m = (ui->talk_keys & (1u << k)) ? (otc_key_mode_t)ui->set.value[OTC_UI_SET_MODE1 + k]
                                                       : OTC_KEY_OFF;
        if (ui->keys[k].mode != m) {
            otc_key_set_mode(&ui->keys[k], m);
        }
    }
}

void otc_ui_init(otc_ui_t *ui, const otc_ui_settings_t *set, const char *version, uint32_t now_ms)
{
    memset(ui, 0, sizeof *ui);
    ui->set = *set;
    for (int i = 0; i < OTC_UI_SET_COUNT; i++) {
        ui->set.value[i] = clamp(ui->set.value[i], ui->set.min[i], ui->set.max[i]);
    }
    ui->timing = (otc_key_timing_t)OTC_KEY_TIMING_DEFAULT;
    for (uint8_t k = 0; k < OTC_UI_KEYS; k++) {
        otc_key_init(&ui->keys[k], (otc_key_mode_t)ui->set.value[OTC_UI_SET_MODE1 + k]);
        snprintf(ui->label[k], sizeof ui->label[k], "CH %u", (unsigned)(k + 1));
    }
    snprintf(ui->version, sizeof ui->version, "%s", version ? version : "");
    ui->talk_keys = ui->listen_keys = (uint8_t)((1u << OTC_UI_KEYS) - 1u);
    ui->selected[0] = 0;
    ui->selected[1] = 2;
    ui->level_key = -1;
    ui->screen = OTC_UI_HOME;
    ui->now_ms = now_ms;
    ui->active_ms = now_ms;
    ui->splash_until = now_ms + OTC_UI_SPLASH_MS;
    ui->st.link = OTC_UI_LINK_SEARCHING;
    ui->st.battery_pct = -1;
    ui->st.hours_left = -1;
}

void otc_ui_welcome(otc_ui_t *ui)
{
    ui->screen = OTC_UI_WELCOME;
    ui->welcome_pos = 0;
}

void otc_ui_set_key_label(otc_ui_t *ui, uint8_t key, const char *label)
{
    if (key < OTC_UI_KEYS && label) {
        snprintf(ui->label[key], sizeof ui->label[key], "%s", label);
    }
}

void otc_ui_set_key_profile(otc_ui_t *ui, uint8_t key, uint8_t channel, bool talk, bool listen)
{
    if (key >= OTC_UI_KEYS) {
        return;
    }
    uint8_t bit = (uint8_t)(1u << key), other = (uint8_t)(key ^ 1u);
    ui->talk_keys = (uint8_t)(talk ? ui->talk_keys | bit : ui->talk_keys & ~bit);
    ui->listen_keys = (uint8_t)(listen ? ui->listen_keys | bit : ui->listen_keys & ~bit);
    if (talk || listen) {
        snprintf(ui->label[key], sizeof ui->label[key], "CH %u", (unsigned)(channel & 0x0fu) + 1u);
    } else {
        ui->label[key][0] = '\0'; /* no channel */
    }
    /* A dial set to a key that no longer listens moves to the other key of its pair, if that
     * one does. */
    if (!listen && ui->selected[key / 2] == key && (ui->listen_keys & (1u << other))) {
        ui->selected[key / 2] = other;
    }
    sync_modes(ui); /* a key that may no longer talk closes now */
}

void otc_ui_set_value(otc_ui_t *ui, otc_ui_setting_t which, int32_t value)
{
    if ((unsigned)which < OTC_UI_SET_COUNT) {
        ui->set.value[which] = clamp(value, ui->set.min[which], ui->set.max[which]);
    }
}

void otc_ui_talk_off(otc_ui_t *ui, uint8_t keys)
{
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        if (keys & (1u << k)) {
            otc_key_force_off(&ui->keys[k]);
        }
    }
    ui->motor_start = ui->now_ms;
    ui->motor_until = ui->now_ms + OTC_UI_TALK_OFF_BUZZ_MS;
    ui->active_ms = ui->now_ms;
    notice(ui, "Talk off by base");
}

/* Move a setting by `step`; returns its bit if it changed. */
static uint32_t nudge(otc_ui_t *ui, int which, int step)
{
    int32_t v = clamp(ui->set.value[which] + step, ui->set.min[which], ui->set.max[which]);
    if (v == ui->set.value[which]) {
        return 0;
    }
    ui->set.value[which] = v;
    return 1u << which;
}

static void close_menu(otc_ui_t *ui)
{
    ui->screen = OTC_UI_HOME;
}

/* What each button does. They keep the names printed on the case. */
#define OK(i) ((i)->enter)   /* Enter: pick, hold to confirm; at home, forget the last caller */
#define ESC(i) ((i)->menu)   /* Menu: open the menu, then back a step (closing it at the top) */
#define SHIFT(i) ((i)->func) /* Fn: with a dial, the volume; with Menu, the lock; alone, Reply */

/* Fn and Menu held together: lock or unlock, once per hold. Returns true while the two are held
 * together (they then do nothing else). */
static bool lock_combo(otc_ui_t *ui, const otc_ui_input_t *in, const otc_ui_input_t *was)
{
    bool both = SHIFT(in) && ESC(in);
    if (!both) {
        if (!SHIFT(in) && !ESC(in)) {
            ui->lock_combo_done = false;
        }
        return ui->lock_combo_done; /* until both are let go */
    }
    if (!(SHIFT(was) && ESC(was))) {
        ui->lock_combo_ms = ui->now_ms;
    }
    if (!ui->lock_combo_done && ui->now_ms - ui->lock_combo_ms >= OTC_UI_LOCK_MS) {
        ui->lock_combo_done = true;
        ui->locked = !ui->locked;
        close_menu(ui);
        notice(ui, ui->locked ? "Locked" : "Unlocked");
    }
    return true;
}

/* The buttons, the dials and the menu. Returns the settings changed. */
static uint32_t navigate(otc_ui_t *ui, const otc_ui_input_t *in, const otc_ui_input_t *was)
{
    uint32_t changed = 0;
    const uint32_t now = ui->now_ms;
    int turn = in->dial[0] + in->dial[1];
    bool ok_edge = OK(in) && !OK(was), esc_edge = ESC(in) && !ESC(was);

    /* Fn is a Shift: used with anything else, it is not Reply for the rest of the press. */
    if (SHIFT(in) && !SHIFT(was)) {
        ui->shift_down_ms = now;
        ui->shift_used = false;
    }
    if (SHIFT(in) && (turn != 0 || ok_edge || esc_edge || OK(in) || ESC(in))) {
        ui->shift_used = true;
    }

    if (ui->screen == OTC_UI_WELCOME) {
        int pos = clamp(ui->welcome_pos + turn, 0, OTC_UI_WELCOME_CHOICES - 1);
        ui->welcome_pos = (uint8_t)pos;
        if (ok_edge && !SHIFT(in)) {
            static const otc_ui_action_t pick[OTC_UI_WELCOME_CHOICES] = {
                OTC_UI_ACTION_PAIR, OTC_UI_ACTION_SETUP, OTC_UI_ACTION_WELCOME_SKIP};
            ui->action = pick[pos];
            close_menu(ui);
        }
        return 0;
    }
    if (lock_combo(ui, in, was)) {
        return 0;
    }
    if (ui->locked) {
        if (turn != 0 || ok_edge || esc_edge) {
            notice(ui, "Locked: Fn+Menu");
        }
        return 0;
    }

    /* Fn held, a dial: the earpiece volume, on any screen. */
    if (SHIFT(in)) {
        if (turn) {
            changed |= nudge(ui, OTC_UI_SET_VOLUME, turn);
            ui->volume_shown_until = now + OTC_UI_OVERLAY_MS;
            ui->level_key = -1;
        }
        turn = 0;
    }
    bool ok = ok_edge && !SHIFT(in), back = esc_edge && !SHIFT(in);

    switch (ui->screen) {
    case OTC_UI_HOME:
        /* Each dial sets the level of its pair's last-used key, if that key listens. */
        for (int d = 0; d < 2 && !SHIFT(in); d++) {
            uint8_t key = ui->selected[d];
            if (in->dial[d] && (ui->listen_keys & (1u << key))) {
                changed |= nudge(ui, OTC_UI_SET_LEVEL1 + key, in->dial[d]);
                ui->level_key = (int8_t)key;
                ui->level_shown_until = now + OTC_UI_OVERLAY_MS;
                ui->volume_shown_until = now; /* the newest overlay wins */
            }
        }
        if (back) { /* Menu: open the menu */
            ui->screen = OTC_UI_MENU;
            ui->menu_pos = 0;
            ui->menu_top = 0;
        } else if (ok) { /* Enter at home: forget the last caller */
            ui->last_caller = 0;
        }
        break;
    case OTC_UI_MENU: {
        int pos = clamp(ui->menu_pos + turn, 0, OTC_UI_ITEMS - 1);
        ui->menu_pos = (uint8_t)pos;
        if (pos < ui->menu_top) {
            ui->menu_top = (uint8_t)pos;
        } else if (pos >= ui->menu_top + OTC_UI_MENU_ROWS) {
            ui->menu_top = (uint8_t)(pos - OTC_UI_MENU_ROWS + 1);
        }
        if (ok && otc_ui_items[pos].setting == OTC_UI_PAGE_PAIR) {
            close_menu(ui);
            ui->action = OTC_UI_ACTION_PAIR;
        } else if (ok) {
            ui->screen = OTC_UI_EDIT;
            ui->ok_armed = false; /* the press that opened a confirm page does not count */
            ui->game_armed = false;
        } else if (back) {
            close_menu(ui);
        }
        break;
    }
    case OTC_UI_EDIT: {
        int which = otc_ui_items[ui->menu_pos].setting;
        if (which == OTC_UI_PAGE_SETUP || which == OTC_UI_PAGE_RESET) {
            /* Confirm by holding OK: a stray press cannot wipe a pack mid-show. */
            if (ok) {
                ui->ok_armed = true;
                ui->ok_down_ms = now;
            } else if (!OK(in) || SHIFT(in)) {
                ui->ok_armed = false;
            } else if (ui->ok_armed && now - ui->ok_down_ms >= OTC_UI_CONFIRM_MS) {
                ui->ok_armed = false;
                ui->action = which == OTC_UI_PAGE_SETUP ? OTC_UI_ACTION_SETUP : OTC_UI_ACTION_FACTORY_RESET;
            }
            if (back) {
                ui->screen = OTC_UI_MENU;
            }
            break;
        }
        if (which == OTC_UI_PAGE_INFO) {
            /* Fn and Enter held together for a while: the hidden game. */
            bool both = SHIFT(in) && OK(in);
            if (both && !(SHIFT(was) && OK(was))) {
                ui->game_armed = true;
                ui->game_down_ms = now;
            } else if (!both) {
                ui->game_armed = false;
            } else if (ui->game_armed && now - ui->game_down_ms >= OTC_UI_GAME_HOLD_MS) {
                ui->game_armed = false;
                ui->screen = OTC_UI_GAME;
                otc_ui_game_start(ui);
                break;
            }
        }
        if (which >= 0 && turn) {
            changed |= nudge(ui, which, turn);
        }
        if (ok || back) {
            ui->screen = OTC_UI_MENU;
        }
        break;
    }
    case OTC_UI_GAME: /* after the volume: Fn and a dial still set it mid-game */
        otc_ui_game_tick(ui, ok, back, turn);
        break;
    case OTC_UI_WELCOME:
        break;
    }
    return changed;
}

static otc_ui_rgb_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (otc_ui_rgb_t){r, g, b};
}

static const otc_ui_rgb_t OFF = {0, 0, 0};

/* Colours at full brightness; scaled by the brightness setting. */
#define RED rgb(255, 0, 0)
#define AMBER rgb(255, 100, 0)
#define GREEN rgb(0, 200, 0)
#define DIM_GREEN rgb(0, 40, 0)
#define DIM_WHITE rgb(12, 12, 12)

static void lights(const otc_ui_t *ui, otc_ui_out_t *out)
{
    const otc_ui_status_t *st = &ui->st;
    bool flash = (ui->now_ms / OTC_UI_FLASH_MS) & 1;
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        uint8_t bit = (uint8_t)(1u << k);
        otc_ui_rgb_t c;
        if (out->call_mask & bit) {
            c = flash ? RED : OFF;
        } else if (out->talk_mask & bit) {
            c = RED;
        } else if (st->called && (st->call_keys & bit)) {
            c = flash ? AMBER : OFF;
        } else if (st->activity & bit) {
            c = GREEN;
        } else if (ui->keys[k].mode == OTC_KEY_OFF || ui->dim) {
            c = OFF; /* dimmed: "ready" needs no light in the dark */
        } else {
            c = DIM_WHITE;
        }
        out->led[OTC_UI_LED_KEY1 + k] = c;
    }
    switch (st->link) {
    case OTC_UI_LINK_CONNECTED:
        out->led[OTC_UI_LED_LINK] = ui->dim ? OFF : DIM_GREEN;
        break;
    case OTC_UI_LINK_SEARCHING:
    case OTC_UI_LINK_JOINING:
        out->led[OTC_UI_LED_LINK] = flash ? AMBER : OFF;
        break;
    default:
        out->led[OTC_UI_LED_LINK] = RED;
        break;
    }
    if (st->charging) {
        out->led[OTC_UI_LED_BATTERY] = AMBER;
    } else if (st->charged && st->usb) {
        out->led[OTC_UI_LED_BATTERY] = GREEN;
    } else if (st->battery_pct >= 0 && st->battery_pct < OTC_UI_LOW_BATTERY_PCT) {
        out->led[OTC_UI_LED_BATTERY] = flash ? RED : OFF;
    } else {
        out->led[OTC_UI_LED_BATTERY] = OFF;
    }
    int32_t b = ui->set.value[OTC_UI_SET_BRIGHT], bmax = ui->set.max[OTC_UI_SET_BRIGHT];
    bmax = bmax > 0 ? bmax : 1;
    for (int i = 0; i < OTC_UI_LEDS; i++) {
        out->led[i].r = (uint8_t)(out->led[i].r * b / bmax);
        out->led[i].g = (uint8_t)(out->led[i].g * b / bmax);
        out->led[i].b = (uint8_t)(out->led[i].b * b / bmax);
    }
}

static bool anything_pressed(const otc_ui_input_t *in)
{
    bool any = in->dial[0] || in->dial[1] || in->enter || in->func || in->menu;
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        any = any || in->key[k];
    }
    return any;
}

void otc_ui_tick(otc_ui_t *ui, const otc_ui_input_t *in, const otc_ui_status_t *st, uint32_t now_ms,
                 otc_ui_out_t *out)
{
    memset(out, 0, sizeof *out);
    const otc_ui_input_t was = ui->last_in;
    ui->now_ms = now_ms;

    /* Calls coming in: buzz, remember who, show it. */
    if (st->caller_id && st->caller_id != ui->st.caller_id) {
        ui->last_caller = st->caller_id;
    }
    if (st->called && !ui->was_called && ui->screen == OTC_UI_GAME) {
        close_menu(ui); /* the game gives way to the call */
    }
    if (st->called && !ui->was_called) {
        if (st->caller_id) {
            ui->last_caller = st->caller_id;
        }
        ui->motor_start = now_ms;
        ui->motor_until = now_ms + OTC_UI_BUZZ_MS;
        ui->call_shown = true;
    }
    ui->was_called = st->called;
    ui->st = *st;
    if (st->called) {
        ui->call_seen_ms = now_ms; /* shown for a while after it ends */
    } else if (ui->call_shown && now_ms - ui->call_seen_ms >= OTC_UI_CALL_SHOWN_MS) {
        ui->call_shown = false;
    }
    uint32_t t = now_ms - ui->motor_start;
    out->motor = before(now_ms, ui->motor_until) && t % OTC_UI_BUZZ_PERIOD_MS < OTC_UI_BUZZ_ON_MS;

    /* Talk keys first, whatever the screen shows or the lock says. */
    sync_modes(ui);
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        otc_key_update(&ui->keys[k], &ui->timing, in->key[k], now_ms);
        uint8_t bit = (uint8_t)(1u << k);
        if (in->key[k] && !was.key[k]) {
            if (ui->listen_keys & bit) {
                ui->selected[k / 2] = (uint8_t)k; /* a key with no level to set is passed by */
            }
            if ((ui->listen_keys & bit) && !(ui->talk_keys & bit) &&
                ui->set.value[OTC_UI_SET_MODE1 + k] != OTC_KEY_OFF) {
                notice(ui, "Listen only");
            }
        }
        out->talk_mask |= (uint8_t)(otc_key_talk(&ui->keys[k]) << k);
        out->call_mask |= (uint8_t)(otc_key_call(&ui->keys[k]) << k);
    }

    out->changed = navigate(ui, in, &was);
    out->action = ui->action;
    ui->action = OTC_UI_ACTION_NONE;
    sync_modes(ui); /* a mode just changed in the menu applies now */
    /* Reply: Fn held on its own for a moment at home, and on until it is let go. */
    out->reply = SHIFT(in) && ui->last_caller != 0 &&
                 (ui->replying || (ui->screen == OTC_UI_HOME && !ui->shift_used &&
                                   now_ms - ui->shift_down_ms >= OTC_UI_REPLY_MS));
    /* Something new started: a key opened, a call, Reply. Say so in big letters. */
    if ((out->talk_mask & ~ui->talk_mask) || (out->call_mask & ~ui->call_mask) || (out->reply && !ui->replying)) {
        ui->popup_until = now_ms + OTC_UI_POPUP_MS;
    }
    ui->replying = out->reply;
    ui->talk_mask = out->talk_mask;
    ui->call_mask = out->call_mask;
    if (!before(now_ms, ui->level_shown_until)) {
        ui->level_key = -1;
    }

    /* The menu closes by itself when left alone; the screen dims. Talking, a call or a
     * message on screen all count as something happening. */
    bool busy = anything_pressed(in) || st->called || out->talk_mask || out->call_mask ||
                before(now_ms, ui->notice_until) ||
                (ui->screen == OTC_UI_GAME && ui->game.state == OTC_UI_GAME_RUN);
    if (busy) {
        ui->active_ms = now_ms;
    }
    if (ui->screen != OTC_UI_HOME && ui->screen != OTC_UI_WELCOME && now_ms - ui->active_ms >= OTC_UI_MENU_IDLE_MS) {
        close_menu(ui);
    }
    int32_t dim_after = ui->set.value[OTC_UI_SET_DIM];
    ui->dim = dim_after > 0 && now_ms - ui->active_ms >= (uint32_t)dim_after * OTC_UI_DIM_STEP_MS;
    out->dim = ui->dim;
    lights(ui, out);
    ui->last_in = *in;
}

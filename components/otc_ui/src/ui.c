#include "otc/ui.h"

#include <stdio.h>
#include <string.h>

#include "ui_private.h"

const otc_ui_item_t otc_ui_items[OTC_UI_ITEMS] = {
    {"Volume", OTC_UI_SET_VOLUME},     {"Sidetone", OTC_UI_SET_SIDETONE},
    {"Headset", OTC_UI_SET_HEADSET},   {"Mic boost", OTC_UI_SET_BOOST},
    {"Brightness", OTC_UI_SET_BRIGHT}, {"Info", -1},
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

void otc_ui_init(otc_ui_t *ui, const otc_ui_settings_t *set, otc_key_mode_t mode, uint32_t now_ms)
{
    memset(ui, 0, sizeof *ui);
    ui->set = *set;
    for (int i = 0; i < OTC_UI_SET_COUNT; i++) {
        ui->set.value[i] = clamp(ui->set.value[i], ui->set.min[i], ui->set.max[i]);
    }
    ui->timing = (otc_key_timing_t)OTC_KEY_TIMING_DEFAULT;
    for (uint8_t k = 0; k < OTC_UI_KEYS; k++) {
        otc_key_init(&ui->keys[k], mode);
        snprintf(ui->label[k], sizeof ui->label[k], "CH %u", (unsigned)(k + 1));
    }
    ui->selected[0] = 0;
    ui->selected[1] = 2;
    ui->level_key = -1;
    ui->screen = OTC_UI_HOME;
    ui->now_ms = now_ms;
    ui->st.link = OTC_UI_LINK_SEARCHING;
    ui->st.battery_pct = -1;
}

void otc_ui_set_key(otc_ui_t *ui, uint8_t key, const char *label, otc_key_mode_t mode)
{
    if (key >= OTC_UI_KEYS) {
        return;
    }
    if (label) {
        snprintf(ui->label[key], sizeof ui->label[key], "%s", label);
    }
    if (ui->keys[key].mode != mode) {
        otc_key_set_mode(&ui->keys[key], mode);
    }
}

void otc_ui_set_value(otc_ui_t *ui, otc_ui_setting_t which, int32_t value)
{
    if ((unsigned)which < OTC_UI_SET_COUNT) {
        ui->set.value[which] = clamp(value, ui->set.min[which], ui->set.max[which]);
    }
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

/* The Menu button, the dials and the menu. Returns the settings changed. */
static uint32_t navigate(otc_ui_t *ui, const otc_ui_input_t *in, const otc_ui_input_t *was)
{
    uint32_t changed = 0;
    const uint32_t now = ui->now_ms;
    int turn = in->dial[0] + in->dial[1];
    bool any = turn != 0 || in->back || in->func || in->menu;
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        any = any || in->key[k];
    }

    /* Menu: a tap opens or closes the menu; held, the dials set the earpiece volume. */
    if (in->menu && !was->menu) {
        ui->menu_down_ms = now;
        ui->menu_used_for_volume = false;
    }
    if (in->menu) {
        if (turn) {
            changed |= nudge(ui, OTC_UI_SET_VOLUME, turn);
            ui->menu_used_for_volume = true;
            ui->volume_shown_until = now + OTC_UI_OVERLAY_MS;
            ui->level_key = -1;
        }
        turn = 0; /* the turn went to the volume */
    } else if (was->menu) {
        if (!ui->menu_used_for_volume && now - ui->menu_down_ms < OTC_UI_TAP_MS) {
            if (ui->screen == OTC_UI_HOME) {
                ui->screen = OTC_UI_MENU;
                ui->menu_pos = 0;
                ui->menu_top = 0;
            } else {
                close_menu(ui);
            }
        }
    }

    bool back = in->back && !was->back, func = in->func && !was->func;
    switch (ui->screen) {
    case OTC_UI_HOME:
        /* Each dial sets the level of its pair's last-used key. */
        for (int d = 0; d < 2 && !in->menu; d++) {
            if (in->dial[d]) {
                uint8_t key = ui->selected[d];
                changed |= nudge(ui, OTC_UI_SET_LEVEL1 + key, in->dial[d]);
                ui->level_key = (int8_t)key;
                ui->level_shown_until = now + OTC_UI_OVERLAY_MS;
                ui->volume_shown_until = now; /* the newest overlay wins */
            }
        }
        if (back) {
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
        if (func) {
            ui->screen = OTC_UI_EDIT;
        } else if (back) {
            close_menu(ui);
        }
        break;
    }
    case OTC_UI_EDIT: {
        int which = otc_ui_items[ui->menu_pos].setting;
        if (which >= 0 && turn) {
            changed |= nudge(ui, which, turn);
        }
        if (func || back) {
            ui->screen = OTC_UI_MENU;
        }
        break;
    }
    }

    /* The menu closes by itself when left alone. */
    if (ui->screen == OTC_UI_HOME || any) {
        ui->menu_idle_since = now;
    } else if (now - ui->menu_idle_since >= OTC_UI_MENU_IDLE_MS) {
        close_menu(ui);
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
        } else if (ui->keys[k].mode == OTC_KEY_OFF) {
            c = OFF;
        } else {
            c = DIM_WHITE;
        }
        out->led[OTC_UI_LED_KEY1 + k] = c;
    }
    switch (st->link) {
    case OTC_UI_LINK_CONNECTED:
        out->led[OTC_UI_LED_LINK] = DIM_GREEN;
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
    if (st->called && !ui->was_called) {
        if (st->caller_id) {
            ui->last_caller = st->caller_id;
        }
        ui->call_seen_ms = now_ms;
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

    /* Talk keys first, whatever the screen shows. */
    for (int k = 0; k < OTC_UI_KEYS; k++) {
        otc_key_update(&ui->keys[k], &ui->timing, in->key[k], now_ms);
        if (in->key[k] && !was.key[k]) {
            ui->selected[k / 2] = (uint8_t)k;
        }
        out->talk_mask |= (uint8_t)(otc_key_talk(&ui->keys[k]) << k);
        out->call_mask |= (uint8_t)(otc_key_call(&ui->keys[k]) << k);
    }

    out->changed = navigate(ui, in, &was);
    out->reply = in->func && ui->screen == OTC_UI_HOME && ui->last_caller != 0;
    ui->replying = out->reply;
    ui->talk_mask = out->talk_mask;
    ui->call_mask = out->call_mask;
    if (!before(now_ms, ui->level_shown_until)) {
        ui->level_key = -1;
    }
    lights(ui, out);
    ui->last_in = *in;
}

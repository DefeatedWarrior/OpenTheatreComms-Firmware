/*
 * The beltpack's UI task: reads the talk keys, buttons and dials, runs the UI logic
 * (components/otc_ui), and carries out what it asks: talk and call to the radio, settings to
 * the store and the audio task, the lights, the motor and the screen.
 *
 * Core 1 below the audio task, every 20 ms. Every part is optional: a chip that does not
 * answer is logged once and left out, and nothing here ever waits on the audio or the radio.
 */
#include "ui_task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_app_desc.h"
#include "esp_console.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "otc/board_beltpack.h"
#include "otc/drv/lp5024.h"
#include "otc/drv/max17048.h"
#include "otc/drv/sh1106.h"
#include "otc/drv/tca9555.h"
#include "device.h"
#include "otc/ui.h"
#include "otc/ui_setup.h"
#include "pack_settings.h"
#include "radio.h"

#define TAG "ui"

#define UI_PRIORITY 5
#define UI_CORE 1
#define UI_STACK_BYTES 4096
#define SAVE_AFTER_MS 2000   /* store a dial's setting once it has been left alone this long */
#define SCREEN_MIN_MS 100    /* at most 10 screen updates a second */
#define GAUGE_EVERY_MS 2000
#define BATTERY_EVERY_MS 10000 /* resend the charge to the base this often anyway */
#define DIAL_COUNTS_PER_CLICK 2
/* The bringup test found both dials count down when turned clockwise. */
#define DIAL_SIGN (-1)

static otc_i2c_t *bus;
static otc_tca9555_t *exp_main;
static otc_tca9555_t exp_top;
static otc_lp5024_t leds;
static otc_sh1106_t oled;
static otc_max17048_t gauge;
static bool top_ok, leds_ok, oled_ok, gauge_ok;
static pcnt_unit_handle_t dial_unit[2];

static otc_ui_t ui;
/* The latest gauge reading and charger pins, for the `battery` command. */
static otc_max17048_reading_t last_reading;
static bool have_reading;
static uint16_t main_pins = 0xffff;
static otc_fb_t fb, shown;

/* Setup mode: the screen it shows instead of the show's UI, and where its status line comes from. */
static const otc_ui_setup_t *setup_screen;
static void (*setup_line)(char *buf, size_t size);
#define SETUP_EXIT_MS 2000 /* Back held this long leaves setup mode */

static StackType_t task_stack[UI_STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t task_tcb;

/* UI setting -> stored setting. Mic boost means the boost of the headset in use. */
static pack_setting_t stored(otc_ui_setting_t which)
{
    switch (which) {
    case OTC_UI_SET_VOLUME:
        return PS_VOLUME;
    case OTC_UI_SET_LEVEL1:
    case OTC_UI_SET_LEVEL2:
    case OTC_UI_SET_LEVEL3:
    case OTC_UI_SET_LEVEL4:
        return (pack_setting_t)(PS_LEVEL1 + (which - OTC_UI_SET_LEVEL1));
    case OTC_UI_SET_SIDETONE:
        return PS_SIDETONE;
    case OTC_UI_SET_HEADSET:
        return PS_HEADSET;
    case OTC_UI_SET_BOOST:
        return pack_headset_is_jack() ? PS_BOOST_JACK : PS_BOOST_XLR;
    case OTC_UI_SET_DIM:
        return PS_DIM;
    case OTC_UI_SET_MODE1:
    case OTC_UI_SET_MODE2:
    case OTC_UI_SET_MODE3:
    case OTC_UI_SET_MODE4:
        return (pack_setting_t)(PS_MODE1 + (which - OTC_UI_SET_MODE1));
    case OTC_UI_SET_BRIGHT:
    default:
        return PS_BRIGHT;
    }
}

static void ui_settings_from_store(otc_ui_settings_t *out)
{
    const otc_settings_t *s = pack_settings();
    for (int i = 0; i < OTC_UI_SET_COUNT; i++) {
        const otc_setting_def_t *d = &s->defs[stored((otc_ui_setting_t)i)];
        out->value[i] = s->values[stored((otc_ui_setting_t)i)];
        out->min[i] = d->min;
        out->max[i] = d->max;
    }
}

/* --- hardware --- */

static void dials_init(void)
{
    /* The board's "L" encoder lines (IO38/39) come from the dial on the right as the pack is
     * held, and "R" (IO40/41) from the one on the left (found on the first pack, 2026-12-03). */
    static const int pins[2][2] = {{BP_GPIO_ENC_R_A, BP_GPIO_ENC_R_B}, {BP_GPIO_ENC_L_A, BP_GPIO_ENC_L_B}};
    for (int d = 0; d < 2; d++) {
        const pcnt_unit_config_t unit = {.low_limit = -1000, .high_limit = 1000, .flags.accum_count = 1};
        const pcnt_glitch_filter_config_t filter = {.max_glitch_ns = 1000};
        const pcnt_chan_config_t ca = {.edge_gpio_num = pins[d][0], .level_gpio_num = pins[d][1]};
        const pcnt_chan_config_t cb = {.edge_gpio_num = pins[d][1], .level_gpio_num = pins[d][0]};
        pcnt_channel_handle_t a, b;
        /* Full quadrature: both edges of both lines, four counts a cycle (two a click). */
        if (pcnt_new_unit(&unit, &dial_unit[d]) != ESP_OK ||
            pcnt_unit_set_glitch_filter(dial_unit[d], &filter) != ESP_OK ||
            pcnt_new_channel(dial_unit[d], &ca, &a) != ESP_OK || pcnt_new_channel(dial_unit[d], &cb, &b) != ESP_OK ||
            pcnt_channel_set_edge_action(a, PCNT_CHANNEL_EDGE_ACTION_DECREASE, PCNT_CHANNEL_EDGE_ACTION_INCREASE) !=
                ESP_OK ||
            pcnt_channel_set_level_action(a, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE) !=
                ESP_OK ||
            pcnt_channel_set_edge_action(b, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_DECREASE) !=
                ESP_OK ||
            pcnt_channel_set_level_action(b, PCNT_CHANNEL_LEVEL_ACTION_KEEP, PCNT_CHANNEL_LEVEL_ACTION_INVERSE) !=
                ESP_OK ||
            pcnt_unit_add_watch_point(dial_unit[d], unit.low_limit) != ESP_OK ||
            pcnt_unit_add_watch_point(dial_unit[d], unit.high_limit) != ESP_OK ||
            pcnt_unit_enable(dial_unit[d]) != ESP_OK || pcnt_unit_clear_count(dial_unit[d]) != ESP_OK ||
            pcnt_unit_start(dial_unit[d]) != ESP_OK) {
            ESP_LOGE(TAG, "%s dial: pulse counter setup failed", d ? "right" : "left");
            dial_unit[d] = NULL;
        }
    }
}

/* Clicks since the last call, positive = clockwise. Half-clicks wait for the rest. */
static int8_t dial_clicks(int d)
{
    static int used[2];
    int count = 0;
    if (dial_unit[d] == NULL || pcnt_unit_get_count(dial_unit[d], &count) != ESP_OK) {
        return 0;
    }
    int clicks = (count - used[d]) / DIAL_COUNTS_PER_CLICK;
    used[d] += clicks * DIAL_COUNTS_PER_CLICK;
    clicks *= DIAL_SIGN;
    return (int8_t)(clicks > 100 ? 100 : clicks < -100 ? -100 : clicks);
}

static void hardware_init(void)
{
    top_ok = otc_tca9555_init(&exp_top, bus, BP_I2C_EXP_TOP) == OTC_OK;
    if (!top_ok) {
        ESP_LOGE(TAG, "top IO expander (0x20) not answering: no talk keys, screen or lights");
        return;
    }
    /* Lights on, and a reset pulse for the screen. */
    otc_tca9555_set_output(&exp_top, BP_TOP_LED_EN, 1);
    otc_tca9555_set_output(&exp_top, BP_TOP_OLED_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    otc_tca9555_set_output(&exp_top, BP_TOP_OLED_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    leds_ok = otc_lp5024_init(&leds, bus, BP_I2C_LP5024) == OTC_OK;
    if (!leds_ok) {
        ESP_LOGE(TAG, "LED driver (0x28) not answering: no key lights");
    }
    const otc_sh1106_config_t cfg = {.addr = BP_I2C_OLED, .col_offset = 0, .flip = false};
    oled_ok = otc_sh1106_init(&oled, bus, &cfg) == OTC_OK;
    if (!oled_ok) {
        ESP_LOGE(TAG, "screen (0x3D) not answering");
    }
    gauge_ok = otc_max17048_init(&gauge, bus) == OTC_OK;
    if (!gauge_ok) {
        ESP_LOGW(TAG, "fuel gauge (0x36) not answering: battery level unknown");
    }
}

/* Two equal reads in a row, 20 ms apart, count as the new state. */
static uint16_t debounce(uint16_t raw, uint16_t *prev, uint16_t *stable)
{
    uint16_t same = (uint16_t)~(raw ^ *prev);
    *stable = (uint16_t)((*stable & ~same) | (raw & same));
    *prev = raw;
    return *stable;
}

static void read_inputs(otc_ui_input_t *in, otc_ui_status_t *st)
{
    static uint16_t top_prev = 0xffff, top_stable = 0xffff, main_prev = 0xffff, main_stable = 0xffff;
    uint16_t raw;
    if (top_ok && otc_tca9555_read(&exp_top, &raw) == OTC_OK) {
        debounce(raw, &top_prev, &top_stable);
    }
    if (otc_tca9555_read(exp_main, &raw) == OTC_OK) {
        debounce(raw, &main_prev, &main_stable);
    }
    static const uint8_t key_pins[4] = {BP_TOP_KEY1, BP_TOP_KEY2, BP_TOP_KEY3, BP_TOP_KEY4};
    for (int k = 0; k < 4; k++) {
        in->key[k] = top_ok && !((top_stable >> key_pins[k]) & 1u);
    }
    in->back = !((main_stable >> BP_MAIN_BTN_BACK) & 1u);
    in->func = !((main_stable >> BP_MAIN_BTN_FUNC) & 1u);
    in->menu = !((main_stable >> BP_MAIN_BTN_MENU) & 1u);
    in->dial[0] = dial_clicks(0);
    in->dial[1] = dial_clicks(1);
    main_pins = main_stable;
    st->charging = !((main_stable >> BP_MAIN_CHARGING) & 1u);
    st->charged = !((main_stable >> BP_MAIN_CHARGE_DONE) & 1u);
    st->usb = (main_stable >> BP_MAIN_USB_PRESENT) & 1u;
}

static uint8_t signal_bars(const radio_status_t *rs)
{
    int rssi = rs->rssi_dbm[rs->antenna & 1];
    int bars = rssi > -70 ? 4 : rssi > -80 ? 3 : rssi > -90 ? 2 : rssi > -100 ? 1 : 0;
    if (rs->loss > 4 && bars > 1) { /* losing packets: say so whatever the strength */
        bars--;
    }
    return (uint8_t)bars;
}

static void radio_into_status(const radio_status_t *rs, otc_ui_status_t *st)
{
    if (!rs->radio_ok) {
        st->link = OTC_UI_LINK_NO_RADIO;
    } else {
        st->link = rs->state == OTC_LINK_CONNECTED ? OTC_UI_LINK_CONNECTED
                   : rs->state == OTC_LINK_JOIN    ? OTC_UI_LINK_JOINING
                                                   : OTC_UI_LINK_SEARCHING;
    }
    st->pack_id = rs->pack_id;
    st->cell_id = rs->cell_id;
    st->signal = signal_bars(rs);
    bool connected = st->link == OTC_UI_LINK_CONNECTED;
    st->called = connected && rs->called;
    st->caller_id = connected ? rs->caller_id : 0;
    st->call_keys = connected ? rs->call_keys : 0;
    st->activity = connected ? rs->activity : 0;
}

static void show_lights(const otc_ui_out_t *out)
{
    static const uint8_t led_of[OTC_UI_LEDS] = {BP_LED_KEY1, BP_LED_KEY2, BP_LED_KEY3,
                                                BP_LED_KEY4, BP_LED_STATUS_LEFT, BP_LED_STATUS_RIGHT};
    static otc_ui_rgb_t lit[OTC_UI_LEDS];
    static bool valid[OTC_UI_LEDS];
    if (!leds_ok) {
        return;
    }
    for (int i = 0; i < OTC_UI_LEDS; i++) {
        const otc_ui_rgb_t c = out->led[i];
        if (valid[i] && c.r == lit[i].r && c.g == lit[i].g && c.b == lit[i].b) {
            continue;
        }
        valid[i] = otc_lp5024_set_rgb(&leds, led_of[i], c.r, c.g, c.b) == OTC_OK;
        lit[i] = c;
    }
}

/* --- the task --- */

static void read_gauge(void)
{
    otc_max17048_reading_t r;
    if (gauge_ok && otc_max17048_read(&gauge, &r) == OTC_OK) {
        last_reading = r;
        have_reading = true;
    }
}

int ui_battery_pct(void)
{
    if (!have_reading) {
        return -1;
    }
    int pct = last_reading.soc_tenths / 10;
    return pct > 100 ? 100 : pct;
}

/* Setup mode: the hotspot screen, lights off, Back held to leave. */
static void setup_task_loop(void)
{
    static otc_fb_t sfb, sshown;
    static otc_ui_setup_t s;
    char line[24];
    uint32_t back_since = 0, last_gauge = 0;
    bool back_was = false;
    if (leds_ok) {
        otc_lp5024_all_off(&leds, 1);
    }
    if (oled_ok) {
        otc_sh1106_set_contrast(&oled, 0xff);
    }
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(100));
        uint32_t now = (uint32_t)esp_log_timestamp();
        otc_ui_input_t in = {0};
        otc_ui_status_t st = {0};
        read_inputs(&in, &st);
        if (in.back && !back_was) {
            back_since = now;
        }
        back_was = in.back;
        if (in.back && now - back_since >= SETUP_EXIT_MS) {
            device_restart(); /* back to the show */
        }
        if (now - last_gauge >= GAUGE_EVERY_MS) {
            last_gauge = now;
            read_gauge();
        }
        if (!oled_ok) {
            continue;
        }
        s = *setup_screen;
        line[0] = '\0';
        setup_line(line, sizeof line);
        s.line = line;
        otc_ui_draw_setup(&s, &sfb);
        if (memcmp(&sfb, &sshown, sizeof sfb) != 0 && otc_sh1106_show(&oled, &sfb) == OTC_OK) {
            sshown = sfb;
        }
    }
}

static void ui_task(void *arg)
{
    (void)arg;
    hardware_init();
    if (setup_screen) {
        setup_task_loop();
    }
    dials_init();
    gpio_set_level(BP_GPIO_VIBRATION, 0);

    otc_ui_settings_t set;
    ui_settings_from_store(&set);
    uint32_t now = (uint32_t)(esp_log_timestamp());
    otc_ui_init(&ui, &set, esp_app_get_description()->version, now);

    otc_ui_status_t st = {.battery_pct = -1, .hours_left = -1};
    uint32_t talk_off_seen = 0;
    uint8_t sent_talk = 0, sent_call = 0, sent_levels[4] = {0};
    bool sent_reply = false, keys_dirty = true, levels_dirty = true, motor = false;
    int8_t sent_pct = -2;
    bool sent_charging = false;
    uint32_t last_battery = 0, last_gauge = 0, last_screen = 0, last_change = 0;
    uint32_t unsaved = 0; /* stored settings (bit n = pack_setting_t n) changed by the UI, not yet saved */
    int32_t contrast_for = -1;
    uint32_t base_levels_seen = 0;
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(OTC_UI_TICK_MS));
        now = (uint32_t)(esp_log_timestamp());

        /* Settings changed on the console show up here too. */
        for (int i = 0; i < OTC_UI_SET_COUNT; i++) {
            otc_ui_setting_t w = (otc_ui_setting_t)i;
            otc_ui_set_value(&ui, w, pack_setting(stored(w)));
        }

        otc_ui_input_t in = {0};
        read_inputs(&in, &st);
        radio_status_t rs;
        radio_get_status(&rs);
        radio_into_status(&rs, &st);
        memcpy(st.talker, rs.talkers, sizeof st.talker);
        /* The base's name for this pack wins; until it sends one, the pack's own. */
        snprintf(st.name, sizeof st.name, "%.*s", OTC_UI_NAME_MAX, rs.name[0] ? rs.name : device_name());
        if (rs.talk_off_count != talk_off_seen) {
            talk_off_seen = rs.talk_off_count;
            otc_ui_talk_off(&ui, rs.talk_off_keys);
        }
        /* Levels set by the base (web UI) become ours, stored like a dial change. */
        if (rs.base_levels_count != base_levels_seen) {
            base_levels_seen = rs.base_levels_count;
            for (int k = 0; k < 4; k++) {
                pack_settings()->values[PS_LEVEL1 + k] = rs.base_levels[k];
                otc_ui_set_value(&ui, (otc_ui_setting_t)(OTC_UI_SET_LEVEL1 + k), rs.base_levels[k]);
                unsaved |= 1u << (PS_LEVEL1 + k);
            }
            memcpy(sent_levels, rs.base_levels, sizeof sent_levels); /* no need to echo them back */
            last_change = now;
        }
        st.jack = pack_headset_is_jack();
        if (gauge_ok && now - last_gauge >= GAUGE_EVERY_MS) {
            otc_max17048_reading_t r;
            last_gauge = now;
            if (otc_max17048_read(&gauge, &r) == OTC_OK) {
                last_reading = r;
                have_reading = true;
                int pct = r.soc_tenths / 10;
                st.battery_pct = (int8_t)(pct > 100 ? 100 : pct);
                /* Time left at the present drain; under 0.5 %/h is too slow to judge. */
                int drain = -r.rate_tenths_per_h;
                int hours = drain >= 5 ? r.soc_tenths / drain : -1;
                st.hours_left = (int16_t)(hours > 99 ? 99 : hours);
            }
        }

        otc_ui_out_t out;
        otc_ui_tick(&ui, &in, &st, now, &out);

        /* Settings the UI changed: in force at once, stored once left alone. */
        for (int i = 0; i < OTC_UI_SET_COUNT; i++) {
            if (!(out.changed & (1u << i))) {
                continue;
            }
            pack_setting_t ps = stored((otc_ui_setting_t)i);
            pack_settings()->values[ps] = ui.set.value[i];
            pack_apply_setting(ps, ui.set.value[i]);
            unsaved |= 1u << ps;
            last_change = now;
        }
        if (unsaved && (now - last_change >= SAVE_AFTER_MS || out.action == OTC_UI_ACTION_SETUP)) {
            for (int ps = 0; ps < PS_COUNT; ps++) {
                if (unsaved & (1u << ps)) {
                    otc_settings_set(pack_settings(), ps, pack_settings()->values[ps]);
                }
            }
            unsaved = 0;
        }
        if (out.action == OTC_UI_ACTION_SETUP) {
            device_restart_into_setup();
        } else if (out.action == OTC_UI_ACTION_FACTORY_RESET) {
            device_factory_reset();
        }

        /* To the radio, only what changed; a full queue is tried again next tick. */
        keys_dirty |= out.talk_mask != sent_talk || out.call_mask != sent_call || out.reply != sent_reply;
        if (keys_dirty && radio_set_keys(out.talk_mask, out.call_mask, out.reply)) {
            keys_dirty = false;
            sent_talk = out.talk_mask;
            sent_call = out.call_mask;
            sent_reply = out.reply;
        }
        uint8_t levels[4];
        for (int k = 0; k < 4; k++) {
            levels[k] = (uint8_t)ui.set.value[OTC_UI_SET_LEVEL1 + k];
        }
        levels_dirty |= memcmp(levels, sent_levels, sizeof levels) != 0;
        if (levels_dirty && radio_set_levels(levels)) {
            levels_dirty = false;
            memcpy(sent_levels, levels, sizeof levels);
        }
        if ((st.battery_pct != sent_pct || st.charging != sent_charging || now - last_battery >= BATTERY_EVERY_MS) &&
            radio_set_battery(st.battery_pct < 0 ? 0 : (uint8_t)st.battery_pct, st.charging)) {
            sent_pct = st.battery_pct;
            sent_charging = st.charging;
            last_battery = now;
        }

        if (out.motor != motor) {
            motor = out.motor;
            gpio_set_level(BP_GPIO_VIBRATION, motor);
        }
        show_lights(&out);

        if (oled_ok) {
            int32_t bright = out.dim ? 0 : ui.set.value[OTC_UI_SET_BRIGHT];
            if (bright != contrast_for) {
                contrast_for = bright;
                otc_sh1106_set_contrast(&oled, (uint8_t)(bright == 0 ? 0 : bright * 32 - 1)); /* 0: dimmed */
            }
            otc_ui_draw(&ui, &fb);
            if (now - last_screen >= SCREEN_MIN_MS && memcmp(&fb, &shown, sizeof fb) != 0) {
                last_screen = now;
                if (otc_sh1106_show(&oled, &fb) == OTC_OK) {
                    shown = fb;
                }
            }
        }
    }
}

static int cmd_battery(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    if (!gauge_ok) {
        printf("fuel gauge not answering (it is powered from the cell: is one fitted?)\n");
    } else if (!have_reading) {
        printf("no gauge reading yet\n");
    } else {
        const otc_max17048_reading_t *r = &last_reading;
        printf("cell %u mV | charge %u.%u %% | rate %+d.%u %%/h | alert %s\n", r->cell_mv, r->soc_tenths / 10,
               r->soc_tenths % 10, r->rate_tenths_per_h / 10, (unsigned)abs(r->rate_tenths_per_h % 10),
               r->alert ? "yes" : "no");
    }
    printf("charger: %s%s | USB %s\n", !((main_pins >> BP_MAIN_CHARGING) & 1u) ? "charging" : "not charging",
           !((main_pins >> BP_MAIN_CHARGE_DONE) & 1u) ? ", done" : "",
           (main_pins >> BP_MAIN_USB_PRESENT) & 1u ? "present" : "absent");
    return 0;
}

void ui_register(void)
{
    const esp_console_cmd_t cmd = {.command = "battery", .help = "Fuel gauge and charger", .func = cmd_battery};
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}

void ui_start_setup(otc_i2c_t *i2c, otc_tca9555_t *main_expander, const otc_ui_setup_t *screen,
                    void (*line)(char *buf, size_t size))
{
    setup_screen = screen;
    setup_line = line;
    ui_start(i2c, main_expander);
}

void ui_start(otc_i2c_t *i2c, otc_tca9555_t *main_expander)
{
    bus = i2c;
    exp_main = main_expander;
    xTaskCreateStaticPinnedToCore(ui_task, "ui", UI_STACK_BYTES / sizeof(StackType_t), NULL, UI_PRIORITY,
                                  task_stack, &task_tcb, UI_CORE);
}

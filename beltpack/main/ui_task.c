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
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "otc/board_beltpack.h"
#include "otc/drv/lp5024.h"
#include "otc/drv/max17048.h"
#include "otc/drv/sh1106.h"
#include "otc/drv/tca9555.h"
#include "device.h"
#include "otc/ui.h"
#include "otc/battery.h"
#include "otc/pair.h"
#include "otc/ui_pair.h"
#include "otc/ui_setup.h"
#include "pack_settings.h"
#include "radio.h"

#define TAG "ui"

#define UI_PRIORITY 5
#define UI_CORE 1
#define UI_STACK_BYTES 6144 /* X25519 for pairing needs about 2 KB of it */
#define SAVE_AFTER_MS 2000   /* store a dial's setting once it has been left alone this long */
#define SCREEN_MIN_MS 100    /* at most 10 screen updates a second */
#define GAUGE_EVERY_MS 2000
#define BATTERY_EVERY_MS 10000 /* resend the charge to the base this often anyway */
#define EMPTY_NOTICE_MS 3000 /* "Battery empty" shows this long before the pack switches off */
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
static otc_battery_guard_t battery_guard;
/* The latest gauge reading and charger pins, for the `battery` command. */
static otc_max17048_reading_t last_reading;
static bool have_reading;
static uint16_t main_pins = 0xffff;
static otc_fb_t fb, shown;
static bool lights_valid; /* false: the LED driver may have lost what show_lights last sent */
/* Top expander reads failed in a row; at TOP_LOST_READS the board counts as gone. */
#define TOP_LOST_READS 25
static int top_failures;

/* Setup mode: the screen it shows instead of the show's UI, and where its status line comes from. */
static const otc_ui_setup_t *setup_screen;
static void (*setup_line)(char *buf, size_t size);
#define SETUP_EXIT_MS 2000 /* Menu (back) held this long leaves setup mode */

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

/* The top board's expander, lights and screen. False if its expander does not answer; the show
 * loop then tries again every second, so a loose cable at switch-on (or one that comes loose and
 * is pushed back) does not leave the pack dark until restarted. */
static bool top_init(bool quiet)
{
    top_ok = otc_tca9555_init(&exp_top, bus, BP_I2C_EXP_TOP) == OTC_OK;
    if (!top_ok) {
        if (!quiet) {
            ESP_LOGE(TAG, "top IO expander (0x20) not answering: no talk keys, screen or lights (trying again)");
        }
        return false;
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
    lights_valid = false;
    memset(&shown, 0xff, sizeof shown); /* a fresh screen: draw it all */
    return true;
}

static void hardware_init(void)
{
    /* The gauge is on the main board: the battery level and the battery guard need it whether or
     * not the top board answers. */
    gauge_ok = otc_max17048_init(&gauge, bus) == OTC_OK;
    if (!gauge_ok) {
        ESP_LOGW(TAG, "fuel gauge (0x36) not answering: battery level unknown");
    }
    top_init(false);
}

/* The `press` console command (a test aid): buttons held, or dial clicks owed, as if by hand. */
enum { PRESS_BACK, PRESS_FUNC, PRESS_MENU, PRESS_KEY1 }; /* .. PRESS_KEY1 + 3 */
static volatile uint32_t press_until[PRESS_KEY1 + 4];
static volatile int8_t press_turn[2];

static bool pressed(int which, uint32_t now)
{
    return (int32_t)(press_until[which] - now) > 0;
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
        top_failures = 0;
    } else if (top_ok && ++top_failures >= TOP_LOST_READS) {
        /* Half a second without an answer: gone. The keys read released and the show loop looks
         * for the board again. */
        ESP_LOGE(TAG, "top board stopped answering: keys, screen and lights off until it is back");
        top_ok = leds_ok = oled_ok = false;
        top_failures = 0;
        top_prev = top_stable = 0xffff;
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
    uint32_t now = (uint32_t)esp_log_timestamp();
    in->back |= pressed(PRESS_BACK, now);
    in->func |= pressed(PRESS_FUNC, now);
    in->menu |= pressed(PRESS_MENU, now);
    for (int k = 0; k < 4; k++) {
        in->key[k] |= pressed(PRESS_KEY1 + k, now);
    }
    for (int d = 0; d < 2; d++) {
        in->dial[d] = (int8_t)(in->dial[d] + press_turn[d]);
        press_turn[d] = 0;
    }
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

/* A key profile (protocol.h bytes) onto the tiles; one that is not valid changes nothing. */
static void show_key_profile(const uint8_t bytes[OTC_KEY_PROFILE_BYTES])
{
    otc_key_profile_t keys[OTC_NUM_KEYS];
    if (!otc_key_profile_decode(keys, bytes, OTC_KEY_PROFILE_BYTES)) {
        return;
    }
    for (uint8_t k = 0; k < OTC_NUM_KEYS; k++) {
        otc_ui_set_key_profile(&ui, k, keys[k].channel, keys[k].talk, keys[k].listen);
    }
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
    if (!lights_valid) {
        memset(valid, 0, sizeof valid);
        lights_valid = true;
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

/* With no cell fitted, the gauge (powered from the battery pins) reads whatever holds them up on
 * USB: 4,778 mV and 147 % on a bare main board. A cell this charger fills stops at 4.2 V. */
#define NO_CELL_MV 4400
static bool no_cell;

/* Keeps a gauge reading. False when it can only mean that no cell is fitted: no battery level. */
static bool keep_reading(const otc_max17048_reading_t *r)
{
    last_reading = *r;
    no_cell = r->cell_mv > NO_CELL_MV;
    have_reading = !no_cell;
    return have_reading;
}

static void read_gauge(void)
{
    otc_max17048_reading_t r;
    if (gauge_ok && otc_max17048_read(&gauge, &r) == OTC_OK) {
        keep_reading(&r);
    }
}

/* After a gauge reading: true once the cell has stayed too low to go on (otc/battery.h). The
 * threshold is a setting, so a change applies at the next reading. */
static bool battery_empty(uint32_t now)
{
    if (!have_reading) {
        return false;
    }
    battery_guard.off_mv = (uint16_t)pack_setting(PS_OFF_MV);
    bool usb = (main_pins >> BP_MAIN_USB_PRESENT) & 1u;
    bool empty = otc_battery_guard_update(&battery_guard, last_reading.cell_mv, usb, now);
    if (empty) {
        ESP_LOGW(TAG, "battery empty: cell %u mV below %u mV for %lu s, switching off", last_reading.cell_mv,
                 battery_guard.off_mv, (unsigned long)(battery_guard.hold_ms / 1000));
    }
    return empty;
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
        if (in.menu && !back_was) { /* Menu is the back button */
            back_since = now;
        }
        back_was = in.menu;
        if (in.menu && now - back_since >= SETUP_EXIT_MS) {
            device_restart(); /* back to the show */
        }
        if (now - last_gauge >= GAUGE_EVERY_MS) {
            last_gauge = now;
            read_gauge();
            if (battery_empty(now)) {
                device_power_off(); /* setup mode has nothing unsaved */
            }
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

/* "Pair to base" (docs/OPERATING.md): a key pair of our own, the radio looks for a base in
 * pairing mode and swaps public keys with it, both work out the same code, and the person
 * holds Fn if it matches the base's. Then the new network is stored and the link starts on it.
 * Talk keys do nothing meanwhile: the pack is off its network while it pairs. */
static void pair_loop(void)
{
    static otc_ui_pair_t p;
    static uint8_t priv[OTC_X25519_BYTES], pub[OTC_X25519_BYTES], net_key[OTC_KEY_BYTES];
    uint16_t net_id = 0;
    uint8_t uid[OTC_UID_BYTES];
    esp_efuse_mac_get_default(uid); /* as the radio's link uses */
    otc_ui_pair_start(&p, (uint32_t)esp_log_timestamp());
    esp_fill_random(priv, sizeof priv);
    int64_t t0 = esp_timer_get_time();
    otc_x25519_public(pub, priv);
    ESP_LOGI(TAG, "pairing: key pair made in %lld ms", (long long)(esp_timer_get_time() - t0) / 1000);

    radio_status_t rs;
    radio_get_status(&rs);
    uint32_t answers_seen = rs.pair_answers;
    bool started = false, stopped = false, stop_pending = false, leaving = false;
    gpio_set_level(BP_GPIO_VIBRATION, 0);
    if (oled_ok) {
        otc_sh1106_set_contrast(&oled, 0xff);
    }
    TickType_t wake = xTaskGetTickCount();
    while (!leaving || stop_pending) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(OTC_UI_TICK_MS));
        uint32_t now = (uint32_t)esp_log_timestamp();
        otc_ui_input_t in = {0};
        otc_ui_status_t st = {0};
        read_inputs(&in, &st);
        if (!started && !stopped) { /* once: a full queue is tried again next tick */
            started = radio_pair_start(pub);
        }
        radio_get_status(&rs);
        if (p.state == OTC_UI_PAIR_SEARCHING && started) {
            otc_ui_pair_seen(&p, rs.pair_name);
            if (rs.pair_answers != answers_seen) {
                answers_seen = rs.pair_answers;
                uint8_t shared[OTC_X25519_BYTES], pair_key[OTC_KEY_BYTES];
                const uint8_t *base_pub = rs.pair_answer; /* the answer starts with it */
                uint16_t code = 0;
                t0 = esp_timer_get_time();
                otc_x25519(shared, priv, base_pub);
                bool ok = otc_pair_derive(shared, base_pub, pub, pair_key, &code) &&
                          otc_pair_answer_open(rs.pair_answer, pair_key, rs.pair_net_id, uid, net_key);
                ESP_LOGI(TAG, "pairing: answer from \"%s\" (network %u) %s in %lld ms; code %04u", rs.pair_name,
                         rs.pair_net_id, ok ? "checked" : "failed its check",
                         (long long)(esp_timer_get_time() - t0) / 1000, code);
                memset(shared, 0, sizeof shared);
                memset(pair_key, 0, sizeof pair_key);
                if (ok) {
                    net_id = rs.pair_net_id;
                    otc_ui_pair_found(&p, code, now);
                } else {
                    otc_ui_pair_fail(&p, "Bad answer", now);
                    stop_pending = true;
                }
            }
        }
        switch (otc_ui_pair_tick(&p, in.menu, in.back, now) /* Menu cancels, Back held accepts */) {
        case OTC_UI_PAIR_ACCEPT:
            if (device_set_net(net_id, net_key)) {
                ESP_LOGI(TAG, "pairing: paired to network %u (\"%s\")", net_id, p.base);
                otc_ui_pair_done(&p, now);
            } else {
                otc_ui_pair_fail(&p, "Could not save", now);
            }
            stop_pending = true;
            break;
        case OTC_UI_PAIR_CANCEL:
            stop_pending = true;
            break;
        case OTC_UI_PAIR_EXIT:
            leaving = true;
            stop_pending = started && !stopped; /* the old link back, if it was left */
            break;
        default:
            break;
        }
        if (stop_pending && radio_pair_stop()) {
            stop_pending = false;
            stopped = true;
        }
        /* The link light flashes blue while pairing; the rest are off. */
        otc_ui_out_t out = {0};
        if ((now / OTC_UI_FLASH_MS) & 1u) {
            out.led[OTC_UI_LED_LINK] = (otc_ui_rgb_t){0, 0, 160};
        }
        show_lights(&out);
        if (oled_ok) {
            otc_ui_draw_pair(&p, &fb);
            if (memcmp(&fb, &shown, sizeof fb) != 0 && otc_sh1106_show(&oled, &fb) == OTC_OK) {
                shown = fb;
            }
        }
    }
    memset(priv, 0, sizeof priv);
    memset(net_key, 0, sizeof net_key);
    ESP_LOGI(TAG, "pairing: done, UI stack free %u bytes",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
}

/* Counts the UI loop's ticks, for the watchdog; stays 0 if the UI never started. */
static volatile uint32_t heartbeat;

uint32_t ui_heartbeat(void)
{
    return heartbeat;
}

static void ui_task(void *arg)
{
    (void)arg;
    otc_battery_guard_init(&battery_guard, (uint16_t)pack_setting(PS_OFF_MV), OTC_BATTERY_HOLD_MS);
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
    uint8_t key_profile[OTC_KEY_PROFILE_BYTES];
    device_key_profile(key_profile); /* the last base's, until this one sends its own */
    show_key_profile(key_profile);
    bool welcome = device_needs_welcome();
    if (welcome) {
        otc_ui_welcome(&ui); /* new or factory reset: pair, web setup, or skip */
    }
    bool pair_now = device_pair_requested(); /* "Pair over the air" on setup mode's page */

    otc_ui_status_t st = {.battery_pct = -1, .hours_left = -1};
    uint32_t talk_off_seen = 0, key_profile_seen = 0;
    uint8_t sent_talk = 0, sent_call = 0, sent_levels[4] = {0};
    bool sent_reply = false, keys_dirty = true, levels_dirty = true, motor = false;
    int8_t sent_pct = -2;
    bool sent_charging = false;
    uint32_t last_battery = 0, last_gauge = 0, last_screen = 0, last_change = 0, last_retry = now;
    uint32_t unsaved = 0; /* stored settings (bit n = pack_setting_t n) changed by the UI, not yet saved */
    int32_t contrast_for = -1;
    uint32_t base_levels_seen = 0;
    uint32_t off_at = 0; /* the battery is empty: switch off at this time */
    TickType_t wake = xTaskGetTickCount();

    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(OTC_UI_TICK_MS));
        heartbeat++;
        now = (uint32_t)(esp_log_timestamp());

        /* Parts that did not answer: look again (a quiet I2C probe each). */
        if ((!top_ok || !gauge_ok) && now - last_retry >= 1000) {
            last_retry = now;
            if (!top_ok && top_init(true)) {
                ESP_LOGI(TAG, "top board answering again");
                contrast_for = -1;
            }
            if (!gauge_ok && (gauge_ok = otc_max17048_init(&gauge, bus) == OTC_OK)) {
                ESP_LOGI(TAG, "fuel gauge answering again");
                last_gauge = now - GAUGE_EVERY_MS; /* read it now */
            }
        }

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
        /* A key profile from the base: on the tiles at once, kept for the next switch-on (a
         * flash write only when it changed). */
        if (rs.key_profile_count != key_profile_seen) {
            key_profile_seen = rs.key_profile_count;
            show_key_profile(rs.key_profile);
            if (!device_set_key_profile(rs.key_profile)) {
                ESP_LOGW(TAG, "key profile not stored");
            }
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
            bool fresh = otc_max17048_read(&gauge, &r) == OTC_OK && keep_reading(&r);
            if (no_cell) {
                st.battery_pct = -1; /* no cell fitted: the status bar says USB */
                st.hours_left = -1;
            }
            if (fresh) {
                int pct = r.soc_tenths / 10;
                st.battery_pct = (int8_t)(pct > 100 ? 100 : pct);
                /* Time left at the present drain; under 0.5 %/h is too slow to judge. */
                int drain = -r.rate_tenths_per_h;
                int hours = drain >= 5 ? r.soc_tenths / drain : -1;
                st.hours_left = (int16_t)(hours > 99 ? 99 : hours);
                if (off_at == 0 && battery_empty(now)) {
                    off_at = now + EMPTY_NOTICE_MS;
                    otc_ui_notice(&ui, "Battery empty");
                }
            }
        }
        if (off_at != 0 && (int32_t)(now - off_at) >= 0) {
            for (int ps = 0; ps < PS_COUNT; ps++) { /* keep what the dials changed */
                if (unsaved & (1u << ps)) {
                    otc_settings_set(pack_settings(), ps, pack_settings()->values[ps]);
                }
            }
            gpio_set_level(BP_GPIO_VIBRATION, 1); /* a long buzz, so the wearer knows why it went quiet */
            vTaskDelay(pdMS_TO_TICKS(400));
            device_power_off();
        }

        otc_ui_out_t out;
        otc_ui_tick(&ui, &in, &st, now, &out);
        if (pair_now && now - ui.splash_until < 0x80000000u) { /* once the start-up screen is over */
            pair_now = false;
            out.action = OTC_UI_ACTION_PAIR;
        }
        if (welcome && out.action != OTC_UI_ACTION_NONE) {
            welcome = false;
            device_set_welcomed(); /* answered: not shown again until a factory reset */
        }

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
        if (unsaved && (now - last_change >= SAVE_AFTER_MS || out.action != OTC_UI_ACTION_NONE)) {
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
        } else if (out.action == OTC_UI_ACTION_PAIR) {
            pair_loop();
            /* Back to the show's screens: send the keys again, redo the brightness, and carry
             * on from now rather than catch up the ticks pairing took. */
            keys_dirty = levels_dirty = true;
            contrast_for = -1;
            motor = false;
            wake = xTaskGetTickCount();
            continue;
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
    } else if (no_cell) {
        printf("cell %u mV: more than any cell holds, so none is fitted (no battery level)\n", last_reading.cell_mv);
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

static int cmd_press(int argc, char **argv)
{
    static const char *names[] = {"back", "fn", "menu", "key1", "key2", "key3", "key4"};
    if (argc >= 3 && (strcmp(argv[1], "left") == 0 || strcmp(argv[1], "right") == 0)) {
        int clicks = atoi(argv[2]);
        press_turn[argv[1][0] == 'r'] = (int8_t)(clicks > 50 ? 50 : clicks < -50 ? -50 : clicks);
        return 0;
    }
    for (int i = 0; argc >= 2 && i < (int)(sizeof names / sizeof names[0]); i++) {
        if (strcmp(argv[1], names[i]) == 0) {
            int ms = argc > 2 ? atoi(argv[2]) : 100;
            press_until[i] = (uint32_t)esp_log_timestamp() + (uint32_t)(ms < 40 ? 40 : ms > 10000 ? 10000 : ms);
            return 0;
        }
    }
    printf("press <back|fn|menu|key1..key4> [ms, default 100] | press <left|right> <clicks, + clockwise>\n");
    return 1;
}

void ui_register(void)
{
    const esp_console_cmd_t cmd = {.command = "battery", .help = "Fuel gauge and charger", .func = cmd_battery};
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
    const esp_console_cmd_t press = {.command = "press",
                                     .help = "Press a button or turn a dial as if by hand (test aid): press menu",
                                     .func = cmd_press};
    ESP_ERROR_CHECK(esp_console_cmd_register(&press));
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

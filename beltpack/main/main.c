/*
 * OpenTheatreComms beltpack firmware (ESP32-S3).
 *
 * The audio path (microphone -> Opus -> radio, radio -> playout buffer -> Opus -> earpiece)
 * on either headset, with sidetone; the radio link to a base (radio.c); and a console to
 * change settings and read the measurements.
 *
 * Core 1 runs audio and this control loop. Core 0 runs the radio task.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "bench.h"
#include "frame_test.h"
#include "device.h"
#include "esp_ota_ops.h"
#include "setup_mode.h"
#include "pack_settings.h"
#include "radio.h"
#include "ui_task.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_console.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "otc/board_beltpack.h"
#include "otc/drv/tca9555.h"
#include "otc/esp_i2c.h"

#define TAG "pack"

/* Jack sense thresholds, in millivolts on the 3.5 mm mic line with the bias on. Measured on the
 * first beltpack (2026-12-03): about 2990 with nothing plugged in, 1840 to 2010 with a headset.
 * The upper threshold sits halfway. */
#define JACK_MIC_MAX_MV 2500 /* below this, something is loading the line: a headset mic */
#define JACK_MIC_MIN_MV 150  /* below this, the line is shorted: a plug with no mic */

#define BUTTON_TAP_MAX_MS 600
#define BUTTON_OFF_MS 1500

static otc_i2c_t bus;
static otc_tca9555_t exp_main;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t adc_cal;
static int jack_mv;
static bool jack_present; /* jack sense's verdict: a 3.5 mm headset with a mic is plugged in */

/* --- console --- */

static double dbfs(double mean_square)
{
    return mean_square <= 0 ? -96.0 : 10.0 * log10(mean_square / (32768.0 * 32768.0));
}

static void print_stats(const audio_stats_t *s)
{
    if (s->frames == 0) {
        printf("no frames processed\n");
        return;
    }
    double enc = (double)s->encode_us_total / s->frames, dec = (double)s->decode_us_total / s->frames;
    printf("%lu frames | encode %.0f us avg, %lu max | decode %.0f us avg, %lu max | CPU %.1f %% avg, "
           "%.1f %% worst | %lu over 20 ms\n",
           (unsigned long)s->frames, enc, (unsigned long)s->encode_us_max, dec, (unsigned long)s->decode_us_max,
           (enc + dec) / 200.0, (s->encode_us_max + s->decode_us_max) / 200.0, (unsigned long)s->over_budget);
    printf("mic %.1f dBFS rms, %.1f dBFS peak, %lu samples at full scale, %lu jumps, %lu limited | %lu bytes a frame | "
           "lost %lu, recovered %lu, concealed %lu\n",
           dbfs((double)s->mic_square_sum / ((double)s->frames * 320.0)),
           dbfs((double)s->mic_peak * (double)s->mic_peak), (unsigned long)s->mic_full,
           (unsigned long)s->mic_jumps, (unsigned long)s->mic_limited, (unsigned long)s->bytes_per_frame,
           (unsigned long)s->dropped, (unsigned long)s->recovered, (unsigned long)s->concealed);
    printf("longest frame period %lu us (20000 expected) | I2S errors %lu | audio stack free %lu bytes | "
           "jack sense %d mV | frames from the radio %lu\n",
           (unsigned long)s->frame_us_max, (unsigned long)s->i2s_errors, (unsigned long)s->stack_free, jack_mv,
           (unsigned long)s->from_radio);
}

static int cmd_stats(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    audio_stats_t s;
    audio_get_stats(&s, true);
    print_stats(&s);
    return 0;
}

static int cmd_watch(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 10;
    audio_stats_t s;
    audio_get_stats(&s, true);
    for (int i = 0; i < seconds && i < 3600; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        audio_get_stats(&s, true);
        print_stats(&s);
    }
    return 0;
}

static int cmd_show(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    static const char *const headsets[] = {"auto", "xlr", "jack"};
    static const char *const loops[] = {"radio", "codec", "direct", "off"};
    const otc_settings_t *st = pack_settings();
    for (size_t i = 0; i < st->count; i++) {
        const otc_setting_def_t *d = &st->defs[i];
        char allowed[48];
        otc_setting_describe(d, allowed, sizeof allowed);
        if (i == PS_HEADSET) {
            printf("  %-9s %-6s (auto, xlr or jack)  %s%s\n", d->key, headsets[st->values[i]], d->help,
                   st->values[i] == d->def ? "" : "  [changed]");
        } else {
            printf("  %-9s %-6ld (%s)  %s%s\n", d->key, (long)st->values[i], allowed, d->help,
                   st->values[i] == d->def ? "" : "  [changed]");
        }
    }
    audio_settings_t a;
    audio_get_settings(&a);
    printf("  in use: %s headset | not kept: loss %d %%, loop %s\n", a.headset ? "3.5 mm" : "XLR", a.loss,
           loops[a.loop]);
    return 0;
}

bool pack_jack_present(void)
{
    return jack_present;
}

bool pack_headset_is_jack(void)
{
    int32_t h = pack_setting(PS_HEADSET);
    return h == PS_HEADSET_JACK || (h == PS_HEADSET_AUTO && jack_present);
}

/* Send one stored setting to the audio task. Levels and brightness need nothing here: the UI
 * task reads the stored values every tick. False if audio is not running. */
bool pack_apply_setting(pack_setting_t which, int32_t v)
{
    if (which == PS_HEADSET) {
        return audio_set(AUDIO_SET_HEADSET, v == PS_HEADSET_JACK || (v == PS_HEADSET_AUTO && jack_present));
    }
    int id = pack_setting_audio_id(which);
    return id < 0 || audio_set((audio_setting_t)id, (int)v);
}

static bool parse_int(const char *text, int32_t *out)
{
    char *end;
    long v = strtol(text, &end, 10);
    if (end == text || *end != '\0') {
        return false;
    }
    *out = (int32_t)v;
    return true;
}

static int cmd_set(int argc, char **argv)
{
    otc_settings_t *st = pack_settings();
    if (argc == 2 && strcmp(argv[1], "defaults") == 0) {
        int err = otc_settings_reset(st);
        bool running = true;
        for (int i = 0; i < PS_COUNT; i++) {
            running &= pack_apply_setting((pack_setting_t)i, st->values[i]);
        }
        printf("back to defaults%s%s\n", err == OTC_OK ? "" : " (but the stored copy could not be erased)",
               running ? "" : "; audio is not running, so they apply at the next start");
        return err == OTC_OK ? 0 : 1;
    }
    /* Test aids, never kept. */
    if (argc == 3 && strcmp(argv[1], "loop") == 0) {
        int v = strcmp(argv[2], "radio") == 0    ? AUDIO_LOOP_RADIO
                : strcmp(argv[2], "codec") == 0  ? AUDIO_LOOP_CODEC
                : strcmp(argv[2], "direct") == 0 ? AUDIO_LOOP_DIRECT
                                                 : AUDIO_LOOP_OFF;
        return audio_set(AUDIO_SET_LOOP, v) ? 0 : 1;
    }
    if (argc == 3 && strcmp(argv[1], "loss") == 0) {
        return audio_set(AUDIO_SET_LOSS, atoi(argv[2])) ? 0 : 1;
    }
    int index = argc == 3 ? otc_settings_find(st, argv[1]) : -1;
    if (index < 0) {
        printf("set <name> <value>   change a setting and keep it (names and values: show)\n"
               "set defaults         every setting back to its default\n"
               "set loss <0..90>     throw away this share of frames (test aid, not kept)\n"
               "set loop radio|codec|direct|off   what the earpiece carries (test aid, not kept)\n");
        return 1;
    }
    int32_t v;
    if (index == PS_HEADSET && strcmp(argv[2], "auto") == 0) {
        v = PS_HEADSET_AUTO;
    } else if (index == PS_HEADSET && strcmp(argv[2], "xlr") == 0) {
        v = PS_HEADSET_XLR;
    } else if (index == PS_HEADSET && strcmp(argv[2], "jack") == 0) {
        v = PS_HEADSET_JACK;
    } else if (!parse_int(argv[2], &v)) {
        printf("%s: '%s' is not a number\n", argv[1], argv[2]);
        return 1;
    }
    int err = otc_settings_set(st, index, v);
    if (err == OTC_ERR_ARG) {
        char allowed[48];
        otc_setting_describe(&st->defs[index], allowed, sizeof allowed);
        printf("%s: %ld is not allowed (%s)\n", argv[1], (long)v, allowed);
        return 1;
    }
    if (err != OTC_OK) {
        printf("%s: changed, but could not be stored: it will be lost at power-off\n", argv[1]);
    }
    if (!pack_apply_setting((pack_setting_t)index, v)) {
        printf("%s: kept; audio is not running (see the start-up log), so it applies at the next start\n",
               argv[1]);
    }
    return err == OTC_OK ? 0 : 1;
}

static int cmd_off(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    device_power_off();
    return 0;
}

static void start_console(bool show)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = "pack>";
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dev, &repl_config, &repl));
    static const esp_console_cmd_t cmds[] = {
        {.command = "stats", .help = "Audio measurements since the last call", .func = cmd_stats},
        {.command = "watch", .help = "Measurements every second: watch [seconds]", .func = cmd_watch},
        {.command = "show", .help = "Settings, their allowed values, and which headset is in use", .func = cmd_show},
        {.command = "set", .help = "Change a setting and keep it: set <name> <value>, set defaults", .func = cmd_set},
        {.command = "off", .help = "Switch the pack off", .func = cmd_off},
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0] && show; i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
    if (show) {
        bench_register();
        frame_test_register();
        radio_register();
    }
    device_register();
    ui_register();
    esp_console_register_help_command();
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

/* --- control loop --- */

static void jack_sense_init(void)
{
    const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    const adc_oneshot_chan_cfg_t chan = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    const adc_cali_curve_fitting_config_t fit = {
        .unit_id = ADC_UNIT_1, .chan = ADC_CHANNEL_0, .atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    if (adc_oneshot_new_unit(&unit, &adc) != ESP_OK ||
        adc_oneshot_config_channel(adc, ADC_CHANNEL_0, &chan) != ESP_OK ||
        adc_cali_create_scheme_curve_fitting(&fit, &adc_cal) != ESP_OK) {
        ESP_LOGW(TAG, "jack sense unavailable: staying on the XLR headset unless told otherwise");
        adc = NULL;
    }
}

/* Decide which headset is in use from the 3.5 mm mic line, and switch when it has read the
 * same way three times running. */
static void jack_sense_poll(void)
{
    static int votes, current = 0;
    if (adc == NULL || adc_oneshot_get_calibrated_result(adc, adc_cal, ADC_CHANNEL_0, &jack_mv) != ESP_OK) {
        return;
    }
    int want = jack_mv < JACK_MIC_MAX_MV && jack_mv > JACK_MIC_MIN_MV;
    votes = want != current ? votes + 1 : 0;
    if (votes >= 3) {
        votes = 0;
        current = want;
        jack_present = want;
        if (pack_setting(PS_HEADSET) == PS_HEADSET_AUTO) {
            ESP_LOGI(TAG, "jack sense %d mV: using the %s headset", jack_mv, want ? "3.5 mm" : "XLR");
            audio_set(AUDIO_SET_HEADSET, want);
        }
    }
}

/* Side button: a tap toggles the flashlight, a long press switches the pack off. */
static void button_poll(uint32_t now_ms)
{
    static bool armed, down, lamp, off_pending;
    static uint32_t down_at;
    uint16_t pins;
    if (otc_tca9555_read(&exp_main, &pins) != OTC_OK) {
        return; /* a faulty expander must not stop anything else */
    }
    bool pressed = ((pins >> BP_MAIN_BTN_POWER) & 1u) == 0;
    /* The press that switched the pack on may still be going when this first runs, about
     * 1.7 s after power-on. It is neither a tap nor a hold: counted as one, a long switch-on
     * press switched the pack straight off again, and a medium one lit the flashlight. Nothing
     * counts until the button has been let go once. */
    if (!armed) {
        armed = !pressed;
        return;
    }
    if (pressed && !down) {
        down_at = now_ms;
    } else if (pressed && !off_pending && now_ms - down_at >= BUTTON_OFF_MS) {
        off_pending = true;
        gpio_set_level(BP_GPIO_VIBRATION, 1); /* a buzz says "let go now" */
        vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(BP_GPIO_VIBRATION, 0);
    } else if (!pressed && down) {
        if (off_pending) {
            device_power_off();
        } else if (now_ms - down_at <= BUTTON_TAP_MAX_MS) {
            lamp = !lamp;
            gpio_set_level(BP_GPIO_FLASHLIGHT, lamp);
        }
    }
    down = pressed;
}

/* Menu held while the pack is switched on, for a second: start in setup mode (the brief's
 * maintenance mode, docs/OPERATING.md). Only waits when Menu is down at the first look. */
#define SETUP_HOLD_MS 1000

static bool menu_held_at_start(void)
{
    for (uint32_t waited = 0;; waited += 20) {
        uint16_t pins;
        if (otc_tca9555_read(&exp_main, &pins) != OTC_OK || ((pins >> BP_MAIN_BTN_MENU) & 1u)) {
            return false; /* not pressed, let go, or no expander */
        }
        if (waited >= SETUP_HOLD_MS) {
            gpio_set_level(BP_GPIO_VIBRATION, 1); /* a buzz: setup mode it is, let go */
            vTaskDelay(pdMS_TO_TICKS(150));
            gpio_set_level(BP_GPIO_VIBRATION, 0);
            ESP_LOGI(TAG, "Menu held at start: setup mode");
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void app_main(void)
{
    device_power_hold(true); /* first: the user may be letting go of the button already */

    const gpio_config_t outputs = {
        .pin_bit_mask = BIT64(BP_GPIO_VIBRATION) | BIT64(BP_GPIO_FLASHLIGHT) | BIT64(BP_GPIO_ANT_SWITCH),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_set_level(BP_GPIO_VIBRATION, 0);
    gpio_set_level(BP_GPIO_FLASHLIGHT, 0);
    gpio_set_level(BP_GPIO_ANT_SWITCH, 1);
    gpio_config(&outputs);

    const otc_esp_i2c_config_t i2c = {
        .sda_gpio = BP_GPIO_I2C_SDA, .scl_gpio = BP_GPIO_I2C_SCL, .hz = 400000, .internal_pullups = true};
    ESP_ERROR_CHECK(otc_esp_i2c_init(&bus, &i2c));
    if (otc_tca9555_init(&exp_main, &bus, BP_I2C_EXP_MAIN) != OTC_OK) {
        ESP_LOGE(TAG, "main IO expander (0x21) not answering: buttons and power-off will not work");
    }

    /* For the flash auto-suspend check (docs/BRINGUP.md): which flash chip this module has. */
#ifdef CONFIG_SPI_FLASH_AUTO_SUSPEND
    const char *suspend = "on";
#else
    const char *suspend = "off";
#endif
    uint32_t flash_id = 0;
    if (esp_flash_read_id(NULL, &flash_id) == ESP_OK) {
        ESP_LOGI(TAG, "flash chip id %06lX, auto-suspend %s", (unsigned long)flash_id, suspend);
    }

    pack_settings_init();
    device_init();

    if (device_setup_requested() || menu_held_at_start()) {
        /* Setup mode: no audio or radio, the hotspot instead (setup_mode.c). */
        setup_mode_start(&bus, &exp_main);
        start_console(false);
        for (;;) {
            button_poll((uint32_t)esp_log_timestamp());
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    /* A fault in audio is reported, not fatal: the console stays up to investigate. Jack sense
     * has not run yet, so "by jack sense" starts on the XLR headset and switches if needed. */
    audio_settings_t initial;
    pack_settings_to_audio(&initial, false);
    esp_err_t err = audio_start(&bus, &initial);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "audio did not start (%s)", esp_err_to_name(err));
    }
    /* The radio runs whether or not audio started: a pack with a faulty codec chip still
     * keeps its slot and its keys still talk to the base. */
    radio_start();
    ui_start(&bus, &exp_main);
    jack_sense_init();
    start_console(true);
    ESP_LOGI(TAG, "beltpack: type 'help'. Side button: tap = flashlight, hold = off.");

    uint32_t tick = 0;
    otc_link_state_t last_state = OTC_LINK_SCAN;
    /* A new firmware runs on trial: if it has not lasted this long, the next start goes back to
     * the old one (rollback, partitions.csv). */
    esp_ota_img_states_t ota_state;
    bool on_trial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &ota_state) == ESP_OK &&
                    ota_state == ESP_OTA_IMG_PENDING_VERIFY;
    for (;;) {
        uint32_t now = (uint32_t)(esp_log_timestamp());
        button_poll(now);
        device_watch_poll(now);
        radio_status_t rs;
        radio_get_status(&rs);
        if (rs.state != last_state && rs.radio_ok) {
            if (rs.state == OTC_LINK_CONNECTED) {
                ESP_LOGI(TAG, "connected to cell %u as pack %u", rs.cell_id, rs.pack_id);
            } else {
                ESP_LOGI(TAG, "radio link: %s", rs.state == OTC_LINK_SCAN ? "looking for a base" : "joining");
            }
            last_state = rs.state;
        }
        if (tick % 10 == 0) {
            jack_sense_poll();
        }
        if (on_trial && tick == 10000 / 20) {
            on_trial = false;
            esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGI(TAG, "new firmware has run 10 s: kept");
        }
        tick++;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

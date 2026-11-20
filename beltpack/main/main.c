/*
 * OpenTheatreComms beltpack firmware (ESP32-S3).
 *
 * Milestone 1: the audio path on its own. Microphone -> Opus -> playout buffer -> Opus ->
 * earpiece, on either headset, with sidetone, and a console to change settings and read
 * the measurements (CPU time per frame, stack, levels). No radio yet.
 *
 * Core 1 runs audio and this control loop. Core 0 is left free for the radio.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "bench.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_console.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "otc/board_beltpack.h"
#include "otc/drv/tca9555.h"
#include "otc/esp_i2c.h"

#define TAG "pack"

/* Jack sense thresholds, in millivolts on the 3.5 mm mic line with the bias on. Placeholders
 * until the bring-up `sense` test gives real figures: about 2900 with nothing plugged in. */
#define JACK_MIC_MAX_MV 2600 /* below this, something is loading the line: a headset mic */
#define JACK_MIC_MIN_MV 150  /* below this, the line is shorted: a plug with no mic */

#define BUTTON_TAP_MAX_MS 600
#define BUTTON_OFF_MS 1500

static otc_i2c_t bus;
static otc_tca9555_t exp_main;
static adc_oneshot_unit_handle_t adc;
static adc_cali_handle_t adc_cal;
static bool headset_auto = true;
static int jack_mv;

/* --- power --- */

static void power_hold(bool on)
{
    if (on) {
        gpio_set_level(BP_GPIO_PWR_HOLD, 1);
        const gpio_config_t cfg = {.pin_bit_mask = BIT64(BP_GPIO_PWR_HOLD), .mode = GPIO_MODE_INPUT_OUTPUT};
        gpio_config(&cfg);
        gpio_set_level(BP_GPIO_PWR_HOLD, 1);
        gpio_hold_en(BP_GPIO_PWR_HOLD); /* stays high through a restart or a re-flash */
    } else {
        gpio_hold_dis(BP_GPIO_PWR_HOLD);
        gpio_set_level(BP_GPIO_PWR_HOLD, 0);
    }
}

static void power_off(void)
{
    ESP_LOGI(TAG, "switching off");
    audio_set(AUDIO_SET_LOOP, AUDIO_LOOP_OFF);
    audio_set(AUDIO_SET_SIDETONE, 0);
    gpio_set_level(BP_GPIO_FLASHLIGHT, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    power_hold(false);
    /* The regulator stays on while the button is still held; it drops when it is let go. */
    vTaskDelay(portMAX_DELAY);
}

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
           "%.1f %% worst\n",
           (unsigned long)s->frames, enc, (unsigned long)s->encode_us_max, dec, (unsigned long)s->decode_us_max,
           (enc + dec) / 200.0, (s->encode_us_max + s->decode_us_max) / 200.0);
    printf("mic %.1f dBFS rms, %.1f dBFS peak | %lu bytes a frame | lost %lu, recovered %lu, concealed %lu\n",
           dbfs((double)s->mic_square_sum / ((double)s->frames * 320.0)),
           dbfs((double)s->mic_peak * (double)s->mic_peak), (unsigned long)s->bytes_per_frame,
           (unsigned long)s->dropped, (unsigned long)s->recovered, (unsigned long)s->concealed);
    printf("longest frame period %lu us (20000 expected) | I2S errors %lu | audio stack free %lu bytes | "
           "jack sense %d mV\n",
           (unsigned long)s->frame_us_max, (unsigned long)s->i2s_errors, (unsigned long)s->stack_free, jack_mv);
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
    static const char *const loops[] = {"codec", "direct", "off"};
    audio_settings_t s;
    audio_get_settings(&s);
    printf("headset %s%s | gain xlr %d dB, jack %d dB | vol %d dB | side %d | rate %d b/s%s | band %d Hz | cx %d | fec %d | "
           "loss %d %% | depth %d | loop %s\n",
           s.headset ? "jack" : "xlr", headset_auto ? " (auto)" : "", s.mic_gain[0], s.mic_gain[1], s.volume,
           s.sidetone, s.bitrate, s.vbr ? " vbr" : " cbr", s.band, s.complexity, s.fec, s.loss, s.depth, loops[s.loop]);
    return 0;
}

static int cmd_set(int argc, char **argv)
{
    static const struct {
        const char *name;
        audio_setting_t what;
        const char *help;
    } names[] = {
        {"gain", AUDIO_SET_MIC_GAIN, "mic gain for the headset in use, -12..55 dB"},
        {"vol", AUDIO_SET_VOLUME, "earpiece volume, -57..6 dB"},
        {"side", AUDIO_SET_SIDETONE, "sidetone, 0 = off, 1..8 = -15..+6 dB"},
        {"rate", AUDIO_SET_BITRATE, "Opus bit rate, 6000..25600 b/s"},
        {"cx", AUDIO_SET_COMPLEXITY, "Opus complexity, 0..10"},
        {"fec", AUDIO_SET_FEC, "loss recovery data in each packet, 0 or 1"},
        {"vbr", AUDIO_SET_VBR, "variable bit rate (frames vary, never over the slot), 0 or 1"},
        {"band", AUDIO_SET_BAND, "highest audio frequency sent: 4000, 6000 or 8000 Hz"},
        {"loss", AUDIO_SET_LOSS, "throw away this percentage of frames, 0..90"},
        {"depth", AUDIO_SET_DEPTH, "playout buffer, 1..4 frames"},
    };
    if (argc == 3 && strcmp(argv[1], "headset") == 0) {
        headset_auto = strcmp(argv[2], "auto") == 0;
        if (!headset_auto) {
            audio_set(AUDIO_SET_HEADSET, strcmp(argv[2], "jack") == 0);
        }
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "loop") == 0) {
        int v = strcmp(argv[2], "codec") == 0 ? AUDIO_LOOP_CODEC
                : strcmp(argv[2], "direct") == 0 ? AUDIO_LOOP_DIRECT : AUDIO_LOOP_OFF;
        audio_set(AUDIO_SET_LOOP, v);
        return 0;
    }
    for (size_t i = 0; argc == 3 && i < sizeof names / sizeof names[0]; i++) {
        if (strcmp(argv[1], names[i].name) == 0) {
            if (!audio_set(names[i].what, atoi(argv[2]))) {
                printf("audio is not running (see the start-up log), or is busy: not changed\n");
                return 1;
            }
            return 0;
        }
    }
    printf("set headset auto|xlr|jack\nset loop codec|direct|off\n");
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        printf("set %-5s <n>   %s\n", names[i].name, names[i].help);
    }
    return 1;
}

static int cmd_off(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    power_off();
    return 0;
}

static void start_console(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = "pack>";
    esp_console_dev_usb_serial_jtag_config_t dev = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&dev, &repl_config, &repl));
    static const esp_console_cmd_t cmds[] = {
        {.command = "stats", .help = "Audio measurements since the last call", .func = cmd_stats},
        {.command = "watch", .help = "Measurements every second: watch [seconds]", .func = cmd_watch},
        {.command = "show", .help = "Current settings", .func = cmd_show},
        {.command = "set", .help = "Change a setting: set <name> <value> (set alone lists them)", .func = cmd_set},
        {.command = "off", .help = "Switch the pack off", .func = cmd_off},
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
    bench_register();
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
        if (headset_auto) {
            ESP_LOGI(TAG, "jack sense %d mV: using the %s headset", jack_mv, want ? "3.5 mm" : "XLR");
            audio_set(AUDIO_SET_HEADSET, want);
        }
    }
}

/* Side button: a tap toggles the flashlight, a long press switches the pack off. */
static void button_poll(uint32_t now_ms)
{
    static bool down, lamp, off_pending;
    static uint32_t down_at;
    uint16_t pins;
    if (otc_tca9555_read(&exp_main, &pins) != OTC_OK) {
        return; /* a faulty expander must not stop anything else */
    }
    bool pressed = ((pins >> BP_MAIN_BTN_POWER) & 1u) == 0;
    if (pressed && !down) {
        down_at = now_ms;
    } else if (pressed && !off_pending && now_ms - down_at >= BUTTON_OFF_MS) {
        off_pending = true;
        gpio_set_level(BP_GPIO_VIBRATION, 1); /* a buzz says "let go now" */
        vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(BP_GPIO_VIBRATION, 0);
    } else if (!pressed && down) {
        if (off_pending) {
            power_off();
        } else if (now_ms - down_at <= BUTTON_TAP_MAX_MS) {
            lamp = !lamp;
            gpio_set_level(BP_GPIO_FLASHLIGHT, lamp);
        }
    }
    down = pressed;
}

void app_main(void)
{
    power_hold(true); /* first: the user may be letting go of the button already */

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

    /* A fault in audio is reported, not fatal: the console stays up to investigate. */
    esp_err_t err = audio_start(&bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "audio did not start (%s)", esp_err_to_name(err));
    }
    jack_sense_init();
    start_console();
    ESP_LOGI(TAG, "beltpack milestone 1: type 'help'. Side button: tap = flashlight, hold = off.");

    uint32_t tick = 0;
    for (;;) {
        uint32_t now = (uint32_t)(esp_log_timestamp());
        button_poll(now);
        if (tick % 10 == 0) {
            jack_sense_poll();
        }
        tick++;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

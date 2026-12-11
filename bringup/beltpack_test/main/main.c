/*
 * Beltpack bring-up test app (ESP32-S3, main PCB rev 0.1 + top PCB rev 0.1).
 * See docs/BRINGUP.md for how to flash it and what each test should show.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "driver/gpio.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "otc/board_beltpack.h"
#include "otc/bringup.h"
#include "otc/bringup_radio.h"
#include "otc/drv/lis3dh.h"
#include "otc/drv/lp5024.h"
#include "otc/drv/max17048.h"
#include "otc/drv/sh1106.h"
#include "otc/drv/tca9555.h"
#include "otc/esp_i2c.h"

static otc_i2c_t bus;
static otc_tca9555_t exp_main, exp_top;
static otc_lr20xx_hal_t radio_hal;

static void set_antenna(int index)
{
    gpio_set_level(BP_GPIO_ANT_SWITCH, index == 0 ? 1 : 0); /* high = antenna A */
}

#define BIT_OF(pins, n) (((pins) >> (n)) & 1u)

/* --- power latch --- */

static void power_hold_on(void)
{
    /* Set the level before the pin becomes an output, so it never drives low. */
    gpio_set_level(BP_GPIO_PWR_HOLD, 1);
    const gpio_config_t hold = {
        .pin_bit_mask = BIT64(BP_GPIO_PWR_HOLD),
        .mode = GPIO_MODE_INPUT_OUTPUT,
    };
    gpio_config(&hold);
    gpio_set_level(BP_GPIO_PWR_HOLD, 1);
    /* Latch the pin so it stays high through a restart, a crash or a re-flash. */
    gpio_hold_en(BP_GPIO_PWR_HOLD);
}

static void board_gpio_init(void)
{
    const gpio_config_t outputs = {
        .pin_bit_mask = BIT64(BP_GPIO_VIBRATION) | BIT64(BP_GPIO_FLASHLIGHT) | BIT64(BP_GPIO_ANT_SWITCH),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_set_level(BP_GPIO_VIBRATION, 0);
    gpio_set_level(BP_GPIO_FLASHLIGHT, 0);
    gpio_set_level(BP_GPIO_ANT_SWITCH, 1); /* antenna A */
    gpio_config(&outputs);
    /* The dials and the interrupt line have pull-ups on the top board; the internal ones are
     * added so the lines do not float if the top board is missing. */
    const gpio_config_t inputs = {
        .pin_bit_mask = BIT64(BP_GPIO_EXP_INT) | BIT64(BP_GPIO_ENC_L_A) | BIT64(BP_GPIO_ENC_L_B) |
                        BIT64(BP_GPIO_ENC_R_A) | BIT64(BP_GPIO_ENC_R_B),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&inputs);
}

/* --- tests --- */

static const char *reset_reason_name(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_SW: return "software restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "brown-out (supply dipped)";
    case ESP_RST_USB: return "USB (flashing tool)";
    case ESP_RST_JTAG: return "JTAG";
    default: return "other";
    }
}

static void test_chip(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    bu_info("ESP-IDF %s, ESP32-S3 revision v%d.%d, %d cores", esp_get_idf_version(),
            chip.revision / 100, chip.revision % 100, chip.cores);
    bu_info("pack ID (MAC) %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
            mac[5]);
    bu_info("last reset: %s", reset_reason_name(esp_reset_reason()));
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    bu_check(flash == 8u * 1024 * 1024, "flash", "%lu MB, expected 8 MB (module is an N8R8)",
             (unsigned long)(flash >> 20));
    size_t psram = esp_psram_get_size();
    bu_check(psram == 8u * 1024 * 1024, "PSRAM", "%u MB, expected 8 MB (module is an N8R8)",
             (unsigned)(psram >> 20));
}

static void test_power(void)
{
    int hold = gpio_get_level(BP_GPIO_PWR_HOLD);
    bu_check(hold == 1, "PWR_HOLD (IO17)", "reads %d, expected 1 (holding the 3.3 V regulator on)",
             hold);
    bu_info("If this app keeps running with the side button released, the power latch works.");
    uint16_t pins;
    if (bu_check(otc_tca9555_read(&exp_main, &pins) == OTC_OK, "main expander 0x21",
                 "read for the power button")) {
        bu_check(BIT_OF(pins, BP_MAIN_BTN_POWER) == 1, "power button (P03)",
                 "reads %u, expected 1 = released (0 with nothing pressed: Q2 or SW1 fault)",
                 BIT_OF(pins, BP_MAIN_BTN_POWER));
    }
}

static void test_i2c(void)
{
    static const struct {
        uint8_t addr;
        const char *name;
        bool on_top;
        const char *hint;
    } expected[] = {
        {BP_I2C_LIS3DH, "LIS3DH accelerometer", false, "LGA with hidden joints: first suspect"},
        {BP_I2C_CODEC, "NAU88C22 codec", false, "check the QFN joints and the 3.3 V at FB1"},
        {BP_I2C_EXP_TOP, "top expander", true, ""},
        {BP_I2C_EXP_MAIN, "main expander", false, "A0 must be high (0x20 here means A0 is low)"},
        {BP_I2C_LP5024, "LP5024 LED driver", true, "needs EN high (top expander P05 pull-up)"},
        {BP_I2C_GAUGE, "MAX17048 fuel gauge", false, "powered from the cell: is a battery fitted?"},
        {BP_I2C_LP5024_BROADCAST, "LP5024 broadcast address", true, ""},
        {BP_I2C_OLED, "SH1106 OLED", true, "0x3C instead means the panel's D/C pin is low"},
    };
    int sda = gpio_get_level(BP_GPIO_I2C_SDA);
    int scl = gpio_get_level(BP_GPIO_I2C_SCL);
    bu_check(sda == 1, "SDA idle level (IO8)", "%d, expected 1 (0: shorted low or held by a chip)", sda);
    bu_check(scl == 1, "SCL idle level (IO9)", "%d, expected 1 (0: shorted low)", scl);

    bool present[128] = {false};
    int found = 0;
    for (uint8_t a = 0x08; a < 0x78; a++) {
        present[a] = otc_i2c_probe(&bus, a);
        found += present[a];
    }
    int top_found = 0, top_expected = 0;
    for (size_t i = 0; i < sizeof expected / sizeof expected[0]; i++) {
        bool ok = present[expected[i].addr];
        bu_check(ok, expected[i].name, "0x%02X %s%s%s", expected[i].addr,
                 ok ? "answers" : "does not answer", !ok && expected[i].hint[0] ? ": " : "",
                 ok ? "" : expected[i].hint);
        present[expected[i].addr] = false;
        top_expected += expected[i].on_top;
        top_found += expected[i].on_top && ok;
    }
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (present[a]) {
            bu_check(false, "unexpected device", "0x%02X answers but nothing should be there "
                     "(wrong address strap or a shorted address pin)", a);
        }
    }
    if (found == 0) {
        bu_info("Nothing answers at all: the bus is dead. The pull-ups are on the top board; "
                "check the link cable and for a short between SDA and SCL.");
    } else if (top_found == 0 && top_expected > 0) {
        bu_info("No top-board chip answers: check the 10-way link cable is pin 1 to pin 1 and "
                "fully seated.");
    }
}

static void print_pins(const char *label, uint16_t pins, const char *const names[16])
{
    for (int n = 0; n < 16; n++) {
        if (names[n] != NULL) {
            bu_info("%s P%d%d %-22s = %u", label, n / 8, n % 8, names[n], BIT_OF(pins, n));
        }
    }
}

static void test_expanders(void)
{
    static const char *const main_names[16] = {
        "Enter button", "Function button", "Menu button", "power button",
        "charging (0 = yes)", "charge done (0 = yes)", "USB present (1 = yes)", "accelerometer INT1",
        "gauge alert (0 = alert)", "radio DIO5", "radio TX/RX_EN (unused)", "accelerometer INT2",
    };
    static const char *const top_names[16] = {
        "talk key 1", "talk key 2", "talk key 3", "talk key 4", "OLED reset (0 = reset)",
        "LED driver enable",
    };
    uint16_t pins;
    if (bu_check(otc_tca9555_init(&exp_main, &bus, BP_I2C_EXP_MAIN) == OTC_OK &&
                     otc_tca9555_read(&exp_main, &pins) == OTC_OK,
                 "main expander 0x21", "read inputs")) {
        print_pins("main", pins, main_names);
        bu_check((pins & 0x000F) == 0x000F, "main buttons", "P00-P03 read 0x%X, expected 0xF "
                 "(all released; a 0 is a stuck or bridged button)", pins & 0xF);
        bu_check((pins & 0xF000) == 0xF000, "main unused pins P14-P17", "read 0x%X, expected 0xF "
                 "(pulled up inside the chip; a 0 is a solder bridge to ground)", pins >> 12);
    }
    if (bu_check(otc_tca9555_init(&exp_top, &bus, BP_I2C_EXP_TOP) == OTC_OK &&
                     otc_tca9555_read(&exp_top, &pins) == OTC_OK,
                 "top expander 0x20", "read inputs")) {
        print_pins("top ", pins, top_names);
        bu_check((pins & 0x000F) == 0x000F, "talk keys", "P00-P03 read 0x%X, expected 0xF "
                 "(all released)", pins & 0xF);
        bu_check(BIT_OF(pins, BP_TOP_OLED_RESET) == 1, "OLED reset line (P04)",
                 "reads %u, expected 1 (not in reset)", BIT_OF(pins, BP_TOP_OLED_RESET));
        bu_check(BIT_OF(pins, BP_TOP_LED_EN) == 1, "LED driver enable (P05)",
                 "reads %u, expected 1 (enabled)", BIT_OF(pins, BP_TOP_LED_EN));
        bu_check((pins & 0xFFC0) == 0xFFC0, "top unused pins P06-P17", "read 0x%03X, expected 0x3FF "
                 "(a 0 is a solder bridge to ground)", pins >> 6);
    }
}

/* Wait for each key to be pressed and released. */
static void test_keys(void)
{
    static const struct {
        otc_tca9555_t *exp;
        uint8_t pin;
        const char *name;
    } keys[] = {
        {&exp_top, BP_TOP_KEY1, "talk key 1"},      {&exp_top, BP_TOP_KEY2, "talk key 2"},
        {&exp_top, BP_TOP_KEY3, "talk key 3"},      {&exp_top, BP_TOP_KEY4, "talk key 4"},
        {&exp_main, BP_MAIN_BTN_ENTER, "Enter"},    {&exp_main, BP_MAIN_BTN_FUNC, "Function"},
        {&exp_main, BP_MAIN_BTN_MENU, "Menu"},      {&exp_main, BP_MAIN_BTN_POWER, "power (side)"},
    };
    enum { N = sizeof keys / sizeof keys[0] };
    bool down[N] = {false}, pressed[N] = {false}, released[N] = {false};
    int remaining = N, int_low_on_change = 0, changes = 0;
    bu_info("Press and release each of the 8 buttons, in any order. 30 s from the last press.");
    uint32_t deadline = bu_ms() + 30000;
    while (remaining > 0 && (int32_t)(deadline - bu_ms()) > 0) {
        int int_level = gpio_get_level(BP_GPIO_EXP_INT);
        uint16_t top = 0xFFFF, main_pins = 0xFFFF;
        if (otc_tca9555_read(&exp_top, &top) != OTC_OK ||
            otc_tca9555_read(&exp_main, &main_pins) != OTC_OK) {
            bu_check(false, "expanders", "stopped answering during the test");
            return;
        }
        for (int i = 0; i < N; i++) {
            bool now = BIT_OF(keys[i].exp == &exp_top ? top : main_pins, keys[i].pin) == 0;
            if (now == down[i]) {
                continue;
            }
            down[i] = now;
            changes++;
            int_low_on_change += int_level == 0;
            bu_info("%s %s", keys[i].name, now ? "pressed" : "released");
            if (now) {
                pressed[i] = true;
                deadline = bu_ms() + 30000;
            } else if (pressed[i] && !released[i]) {
                released[i] = true;
                remaining--;
            }
        }
        bu_delay_ms(5);
    }
    for (int i = 0; i < N; i++) {
        bu_check(pressed[i] && released[i], keys[i].name, "%s",
                 released[i] ? "pressed and released" : pressed[i] ? "pressed but never released"
                                                                    : "never seen (expected a press)");
    }
    if (changes > 0) {
        bu_check(int_low_on_change > 0, "interrupt line (IO16)", "was low at %d of %d changes, "
                 "expected low when a key changes (never low: INT not reaching IO16)",
                 int_low_on_change, changes);
    }
    int idle = gpio_get_level(BP_GPIO_EXP_INT);
    bu_check(idle == 1, "interrupt line idle", "%d, expected 1 after the expanders were read", idle);
}

/* Count quarter-steps of one dial until it has been still for 1.5 s (or 15 s have passed).
 * Also returns how far the other dial moved, which should be nothing. */
static int count_dial(int a_gpio, int b_gpio, int other_a, int other_b, int *other_moved, int *glitches)
{
    /* Quadrature decoding: index is (previous state << 2) | new state. */
    static const int8_t step[16] = {0, 1, -1, 0, -1, 0, 0, 1, 1, 0, 0, -1, 0, -1, 1, 0};
    int prev = (gpio_get_level(a_gpio) << 1) | gpio_get_level(b_gpio);
    int other_prev = (gpio_get_level(other_a) << 1) | gpio_get_level(other_b);
    int count = 0;
    *other_moved = 0;
    *glitches = 0;
    uint32_t start = bu_ms(), last_move = 0;
    while (bu_ms() - start < 15000 && (last_move == 0 || bu_ms() - last_move < 1500)) {
        int now = (gpio_get_level(a_gpio) << 1) | gpio_get_level(b_gpio);
        if (now != prev) {
            int d = step[(prev << 2) | now];
            count += d;
            *glitches += d == 0; /* both lines changed at once: bounce or a missed step */
            prev = now;
            last_move = bu_ms();
        }
        int other_now = (gpio_get_level(other_a) << 1) | gpio_get_level(other_b);
        *other_moved += other_now != other_prev;
        other_prev = other_now;
        bu_delay_ms(1);
    }
    return count;
}

static void test_dials(void)
{
    static const struct {
        const char *name;
        int a, b, other_a, other_b;
    } dial[2] = {
        {"left dial", BP_GPIO_ENC_L_A, BP_GPIO_ENC_L_B, BP_GPIO_ENC_R_A, BP_GPIO_ENC_R_B},
        {"right dial", BP_GPIO_ENC_R_A, BP_GPIO_ENC_R_B, BP_GPIO_ENC_L_A, BP_GPIO_ENC_L_B},
    };
    for (int d = 0; d < 2; d++) {
        int counts[2];
        for (int dir = 0; dir < 2; dir++) {
            int other, glitches;
            bu_info("Turn the %s 5 clicks %s, then stop.", dial[d].name,
                    dir == 0 ? "clockwise" : "anticlockwise");
            counts[dir] = count_dial(dial[d].a, dial[d].b, dial[d].other_a, dial[d].other_b, &other,
                                     &glitches);
            bu_check(counts[dir] <= -4 || counts[dir] >= 4, dial[d].name,
                     "%d quarter-steps for 5 clicks (%.1f per click), %d bad transitions; expected "
                     "at least 4 steps (0: A and B not reaching IO%d/IO%d)",
                     counts[dir], fabs(counts[dir] / 5.0), glitches, dial[d].a, dial[d].b);
            bu_check(other == 0, "other dial", "moved %d times while this one was turned, expected 0 "
                     "(lines shorted or swapped between dials)", other);
        }
        bu_check((counts[0] > 0) != (counts[1] > 0) && counts[0] != 0 && counts[1] != 0,
                 dial[d].name, "clockwise %+d, anticlockwise %+d, expected opposite signs "
                 "(same sign: one of A or B is stuck)", counts[0], counts[1]);
        if (counts[0] < 0) {
            bu_info("%s counts down when turned clockwise: A and B are the other way round. "
                    "Not a fault; the firmware setting will reverse it.", dial[d].name);
        }
    }
}

static void test_leds(void)
{
    static const char *const names[BP_LED_COUNT] = {"talk key 1", "talk key 2", "status left",
                                                    "talk key 3", "talk key 4", "status right"};
    static const char *const colours[3] = {"red", "green", "blue"};
    otc_lp5024_t leds;
    int err = otc_lp5024_init(&leds, &bus, BP_I2C_LP5024);
    if (!bu_check(err == OTC_OK, "LP5024 0x28", "%s",
                  err == OTC_OK ? "reset, enabled, registers read back as expected"
                  : err == OTC_ERR_ID ? "answers but its registers read back wrong (data line fault?)"
                                      : "does not answer (EN low, or not soldered)")) {
        return;
    }
    bu_info("Each light in turn: red, green, blue. Watch for a wrong colour or a dark light.");
    for (uint8_t led = 0; led < BP_LED_COUNT; led++) {
        for (int c = 0; c < 3; c++) {
            bu_info("%s: %s", names[led], colours[c]);
            otc_lp5024_set_rgb(&leds, led, c == 0 ? 255 : 0, c == 1 ? 255 : 0, c == 2 ? 255 : 0);
            bu_delay_ms(450);
        }
        otc_lp5024_set_rgb(&leds, led, 0, 0, 0);
    }
    bu_info("All six white for 1.5 s (they should look the same brightness).");
    for (uint8_t led = 0; led < BP_LED_COUNT; led++) {
        otc_lp5024_set_rgb(&leds, led, 255, 255, 255);
    }
    bu_delay_ms(1500);
    int off = OTC_OK;
    for (uint8_t led = 0; led < BP_LED_COUNT; led++) {
        off |= otc_lp5024_set_rgb(&leds, led, 0, 0, 0);
    }
    bu_check(off == OTC_OK, "LP5024", "all lights switched off again");
}

static void test_oled(void)
{
    /* Reset pulse through the top expander. */
    bool reset_ok = otc_tca9555_set_output(&exp_top, BP_TOP_OLED_RESET, 0) == OTC_OK;
    bu_delay_ms(10);
    reset_ok = reset_ok && otc_tca9555_set_output(&exp_top, BP_TOP_OLED_RESET, 1) == OTC_OK;
    bu_delay_ms(10);
    bu_check(reset_ok, "OLED reset (top P04)", "pulsed low for 10 ms");

    otc_sh1106_t oled;
    const otc_sh1106_config_t cfg = {.addr = BP_I2C_OLED, .col_offset = 0, .flip = false}; /* SSD130x panel: 128 columns */
    if (!bu_check(otc_sh1106_init(&oled, &bus, &cfg) == OTC_OK, "SH1106 0x3D",
                  "configured and switched on")) {
        return;
    }
    static otc_fb_t fb;
    otc_fb_clear(&fb);
    otc_fb_fill(&fb, 0, 0, OTC_FB_WIDTH, OTC_FB_HEIGHT, true);
    bu_check(otc_sh1106_show(&oled, &fb) == OTC_OK, "OLED", "every pixel on for 1.5 s (look for dead rows)");
    bu_delay_ms(1500);
    otc_fb_clear(&fb);
    otc_fb_rect(&fb, 0, 0, OTC_FB_WIDTH, OTC_FB_HEIGHT, true);
    otc_fb_text(&fb, 4, 4, "TOP LEFT", 1, true);
    otc_fb_text(&fb, 16, 20, "OTC", 2, true);
    otc_fb_text(&fb, 60, 24, "beltpack", 1, true);
    for (int i = 0; i < 16; i++) {
        otc_fb_fill(&fb, 4 + i * 7, 44, 4, 4, (i & 1) != 0);
        otc_fb_fill(&fb, 4 + i * 7, 48, 4, 4, (i & 1) == 0);
    }
    otc_fb_text(&fb, 64, 54, "BOTTOM RGT", 1, true);
    bu_check(otc_sh1106_show(&oled, &fb) == OTC_OK, "OLED", "test picture sent");
    bu_info("Expect a one-pixel border on all four edges and 'TOP LEFT' at the top left.");
    bu_info("A missing edge or a stripe of noise at one side: the column offset is wrong.");
    bu_info("Upside down or mirrored: note it; the flip setting corrects it.");
}

static void test_gauge(void)
{
    otc_max17048_t gauge;
    int err = otc_max17048_init(&gauge, &bus);
    if (!bu_check(err == OTC_OK, "MAX17048 0x36", "%s",
                  err == OTC_OK ? "answers with a MAX17048 version"
                  : err == OTC_ERR_ID ? "answers, but the version is not a MAX17048's"
                                      : "does not answer (it is powered from the cell: battery fitted?)")) {
        return;
    }
    bu_info("version 0x%04X", gauge.version);
    otc_max17048_reading_t r;
    if (!bu_check(otc_max17048_read(&gauge, &r) == OTC_OK, "MAX17048", "read voltage and charge")) {
        return;
    }
    bu_check(r.cell_mv >= 3000 && r.cell_mv <= 4350, "cell voltage",
             "%u mV, expected 3000 to 4350 mV (compare with a meter on J11)", r.cell_mv);
    bu_check(r.soc_tenths <= 1100, "state of charge", "%u.%u %%, expected 0 to 100 %% "
             "(it takes a few minutes to settle after a battery is first connected)",
             r.soc_tenths / 10, r.soc_tenths % 10);
    bu_info("rate %+d.%d %% per hour (positive = charging)", r.rate_tenths_per_h / 10,
            abs(r.rate_tenths_per_h) % 10);
    uint16_t pins;
    if (otc_tca9555_read(&exp_main, &pins) == OTC_OK) {
        bu_check(BIT_OF(pins, BP_MAIN_GAUGE_ALERT) == (r.alert ? 0u : 1u), "gauge alert pin (P10)",
                 "reads %u while the gauge's alert flag is %d, expected %u", BIT_OF(pins, BP_MAIN_GAUGE_ALERT),
                 r.alert, r.alert ? 0u : 1u);
    }
}

static void test_charger(void)
{
    uint16_t pins;
    if (!bu_check(otc_tca9555_read(&exp_main, &pins) == OTC_OK, "main expander 0x21", "read")) {
        return;
    }
    bool charging = BIT_OF(pins, BP_MAIN_CHARGING) == 0;
    bool done = BIT_OF(pins, BP_MAIN_CHARGE_DONE) == 0;
    bool usb = BIT_OF(pins, BP_MAIN_USB_PRESENT) == 1;
    /* This console is on the USB port, so USB power must be there. */
    bu_check(usb, "USB present (P06)", "reads %d, expected 1 with the USB cable in "
             "(0: R10/R11 divider fault)", usb);
    bu_check(!(charging && done), "charger status", "charging = %d, done = %d; both at once is "
             "impossible (short between P04 and P05?)", charging, done);
    bu_info("charger says: %s", charging ? "charging" : done ? "charge complete"
            : "idle (no battery, battery fault, or temperature check failing: "
              "cells without a thermistor need R5 fitted)");
    bu_info("To check 'USB present' reads 0 unplugged, run on battery and watch the OLED "
            "(not possible over this USB console).");
}

static void test_accel(void)
{
    otc_lis3dh_t acc;
    int err = otc_lis3dh_init(&acc, &bus, BP_I2C_LIS3DH);
    if (!bu_check(err == OTC_OK, "LIS3DH 0x18", "ID register reads 0x%02X, expected 0x33%s",
                  acc.who_am_i, err == OTC_ERR_BUS ? " (no answer)" : "")) {
        return;
    }
    bu_delay_ms(50);
    int32_t sum[3] = {0, 0, 0};
    for (int i = 0; i < 10; i++) {
        int16_t mg[3];
        if (!bu_check(otc_lis3dh_read_mg(&acc, mg) == OTC_OK, "LIS3DH", "read sample %d", i)) {
            return;
        }
        for (int k = 0; k < 3; k++) {
            sum[k] += mg[k];
        }
        bu_delay_ms(10);
    }
    int x = (int)(sum[0] / 10), y = (int)(sum[1] / 10), z = (int)(sum[2] / 10);
    int total = (int)sqrt((double)x * x + (double)y * y + (double)z * z);
    bu_check(total > 850 && total < 1150, "gravity", "X %+d, Y %+d, Z %+d mg, total %d mg; expected "
             "about 1000 mg with the board still (0 or stuck values: bad LGA joints)", x, y, z, total);
}

static void test_motor(void)
{
    bu_info("Three buzzes of the vibration motor.");
    for (int i = 0; i < 3; i++) {
        gpio_set_level(BP_GPIO_VIBRATION, 1);
        bu_delay_ms(250);
        gpio_set_level(BP_GPIO_VIBRATION, 0);
        bu_delay_ms(250);
    }
    bu_info("No buzz: check Q4, D11 and the motor's leads (IO18 drives Q4's gate).");
}

static void test_lamp(void)
{
    bu_info("Flashlight on for 1.5 s.");
    gpio_set_level(BP_GPIO_FLASHLIGHT, 1);
    bu_delay_ms(1500);
    gpio_set_level(BP_GPIO_FLASHLIGHT, 0);
    bu_info("Dark: check D10's polarity, R34 and Q3 (IO42 drives Q3's gate).");
}

static void test_off(void)
{
    bu_info("Releasing PWR_HOLD in 2 s. The pack should switch off, even with USB connected.");
    bu_info("Keep your finger off the side button. Press it to switch back on.");
    bu_delay_ms(2000);
    gpio_hold_dis(BP_GPIO_PWR_HOLD);
    gpio_set_level(BP_GPIO_PWR_HOLD, 0);
    bu_delay_ms(1500);
    /* Still running: the regulator did not switch off. */
    bu_check(false, "power off", "still running 1.5 s after PWR_HOLD went low; expected the 3.3 V "
             "rail to drop (side button held, or D2/D3/R7 fault)");
    power_hold_on();
}

static const bu_test_t TESTS[] = {
    {"chip", "ESP32-S3 module: flash, PSRAM, reset reason", test_chip, false, false},
    {"power", "Power latch (PWR_HOLD) and side button", test_power, false, false},
    {"i2c", "I2C scan: every chip at its address, nothing extra", test_i2c, false, false},
    {"expanders", "Both IO expanders: idle levels of every pin", test_expanders, false, false},
    {"gauge", "Battery gauge: voltage and charge", test_gauge, false, false},
    {"charger", "Charger status pins and USB present", test_charger, false, false},
    {"accel", "Accelerometer: ID and gravity", test_accel, false, false},
    {"codec", "Codec: ID, start-up, register read-back, I2S clocks", test_codec, false, false},
    {"radio", "Radio: start-up, ID, patch, errors, supply, interrupt line, SPI speeds", bu_test_radio, false, false},
    {"keys", "Talk keys, Enter, Function, Menu, power: press each", test_keys, true, false},
    {"dials", "Both dials, both directions", test_dials, true, false},
    {"leds", "Six RGB lights: red, green, blue each", test_leds, true, false},
    {"oled", "OLED test picture", test_oled, true, false},
    {"motor", "Vibration motor", test_motor, true, false},
    {"lamp", "Flashlight", test_lamp, true, false},
    {"tone", "1 kHz tone in the XLR earpiece, then the 3.5 mm earpieces", test_tone, true, false},
    {"xlr", "XLR headset: mic to earpiece loop with levels", test_loop_xlr, true, false},
    {"jack", "3.5 mm headset: mic to earpiece loop with levels", test_loop_jack, true, false},
    {"sense", "3.5 mm jack sense voltage: unplugged, then plugged", test_jack, true, false},
    {"carrier", "Radio carrier for range checks: carrier [seconds] [dBm] [kHz]", bu_test_carrier, true, true},
    {"pong", "Answer pings from the other board: pong [seconds]", bu_test_pong, true, true},
    {"ping", "Ping the other board (running pong): ping [dBm] [count]", bu_test_ping, true, true},
    {"ant", "Antenna A against B, by pinging on each: ant [dBm]", bu_test_antenna, true, true},
    {"off", "Soft power off (ends the session)", test_off, true, true},
};

void app_main(void)
{
    power_hold_on(); /* first thing: the user may already be letting go of the button */
    board_gpio_init();

    const otc_esp_i2c_config_t i2c = {
        .sda_gpio = BP_GPIO_I2C_SDA,
        .scl_gpio = BP_GPIO_I2C_SCL,
        .hz = 100000,
        .internal_pullups = true,
    };
    ESP_ERROR_CHECK(otc_esp_i2c_init(&bus, &i2c));
    audio_set_bus(&bus);

    const otc_lr20xx_hal_config_t radio_pins = {
        .host = SPI2_HOST,
        .gpio_sck = BP_GPIO_LR_SCK,
        .gpio_mosi = BP_GPIO_LR_MOSI,
        .gpio_miso = BP_GPIO_LR_MISO,
        .gpio_nss = BP_GPIO_LR_NSS,
        .gpio_busy = BP_GPIO_LR_BUSY,
        .gpio_nreset = BP_GPIO_LR_NRESET,
        .spi_hz = 4000000,
        .init_bus = true,
    };
    bool radio_ok = otc_lr20xx_hal_init(&radio_hal, &radio_pins) == ESP_OK;
    const bu_radio_board_t radio_board = {
        .hal = radio_ok ? &radio_hal : NULL,
        .gpio_irq = BP_GPIO_LR_DIO6,
        .irq_name = "IO21",
        .set_antenna = set_antenna,
    };
    bu_radio_setup(&radio_board);
    /* Attach to the expanders if they are there; the tests report it if they are not. */
    otc_tca9555_init(&exp_main, &bus, BP_I2C_EXP_MAIN);
    otc_tca9555_init(&exp_top, &bus, BP_I2C_EXP_TOP);

    bu_run_console("OpenTheatreComms beltpack bring-up (main PCB 0.1 + top PCB 0.1)", TESTS,
                   sizeof TESTS / sizeof TESTS[0]);
}

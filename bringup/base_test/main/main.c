/*
 * Base station bring-up test app (Waveshare ESP32-P4-NANO on the carrier PCB rev 0.1).
 * See docs/BRINGUP.md for how to flash it and what each test should show.
 */
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "esp_chip_info.h"
#include "esp_eth.h"
#include "esp_event.h"
#include "esp_flash.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "otc/board_base.h"
#include "otc/bringup.h"
#include "otc/bringup_radio.h"
#include "otc/drv/sh1106.h"
#include "otc/drv/tca9555.h"
#include "otc/esp_i2c.h"
#include "usb/usb_host.h"

static otc_i2c_t bus;
static otc_tca9555_t expander;
static otc_lr20xx_hal_t radio_hal;

#define BIT_OF(pins, n) (((pins) >> (n)) & 1u)

static void set_antenna(int index)
{
    otc_tca9555_set_output(&expander, BS_EXP_ANT_SWITCH, index == 0 ? 1 : 0); /* high = antenna A */
}

/* --- chip --- */

static void test_chip(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint8_t mac[6] = {0};
    esp_efuse_mac_get_default(mac);
    bu_info("ESP-IDF %s, ESP32-P4 revision v%d.%d, %d cores", esp_get_idf_version(), chip.revision / 100,
            chip.revision % 100, chip.cores);
    bu_info("base ID (MAC) %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    bu_check(flash == 16u * 1024 * 1024, "flash", "%lu MB, expected 16 MB", (unsigned long)(flash >> 20));
    size_t psram = esp_psram_get_size();
    bu_check(psram == 32u * 1024 * 1024, "PSRAM", "%u MB, expected 32 MB", (unsigned)(psram >> 20));
}

/* --- I2C and the front panel --- */

static void test_i2c(void)
{
    static const struct {
        uint8_t addr;
        const char *name;
        const char *hint;
    } expected[] = {
        {BS_I2C_ES8311, "ES8311 codec on the NANO", "is the NANO seated in both sockets?"},
        {BS_I2C_EXP, "carrier expander", "TCA9555 joints, or the carrier's 3.3 V regulator U3"},
        {BS_I2C_OLED, "OLED module", "module's pin order must be GND, VCC, SCL, SDA"},
    };
    int sda = gpio_get_level(BS_GPIO_I2C_SDA), scl = gpio_get_level(BS_GPIO_I2C_SCL);
    bu_check(sda == 1, "SDA idle level (GPIO7)", "%d, expected 1", sda);
    bu_check(scl == 1, "SCL idle level (GPIO8)", "%d, expected 1", scl);
    bool present[128] = {false};
    for (uint8_t a = 0x08; a < 0x78; a++) {
        present[a] = otc_i2c_probe(&bus, a);
    }
    for (size_t i = 0; i < sizeof expected / sizeof expected[0]; i++) {
        bool ok = present[expected[i].addr];
        bu_check(ok, expected[i].name, "0x%02X %s%s%s", expected[i].addr, ok ? "answers" : "does not answer",
                 ok ? "" : ": ", ok ? "" : expected[i].hint);
        present[expected[i].addr] = false;
    }
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (present[a]) {
            bu_check(false, "unexpected device", "0x%02X answers but nothing should be there", a);
        }
    }
}

static void test_expander(void)
{
    static const char *const names[16] = {
        "talk key 1", "talk key 2", "talk key 3", "talk key 4", "Menu", "Back", "dial push",
        "antenna switch (1 = A)", "radio 1 DIO5", "radio 1 TX/RX_EN (unused)",
        "radio 2 NRESET (unfitted)", "radio 2 DIO5 (unfitted)", "radio 2 TX/RX_EN (unfitted)",
        "radio 3 NRESET (unfitted)", "radio 3 DIO5 (unfitted)", "radio 3 TX/RX_EN (unfitted)"};
    uint16_t pins;
    if (!bu_check(otc_tca9555_init(&expander, &bus, BS_I2C_EXP) == OTC_OK &&
                      otc_tca9555_read(&expander, &pins) == OTC_OK, "expander 0x21", "read inputs")) {
        return;
    }
    for (int n = 0; n < 16; n++) {
        bu_info("P%d%d %-28s = %u", n / 8, n % 8, names[n], BIT_OF(pins, n));
    }
    bu_check((pins & 0x007F) == 0x007F, "keys and dial push", "P00-P06 read 0x%02X, expected 0x7F "
             "(all released; a 0 is a stuck or bridged switch)", pins & 0x7F);
    bu_check((pins & 0xFC00) == 0xFC00, "unfitted radio pins P12-P17", "read 0x%02X, expected 0x3F "
             "(pulled up inside the chip; a 0 is a solder bridge to ground)", pins >> 10);
}

static void test_keys(void)
{
    static const struct {
        uint8_t pin;
        const char *name;
    } keys[] = {{BS_EXP_KEY1, "talk key 1"}, {BS_EXP_KEY2, "talk key 2"}, {BS_EXP_KEY3, "talk key 3"},
                {BS_EXP_KEY4, "talk key 4"}, {BS_EXP_MENU, "Menu"},       {BS_EXP_BACK, "Back"},
                {BS_EXP_DIAL_PUSH, "dial push"}};
    enum { N = sizeof keys / sizeof keys[0] };
    bool down[N] = {false}, pressed[N] = {false}, released[N] = {false};
    int remaining = N, int_low = 0, changes = 0;
    bu_info("Press and release each of the 7 buttons (including the dial), in any order.");
    uint32_t deadline = bu_ms() + 30000;
    while (remaining > 0 && (int32_t)(deadline - bu_ms()) > 0) {
        int int_level = gpio_get_level(BS_GPIO_EXP_INT);
        uint16_t pins;
        if (otc_tca9555_read(&expander, &pins) != OTC_OK) {
            bu_check(false, "expander", "stopped answering during the test");
            return;
        }
        for (int i = 0; i < N; i++) {
            bool now = BIT_OF(pins, keys[i].pin) == 0;
            if (now == down[i]) {
                continue;
            }
            down[i] = now;
            changes++;
            int_low += int_level == 0;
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
        bu_check(int_low > 0, "interrupt line (GPIO26)", "was low at %d of %d changes, expected low "
                 "when a key changes", int_low, changes);
    }
}

static void test_dial(void)
{
    static const int8_t step[16] = {0, 1, -1, 0, -1, 0, 0, 1, 1, 0, 0, -1, 0, -1, 1, 0};
    int counts[2];
    for (int dir = 0; dir < 2; dir++) {
        bu_info("Turn the dial 5 clicks %s, then stop.", dir == 0 ? "clockwise" : "anticlockwise");
        int prev = (gpio_get_level(BS_GPIO_ENC_A) << 1) | gpio_get_level(BS_GPIO_ENC_B);
        int count = 0, glitches = 0;
        uint32_t start = bu_ms(), last_move = 0;
        while (bu_ms() - start < 15000 && (last_move == 0 || bu_ms() - last_move < 1500)) {
            int now = (gpio_get_level(BS_GPIO_ENC_A) << 1) | gpio_get_level(BS_GPIO_ENC_B);
            if (now != prev) {
                int d = step[(prev << 2) | now];
                count += d;
                glitches += d == 0;
                prev = now;
                last_move = bu_ms();
            }
            bu_delay_ms(1);
        }
        counts[dir] = count;
        bu_check(count <= -4 || count >= 4, "dial", "%d quarter-steps for 5 clicks, %d bad transitions; "
                 "expected at least 4 steps (0: A and B not reaching GPIO24/GPIO25)", count, glitches);
    }
    bu_check((counts[0] > 0) != (counts[1] > 0) && counts[0] != 0 && counts[1] != 0, "dial",
             "clockwise %+d, anticlockwise %+d, expected opposite signs (same sign: A or B stuck)",
             counts[0], counts[1]);
}

/* --- lights: 12 WS2812 on one line --- */

static rmt_channel_handle_t led_chan;
static rmt_encoder_handle_t led_encoder;

static bool leds_show(const uint8_t rgb[BS_LED_COUNT][3])
{
    if (led_chan == NULL) {
        const rmt_tx_channel_config_t chan = {
            .gpio_num = BS_GPIO_LEDS,
            .clk_src = RMT_CLK_SRC_DEFAULT,
            .resolution_hz = 10000000, /* 100 ns per tick */
            .mem_block_symbols = 64,
            .trans_queue_depth = 1,
        };
        /* WS2812B timing: a 0 is 0.3 us high then 0.9 us low, a 1 is 0.7 us high then 0.6 us low. */
        const rmt_bytes_encoder_config_t enc = {
            .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
            .bit1 = {.level0 = 1, .duration0 = 7, .level1 = 0, .duration1 = 6},
            .flags.msb_first = 1,
        };
        if (rmt_new_tx_channel(&chan, &led_chan) != ESP_OK ||
            rmt_new_bytes_encoder(&enc, &led_encoder) != ESP_OK || rmt_enable(led_chan) != ESP_OK) {
            return false;
        }
    }
    static uint8_t grb[BS_LED_COUNT * 3];
    for (int i = 0; i < BS_LED_COUNT; i++) {
        grb[3 * i] = rgb[i][1]; /* the chain takes green first */
        grb[3 * i + 1] = rgb[i][0];
        grb[3 * i + 2] = rgb[i][2];
    }
    const rmt_transmit_config_t tx = {.loop_count = 0};
    bool ok = rmt_transmit(led_chan, led_encoder, grb, sizeof grb, &tx) == ESP_OK &&
              rmt_tx_wait_all_done(led_chan, 100) == ESP_OK;
    bu_delay_ms(1); /* the line must rest low before the next frame */
    return ok;
}

static void test_leds(void)
{
    static const char *const colours[3] = {"red", "green", "blue"};
    uint8_t rgb[BS_LED_COUNT][3];
    memset(rgb, 0, sizeof rgb);
    if (!bu_check(leds_show(rgb), "LED data line (GPIO32)", "started, all lights off")) {
        return;
    }
    bu_info("Each light in turn: red, green, blue. Lights 1 to 4 are the talk keys, 5 to 12 the packs.");
    for (int led = 0; led < BS_LED_COUNT; led++) {
        for (int c = 0; c < 3; c++) {
            memset(rgb, 0, sizeof rgb);
            rgb[led][c] = 60;
            leds_show(rgb);
            bu_info("%s %d: %s", led < BS_LED_PACK1 ? "talk key" : "pack",
                    led < BS_LED_PACK1 ? led + 1 : led - BS_LED_PACK1 + 1, colours[c]);
            bu_delay_ms(350);
        }
    }
    bu_info("All twelve white for 1.5 s.");
    memset(rgb, 30, sizeof rgb);
    leds_show(rgb);
    bu_delay_ms(1500);
    memset(rgb, 0, sizeof rgb);
    bu_check(leds_show(rgb), "lights", "all off again");
    bu_info("None light: the level shifter U7 or R14. Lights stop part-way along the row: the first "
            "dark one, or the one before it, has a bad joint (data passes through each in turn).");
}

/* --- OLED --- */

static void test_oled(void)
{
    otc_sh1106_t oled;
    const otc_sh1106_config_t cfg = {.addr = BS_I2C_OLED, .col_offset = 2, .flip = false};
    if (!bu_check(otc_sh1106_init(&oled, &bus, &cfg) == OTC_OK, "SH1106 0x3C", "configured and switched on")) {
        return;
    }
    static otc_fb_t fb;
    otc_fb_clear(&fb);
    otc_fb_fill(&fb, 0, 0, OTC_FB_WIDTH, OTC_FB_HEIGHT, true);
    bu_check(otc_sh1106_show(&oled, &fb) == OTC_OK, "OLED", "every pixel on for 1.5 s");
    bu_delay_ms(1500);
    otc_fb_clear(&fb);
    otc_fb_rect(&fb, 0, 0, OTC_FB_WIDTH, OTC_FB_HEIGHT, true);
    otc_fb_text(&fb, 4, 4, "TOP LEFT", 1, true);
    otc_fb_text(&fb, 16, 20, "OTC", 2, true);
    otc_fb_text(&fb, 60, 24, "base", 1, true);
    otc_fb_text(&fb, 64, 54, "BOTTOM RGT", 1, true);
    bu_check(otc_sh1106_show(&oled, &fb) == OTC_OK, "OLED", "test picture sent");
    bu_info("Expect a one-pixel border on all four edges and 'TOP LEFT' at the top left.");
}

/* --- Ethernet --- */

static volatile bool eth_link, eth_got_ip;
static esp_netif_t *eth_netif;
static esp_eth_handle_t eth_handle;

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)data;
    if (base == ETH_EVENT) {
        eth_link = id == ETHERNET_EVENT_CONNECTED ? true : id == ETHERNET_EVENT_DISCONNECTED ? false : eth_link;
    } else if (base == IP_EVENT && id == IP_EVENT_ETH_GOT_IP) {
        eth_got_ip = true;
    }
}

static void test_ethernet(void)
{
    if (eth_handle == NULL) {
        eth_mac_config_t mac_cfg = ETH_MAC_DEFAULT_CONFIG();
        eth_esp32_emac_config_t emac_cfg = ETH_ESP32_EMAC_DEFAULT_CONFIG(); /* the NANO uses the default pins */
        eth_phy_config_t phy_cfg = ETH_PHY_DEFAULT_CONFIG();
        phy_cfg.phy_addr = ESP_ETH_PHY_ADDR_AUTO;
        phy_cfg.reset_gpio_num = BS_GPIO_ETH_PHY_RESET;
        esp_eth_mac_t *mac = esp_eth_mac_new_esp32(&emac_cfg, &mac_cfg);
        esp_eth_phy_t *phy = esp_eth_phy_new_generic(&phy_cfg);
        esp_eth_config_t eth_cfg = ETH_DEFAULT_CONFIG(mac, phy);
        if (!bu_check(mac != NULL && phy != NULL && esp_eth_driver_install(&eth_cfg, &eth_handle) == ESP_OK,
                      "Ethernet PHY (IP101 on the NANO)", "found and started")) {
            eth_handle = NULL;
            return;
        }
        esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
        eth_netif = esp_netif_new(&netif_cfg);
        bool ok = eth_netif != NULL &&
                  esp_netif_attach(eth_netif, esp_eth_new_netif_glue(eth_handle)) == ESP_OK &&
                  esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL) == ESP_OK &&
                  esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_eth_event, NULL) == ESP_OK &&
                  esp_eth_start(eth_handle) == ESP_OK;
        if (!bu_check(ok, "Ethernet", "network interface started")) {
            return;
        }
    }
    bu_info("Waiting up to 10 s for a link. Plug the base into a switch or router.");
    for (int i = 0; i < 100 && !eth_link; i++) {
        bu_delay_ms(100);
    }
    if (!bu_check(eth_link, "Ethernet link", "%s", eth_link ? "up" : "down (no cable, or the RJ45/PHY)")) {
        return;
    }
    eth_speed_t speed = ETH_SPEED_10M;
    eth_duplex_t duplex = ETH_DUPLEX_HALF;
    esp_eth_ioctl(eth_handle, ETH_CMD_G_SPEED, &speed);
    esp_eth_ioctl(eth_handle, ETH_CMD_G_DUPLEX_MODE, &duplex);
    bu_check(speed == ETH_SPEED_100M && duplex == ETH_DUPLEX_FULL, "Ethernet speed", "%s %s duplex, "
             "expected 100 Mb/s full", speed == ETH_SPEED_100M ? "100 Mb/s" : "10 Mb/s",
             duplex == ETH_DUPLEX_FULL ? "full" : "half");
    bu_info("Waiting up to 15 s for an address from DHCP.");
    for (int i = 0; i < 150 && !eth_got_ip; i++) {
        bu_delay_ms(100);
    }
    esp_netif_ip_info_t ip = {0};
    esp_netif_get_ip_info(eth_netif, &ip);
    if (eth_got_ip) {
        bu_check(true, "DHCP", "address " IPSTR ", gateway " IPSTR, IP2STR(&ip.ip), IP2STR(&ip.gw));
    } else {
        bu_check(false, "DHCP", "no address (the link is up: is there a DHCP server on this network?)");
    }
}

/* --- USB host --- */

static volatile uint8_t usb_new_addr;

static void on_usb_client_event(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        usb_new_addr = msg->new_dev.address;
    }
}

static void test_usb(void)
{
    static usb_host_client_handle_t client;
    if (client == NULL) {
        const usb_host_config_t host = {.intr_flags = ESP_INTR_FLAG_LEVEL1};
        const usb_host_client_config_t cfg = {
            .is_synchronous = false,
            .max_num_event_msg = 5,
            .async = {.client_event_callback = on_usb_client_event},
        };
        if (!bu_check(usb_host_install(&host) == ESP_OK && usb_host_client_register(&cfg, &client) == ESP_OK,
                      "USB host (the USB-A port)", "started")) {
            client = NULL;
            return;
        }
    }
    bu_info("Plug a beltpack into the NANO's USB-A port (A-to-C cable) and switch it on. 30 s.");
    bu_info("The USB-C port cannot do this: it only reaches the serial chip you are typing through.");
    usb_new_addr = 0;
    uint32_t start = bu_ms();
    while (usb_new_addr == 0 && bu_ms() - start < 30000) {
        uint32_t flags;
        usb_host_lib_handle_events(pdMS_TO_TICKS(50), &flags);
        usb_host_client_handle_events(client, pdMS_TO_TICKS(50));
    }
    if (!bu_check(usb_new_addr != 0, "USB device", "%s", usb_new_addr ? "enumerated"
                  : "nothing enumerated (pack off? charge-only cable? no 5 V on the USB-A port?)")) {
        return;
    }
    usb_device_handle_t dev;
    const usb_device_desc_t *desc;
    if (bu_check(usb_host_device_open(client, usb_new_addr, &dev) == ESP_OK &&
                     usb_host_get_device_descriptor(dev, &desc) == ESP_OK, "USB device", "descriptor read")) {
        usb_device_info_t info;
        usb_host_device_info(dev, &info);
        bu_check(desc->idVendor == 0x303A && desc->idProduct == 0x1001, "USB device",
                 "ID %04X:%04X, expected 303A:1001 (an ESP32-S3's built-in USB serial port)", desc->idVendor,
                 desc->idProduct);
        bu_info("speed: %s", info.speed == USB_SPEED_FULL ? "full (12 Mb/s), as expected for a beltpack"
                : info.speed == USB_SPEED_HIGH ? "high (480 Mb/s)" : "low");
        usb_host_device_close(client, dev);
    }
}

static const bu_test_t TESTS[] = {
    {"chip", "ESP32-P4: revision, flash, PSRAM", test_chip, false, false},
    {"i2c", "I2C scan: NANO codec, expander, OLED, nothing extra", test_i2c, false, false},
    {"expander", "IO expander: idle levels of every pin", test_expander, false, false},
    {"radio", "Radio 1: start-up, ID, patch, errors, supply, interrupt line, SPI speeds", bu_test_radio, false, false},
    {"keys", "Talk keys, Menu, Back, dial push: press each", test_keys, true, false},
    {"dial", "Menu dial, both directions", test_dial, true, false},
    {"leds", "Twelve RGB lights: red, green, blue each", test_leds, true, false},
    {"oled", "OLED test picture", test_oled, true, false},
    {"eth", "Ethernet link and DHCP (needs a cable to a network)", test_ethernet, true, false},
    {"usb", "USB host: a beltpack on the USB-A port", test_usb, true, false},
    {"carrier", "Radio carrier for range checks: carrier [seconds] [dBm] [kHz]", bu_test_carrier, true, true},
    {"pong", "Answer pings from a beltpack: pong [seconds]", bu_test_pong, true, true},
    {"ping", "Ping a beltpack (running pong): ping [dBm] [count]", bu_test_ping, true, true},
    {"ant", "Antenna A against B, by pinging on each: ant [dBm]", bu_test_antenna, true, true},
};

void app_main(void)
{
    /* The dial's pins are the P4's default USB-JTAG pins: configuring them as inputs hands
     * them to GPIO. They and the interrupt line have pull-ups on the carrier. */
    const gpio_config_t inputs = {
        .pin_bit_mask = BIT64(BS_GPIO_ENC_A) | BIT64(BS_GPIO_ENC_B) | BIT64(BS_GPIO_EXP_INT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&inputs);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    const otc_esp_i2c_config_t i2c = {
        .sda_gpio = BS_GPIO_I2C_SDA,
        .scl_gpio = BS_GPIO_I2C_SCL,
        .hz = 100000,
        .internal_pullups = true,
    };
    ESP_ERROR_CHECK(otc_esp_i2c_init(&bus, &i2c));
    otc_tca9555_init(&expander, &bus, BS_I2C_EXP);

    const otc_lr20xx_hal_config_t radio_pins = {
        .host = SPI2_HOST,
        .gpio_sck = BS_GPIO_LR_SCK,
        .gpio_mosi = BS_GPIO_LR_MOSI,
        .gpio_miso = BS_GPIO_LR_MISO,
        .gpio_nss = BS_GPIO_LR_NSS,
        .gpio_busy = BS_GPIO_LR_BUSY,
        .gpio_nreset = BS_GPIO_LR_NRESET,
        .spi_hz = 4000000,
        .init_bus = true,
    };
    bool radio_ok = otc_lr20xx_hal_init(&radio_hal, &radio_pins) == ESP_OK;
    const bu_radio_board_t radio_board = {
        .hal = radio_ok ? &radio_hal : NULL,
        .gpio_irq = BS_GPIO_LR_DIO6,
        .irq_name = "GPIO4",
        .set_antenna = set_antenna,
    };
    bu_radio_setup(&radio_board);

    bu_run_console("OpenTheatreComms base station bring-up (carrier PCB 0.1 + ESP32-P4-NANO)", TESTS,
                   sizeof TESTS / sizeof TESTS[0]);
}

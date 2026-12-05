#include "device.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_console.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "otc/board_beltpack.h"

#define TAG "device"

/* Until a pack is paired it uses this development network. Not a secret. */
#define DEV_NET_ID 0x0001
static const uint8_t DEV_KEY[OTC_KEY_BYTES] = {'O', 'T', 'C', ' ', 'd', 'e', 'v', ' ',
                                               'n', 'e', 't', 'w', 'o', 'r', 'k', '1'};

/* Survives a software restart, not a power cycle: asks the next start for setup mode without
 * writing flash. Random at power-up, so the value must match exactly. */
#define SETUP_MAGIC 0x5e7a9b1cu
static RTC_NOINIT_ATTR uint32_t boot_request;

static nvs_handle_t nvs;
static bool nvs_ok;
static bool paired;
static uint16_t net_id = DEV_NET_ID;
static uint8_t net_key[OTC_KEY_BYTES];
static char name[DEVICE_NAME_MAX + 1];
static uint8_t key_profile[OTC_KEY_PROFILE_BYTES];
static bool setup_requested;

void device_init(void)
{
    setup_requested = boot_request == SETUP_MAGIC && esp_reset_reason() == ESP_RST_SW;
    boot_request = 0; /* a crash in setup mode comes back to the show */
    memcpy(net_key, DEV_KEY, sizeof net_key);
    otc_key_profile_t keys[OTC_NUM_KEYS];
    otc_key_profile_default(keys);
    otc_key_profile_encode(key_profile, sizeof key_profile, keys);
    nvs_ok = nvs_open("device", NVS_READWRITE, &nvs) == ESP_OK;
    if (!nvs_ok) {
        ESP_LOGE(TAG, "no NVS: development network, no name");
        return;
    }
    uint16_t id;
    size_t len = sizeof net_key;
    uint8_t key[OTC_KEY_BYTES];
    if (nvs_get_u16(nvs, "net_id", &id) == ESP_OK && nvs_get_blob(nvs, "net_key", key, &len) == ESP_OK &&
        len == sizeof key) {
        paired = true;
        net_id = id;
        memcpy(net_key, key, sizeof key);
    }
    len = sizeof name;
    if (nvs_get_str(nvs, "name", name, &len) != ESP_OK) {
        name[0] = '\0';
    }
    uint8_t kept[OTC_KEY_PROFILE_BYTES];
    len = sizeof kept;
    if (nvs_get_blob(nvs, "keys", kept, &len) == ESP_OK && otc_key_profile_decode(keys, kept, len)) {
        memcpy(key_profile, kept, sizeof key_profile);
    }
    ESP_LOGI(TAG, "%s network %u%s%s", paired ? "paired to" : "not paired: development", net_id,
             name[0] ? ", name " : "", name);
}

bool device_net(uint16_t *id, uint8_t key[OTC_KEY_BYTES])
{
    *id = net_id;
    memcpy(key, net_key, OTC_KEY_BYTES);
    return paired;
}

bool device_set_net(uint16_t id, const uint8_t key[OTC_KEY_BYTES])
{
    if (!(nvs_ok && nvs_set_u16(nvs, "net_id", id) == ESP_OK &&
          nvs_set_blob(nvs, "net_key", key, OTC_KEY_BYTES) == ESP_OK && nvs_commit(nvs) == ESP_OK)) {
        return false;
    }
    /* In use from the radio's next start of its link (radio_pair_stop does one). */
    net_id = id;
    memcpy(net_key, key, OTC_KEY_BYTES);
    paired = true;
    return true;
}

bool device_clear_net(void)
{
    if (!nvs_ok) {
        return false;
    }
    nvs_erase_key(nvs, "net_id");
    nvs_erase_key(nvs, "net_key");
    if (nvs_commit(nvs) != ESP_OK) {
        return false;
    }
    net_id = DEV_NET_ID;
    memcpy(net_key, DEV_KEY, OTC_KEY_BYTES);
    paired = false;
    return true;
}

const char *device_name(void)
{
    return name;
}

bool device_set_name(const char *n)
{
    size_t len = strlen(n);
    if (len > DEVICE_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        if (n[i] < 0x20 || n[i] > 0x7e) {
            return false;
        }
    }
    esp_err_t err = len ? nvs_set_str(nvs, "name", n) : nvs_erase_key(nvs, "name");
    if (!nvs_ok || (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) || nvs_commit(nvs) != ESP_OK) {
        return false;
    }
    memcpy(name, n, len + 1);
    return true;
}

void device_key_profile(uint8_t out[OTC_KEY_PROFILE_BYTES])
{
    memcpy(out, key_profile, OTC_KEY_PROFILE_BYTES);
}

bool device_set_key_profile(const uint8_t profile[OTC_KEY_PROFILE_BYTES])
{
    otc_key_profile_t keys[OTC_NUM_KEYS];
    if (!otc_key_profile_decode(keys, profile, OTC_KEY_PROFILE_BYTES)) {
        return false;
    }
    if (memcmp(profile, key_profile, sizeof key_profile) == 0) {
        return true; /* given again at each join: no flash write */
    }
    memcpy(key_profile, profile, sizeof key_profile);
    return nvs_ok && nvs_set_blob(nvs, "keys", key_profile, sizeof key_profile) == ESP_OK &&
           nvs_commit(nvs) == ESP_OK;
}

bool device_setup_requested(void)
{
    return setup_requested;
}

void device_restart_into_setup(void)
{
    ESP_LOGW(TAG, "restarting into setup mode");
    boot_request = SETUP_MAGIC;
    vTaskDelay(pdMS_TO_TICKS(100)); /* let the log out */
    esp_restart();
}

void device_power_hold(bool on)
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

void device_power_off(void)
{
    ESP_LOGI(TAG, "switching off");
    audio_set(AUDIO_SET_LOOP, AUDIO_LOOP_OFF);
    audio_set(AUDIO_SET_SIDETONE, 0);
    gpio_set_level(BP_GPIO_FLASHLIGHT, 0);
    gpio_set_level(BP_GPIO_VIBRATION, 0);
    vTaskDelay(pdMS_TO_TICKS(100));
    device_power_hold(false);
    /* The regulator stays on while the side button is still held, and drops when it is let
     * go. USB does not hold it on: only the button and PWR_HOLD reach its enable (main_pcb
     * README, "Soft power"). */
    vTaskDelay(portMAX_DELAY);
}

void device_restart(void)
{
    boot_request = 0;
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

void device_factory_reset(void)
{
    ESP_LOGW(TAG, "factory reset: erasing settings, pairing and name");
    if (nvs_ok) {
        nvs_close(nvs);
    }
    nvs_flash_deinit();
    esp_err_t err = nvs_flash_erase();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "erase failed: %s", esp_err_to_name(err));
    }
    device_restart();
}

/* ================= Console ================= */

static int hex_nibble(char c)
{
    return isdigit((unsigned char)c) ? c - '0' : isxdigit((unsigned char)c) ? (tolower((unsigned char)c) - 'a' + 10) : -1;
}

bool device_parse_key(const char *s, uint8_t key[OTC_KEY_BYTES])
{
    if (strlen(s) != 2 * OTC_KEY_BYTES) {
        return false;
    }
    for (size_t i = 0; i < OTC_KEY_BYTES; i++) {
        int hi = hex_nibble(s[2 * i]), lo = hex_nibble(s[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        key[i] = (uint8_t)(hi << 4 | lo);
    }
    return true;
}

static int cmd_pair(int argc, char **argv)
{
    if (argc == 1) {
        printf("%s network %u (key not shown). Takes effect after a restart.\n",
               paired ? "paired to" : "not paired: development", net_id);
        printf("pair <net id 1..65535> <key, 32 hex digits> | pair new <net id> | pair clear\n");
        return 0;
    }
    if (argc == 2 && strcmp(argv[1], "clear") == 0) {
        return device_clear_net() ? (printf("pairing cleared; restart to use the development network\n"), 0) : 1;
    }
    uint8_t key[OTC_KEY_BYTES];
    bool fresh = argc == 3 && strcmp(argv[1], "new") == 0;
    long id = argc == 3 ? strtol(argv[fresh ? 2 : 1], NULL, 0) : 0;
    if (fresh) {
        esp_fill_random(key, sizeof key);
    }
    if (id < 1 || id > 65535 || (!fresh && (argc != 3 || !device_parse_key(argv[2], key)))) {
        printf("pair <net id 1..65535> <key, 32 hex digits> | pair new <net id> | pair clear\n");
        return 1;
    }
    if (!device_set_net((uint16_t)id, key)) {
        printf("could not store the pairing\n");
        return 1;
    }
    if (fresh) {
        printf("new network %ld, key ", id);
        for (size_t i = 0; i < sizeof key; i++) {
            printf("%02x", key[i]);
        }
        printf("\n");
    }
    printf("stored; restart to use it\n");
    return 0;
}

static int cmd_name(int argc, char **argv)
{
    if (argc == 1) {
        printf("name: \"%s\"\n", name);
        return 0;
    }
    char buf[64] = "";
    for (int i = 1; i < argc; i++) {
        if (i > 1) {
            strlcat(buf, " ", sizeof buf);
        }
        strlcat(buf, argv[i], sizeof buf);
    }
    if (strcmp(buf, "-") == 0) {
        buf[0] = '\0';
    }
    if (!device_set_name(buf)) {
        printf("a name is up to %d printable characters ('name -' clears it)\n", DEVICE_NAME_MAX);
        return 1;
    }
    return 0;
}

static int cmd_setup(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    device_restart_into_setup();
    return 0;
}

static int cmd_factory_reset(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "yes") != 0) {
        printf("erases every setting, the pairing and the name, then restarts: 'factory_reset yes'\n");
        return 1;
    }
    device_factory_reset();
    return 0;
}

void device_register(void)
{
    const esp_console_cmd_t cmds[] = {
        {.command = "pair", .help = "show or set the network this pack belongs to", .func = cmd_pair},
        {.command = "name", .help = "show or set this pack's own name ('name -' clears it)", .func = cmd_name},
        {.command = "setup", .help = "restart into setup mode (Wi-Fi hotspot and set-up pages)", .func = cmd_setup},
        {.command = "factory_reset", .help = "erase settings, pairing, name and keys, then restart", .func = cmd_factory_reset},
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
}

#include "device.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "radio.h"
#include "ui_task.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_app_desc.h"
#include "esp_console.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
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
#define PAIR_MAGIC 0x9a17b0c3u /* the same, for "start pairing as soon as the show starts" */
static RTC_NOINIT_ATTR uint32_t boot_request;

/* Which task the watchdog found stuck, for the next start to record (device_note_stuck). */
#define STUCK_MAGIC 0x57c4ed01u
static RTC_NOINIT_ATTR uint32_t stuck_magic;
static RTC_NOINIT_ATTR char stuck_task[12];

/* The last start that followed a fault, kept in NVS for the `faults` command and setup mode. */
static char last_fault[48];
static uint32_t fault_count;

static nvs_handle_t nvs;
static bool nvs_ok;
static bool paired;
static uint16_t net_id = DEV_NET_ID;
static uint8_t net_key[OTC_KEY_BYTES];
static char name[DEVICE_NAME_MAX + 1];
static uint8_t key_profile[OTC_KEY_PROFILE_BYTES];
static bool setup_requested, pair_requested;
static uint8_t welcomed; /* the first-run screen was answered (NVS "welcomed"); a factory reset clears it */

static const char *fault_name(esp_reset_reason_t why)
{
    switch (why) {
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "low voltage";
    default: return NULL; /* switched on, restarted on purpose, or woken: not a fault */
    }
}

/* A start after a crash, a watchdog or a brownout: counted and kept, so a failure in a show can
 * be explained afterwards. One small NVS write, only on such a start. */
static void record_fault(esp_reset_reason_t why, const char *stuck)
{
    size_t len = sizeof last_fault;
    if (nvs_get_str(nvs, "fault", last_fault, &len) != ESP_OK) {
        last_fault[0] = '\0';
    }
    nvs_get_u32(nvs, "faults", &fault_count);
    const char *what = fault_name(why);
    if (what == NULL) {
        return;
    }
    fault_count++;
    const esp_app_desc_t *app = esp_app_get_description();
    if (stuck[0]) {
        snprintf(last_fault, sizeof last_fault, "%s (%s stuck), %.16s", what, stuck, app->version);
    } else {
        snprintf(last_fault, sizeof last_fault, "%s, %.16s", what, app->version);
    }
    ESP_LOGW(TAG, "started after a fault: %s (%lu so far)", last_fault, (unsigned long)fault_count);
    if (nvs_set_str(nvs, "fault", last_fault) != ESP_OK || nvs_set_u32(nvs, "faults", fault_count) != ESP_OK ||
        nvs_commit(nvs) != ESP_OK) {
        ESP_LOGW(TAG, "fault not stored");
    }
}

void device_note_stuck(const char *task)
{
    snprintf(stuck_task, sizeof stuck_task, "%s", task);
    stuck_magic = STUCK_MAGIC;
}

uint32_t device_faults(const char **last)
{
    *last = last_fault;
    return fault_count;
}

static bool clear_faults(void)
{
    last_fault[0] = '\0';
    fault_count = 0;
    if (!nvs_ok) {
        return false;
    }
    nvs_erase_key(nvs, "fault");
    nvs_erase_key(nvs, "faults");
    return nvs_commit(nvs) == ESP_OK;
}

void device_init(void)
{
    esp_reset_reason_t why = esp_reset_reason();
    setup_requested = boot_request == SETUP_MAGIC && why == ESP_RST_SW;
    pair_requested = boot_request == PAIR_MAGIC && why == ESP_RST_SW;
    boot_request = 0; /* a crash in setup mode comes back to the show */
    char stuck[sizeof stuck_task + 1] = "";
    if (stuck_magic == STUCK_MAGIC) {
        memcpy(stuck, stuck_task, sizeof stuck_task);
    }
    stuck_magic = 0;
    memcpy(net_key, DEV_KEY, sizeof net_key);
    otc_key_profile_t keys[OTC_NUM_KEYS];
    otc_key_profile_default(keys);
    otc_key_profile_encode(key_profile, sizeof key_profile, keys);
    nvs_ok = nvs_open("device", NVS_READWRITE, &nvs) == ESP_OK;
    if (!nvs_ok) {
        ESP_LOGE(TAG, "no NVS: development network, no name");
        return;
    }
    record_fault(why, stuck);
    nvs_get_u8(nvs, "welcomed", &welcomed);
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

bool device_pair_requested(void)
{
    return pair_requested;
}

void device_restart_into_pairing(void)
{
    ESP_LOGW(TAG, "restarting into the show to pair");
    boot_request = PAIR_MAGIC;
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_restart();
}

bool device_needs_welcome(void)
{
    return nvs_ok && !paired && !welcomed && !pair_requested;
}

void device_set_welcomed(void)
{
    welcomed = 1;
    if (!(nvs_ok && nvs_set_u8(nvs, "welcomed", 1) == ESP_OK && nvs_commit(nvs) == ESP_OK)) {
        ESP_LOGW(TAG, "first-run answer not stored");
    }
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

/* ---- Watchdog ----
 * The task watchdog (sdkconfig.defaults: 3 s, then a restart) watches the idle tasks and the
 * main loop. The main loop feeds it only while the radio, audio and UI tasks are all still going
 * round, judged by their heartbeats, so a task that hangs or deadlocks restarts the pack within
 * about 5 s instead of leaving it latched on and silent. The radio and audio tasks never call
 * the watchdog themselves: nothing from flash in their timed paths. */
#define STUCK_AFTER_MS 2000

static volatile bool watch_held;

void device_watch_hold(bool hold)
{
    watch_held = hold;
    /* A test can also keep the idle task and this loop off the CPU: report, don't restart. */
    const esp_task_wdt_config_t cfg = {.timeout_ms = CONFIG_ESP_TASK_WDT_TIMEOUT_S * 1000,
                                       .idle_core_mask = (1u << portNUM_PROCESSORS) - 1,
                                       .trigger_panic = !hold};
    esp_task_wdt_reconfigure(&cfg);
}

typedef struct {
    const char *name;
    uint32_t (*beat)(void);
    uint32_t seen, changed_at;
} watched_t;

void device_watch_poll(uint32_t now)
{
    static watched_t tasks[] = {{.name = "radio", .beat = radio_heartbeat}, {.name = "audio", .beat = audio_heartbeat}, {.name = "ui", .beat = ui_heartbeat}};
    static bool subscribed;
    if (!subscribed) {
        subscribed = esp_task_wdt_add(NULL) == ESP_OK;
        for (size_t i = 0; i < sizeof tasks / sizeof tasks[0]; i++) {
            tasks[i].changed_at = now;
        }
    }
    bool ok = true;
    for (size_t i = 0; i < sizeof tasks / sizeof tasks[0]; i++) {
        watched_t *t = &tasks[i];
        uint32_t b = t->beat();
        if (b != t->seen || b == 0 || watch_held) { /* 0: never started, nothing to watch */
            t->seen = b;
            t->changed_at = now;
        } else if (now - t->changed_at >= STUCK_AFTER_MS && ok) {
            ok = false;
            static const char *told;
            if (told != t->name) {
                told = t->name;
                ESP_LOGE(TAG, "%s task stuck for %lu ms: the watchdog will restart the pack", t->name,
                         (unsigned long)(now - t->changed_at));
                device_note_stuck(t->name);
            }
        }
    }
    if (ok && subscribed) {
        esp_task_wdt_reset();
    }
}

static int cmd_faults(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "clear") == 0) {
        bool ok = clear_faults();
        printf(ok ? "faults cleared\n" : "could not clear\n");
        return ok ? 0 : 1;
    }
    printf("this start: %s\n", fault_name(esp_reset_reason()) ? fault_name(esp_reset_reason()) : "normal");
    if (fault_count == 0) {
        printf("no faults recorded\n");
    } else {
        printf("%lu fault restarts recorded, the latest: %s ('faults clear' to reset)\n", (unsigned long)fault_count,
               last_fault);
    }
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
        {.command = "faults", .help = "restarts after a crash, watchdog or low voltage ('faults clear')", .func = cmd_faults},
        {.command = "factory_reset", .help = "erase settings, pairing, name and keys, then restart", .func = cmd_factory_reset},
    };
    for (size_t i = 0; i < sizeof cmds / sizeof cmds[0]; i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
}

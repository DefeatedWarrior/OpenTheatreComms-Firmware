/*
 * Setup mode (docs/OPERATING.md, "Setup mode"): the pack restarts into this instead of the
 * show. No audio or radio; a Wi-Fi hotspot with a fresh random password shown on the screen,
 * a DNS server that sends every name to the pack so phones open the set-up page by themselves
 * (a captive portal), and that page: name and settings, pairing, firmware update, status.
 * Leaving (the page's Done, or Menu held 2 s) restarts into the show.
 *
 * Unlike the show, this mode uses the heap freely (Wi-Fi, lwIP and the web server do): nothing
 * here has a deadline.
 */
#include "setup_mode.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bootloader_random.h"
#include "device.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "pack_settings.h"
#include "qrcode.h"
#include "ui_task.h"

#define TAG "setup"

#define AP_IP "10.0.0.1" /* short enough to fit the screen */
#define AP_IP_U32 ESP_IP4TOADDR(10, 0, 0, 1)
#define AP_CHANNEL 6
#define AP_MAX_PHONES 4
#define PASSWORD_LEN 8
#define IDLE_EXIT_MS (15u * 60u * 1000u) /* nobody connected this long: back to the show */
#define OTA_CHUNK 2048

extern const char setup_page_start[] asm("_binary_setup_page_html_start");
extern const char setup_page_end[] asm("_binary_setup_page_html_end");

static otc_ui_setup_t screen;
static char ssid[16];
static char password[PASSWORD_LEN + 1];
static volatile int phones;
static volatile int update_pct = -1; /* a firmware update in progress, else -1 */
static volatile bool update_done;
static volatile uint32_t restart_at_ms; /* 0 = none */
static volatile bool restart_pairing;   /* ...into the show with the pairing screens open */
static volatile bool restart_reset;      /* that restart is a factory reset */
static uint32_t last_seen_ms;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ================= The screen ================= */

static void screen_line(char *buf, size_t size)
{
    if (update_done) {
        snprintf(buf, size, "Updated!");
    } else if (update_pct >= 0) {
        snprintf(buf, size, "Upd %d%%", update_pct);
    } else if (restart_at_ms) {
        snprintf(buf, size, "Restarting");
    } else if (phones > 0) {
        snprintf(buf, size, "%d phone%s", phones, phones == 1 ? "" : "s");
    } else {
        snprintf(buf, size, "Menu: exit");
    }
}

static void qr_into_screen(esp_qrcode_handle_t q)
{
    int n = esp_qrcode_get_size(q);
    if (n > OTC_UI_QR_MAX) {
        return;
    }
    screen.qr_size = (uint8_t)n;
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            otc_ui_setup_qr_set(&screen, x, y, esp_qrcode_get_module(q, x, y));
        }
    }
}

/* ================= Wi-Fi ================= */

/* No 0/O, 1/l/I: read off a small screen and typed on a phone. */
static void make_password(void)
{
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    bootloader_random_enable(); /* true randomness before the radio is on */
    for (int i = 0; i < PASSWORD_LEN; i++) {
        password[i] = alphabet[esp_random() % (sizeof alphabet - 1)];
    }
    bootloader_random_disable();
    password[PASSWORD_LEN] = '\0';
}

static void on_wifi(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    wifi_sta_list_t list;
    if ((id == WIFI_EVENT_AP_STACONNECTED || id == WIFI_EVENT_AP_STADISCONNECTED) &&
        esp_wifi_ap_get_sta_list(&list) == ESP_OK) {
        phones = list.num;
        last_seen_ms = now_ms();
    }
}

static void wifi_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *ap = esp_netif_create_default_wifi_ap();

    /* Our own address, and DHCP telling phones where the portal is (RFC 8910). */
    esp_netif_ip_info_t ip = {.ip.addr = AP_IP_U32, .gw.addr = AP_IP_U32, .netmask.addr = ESP_IP4TOADDR(255, 255, 255, 0)};
    esp_netif_dhcps_stop(ap);
    esp_netif_set_ip_info(ap, &ip);
    static char portal_uri[] = "http://" AP_IP "/";
    esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, portal_uri, strlen(portal_uri));
    esp_netif_dhcps_start(ap);

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi, NULL));
    wifi_config_t cfg = {.ap = {.channel = AP_CHANNEL, .max_connection = AP_MAX_PHONES,
                                .authmode = WIFI_AUTH_WPA2_PSK, .pmf_cfg = {.capable = true}}};
    size_t sl = strlen(ssid);
    memcpy(cfg.ap.ssid, ssid, sl);
    cfg.ap.ssid_len = (uint8_t)sl;
    memcpy(cfg.ap.password, password, sizeof password);
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM)); /* nothing of this kept in NVS */
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
}

/* ================= DNS: every name is us ================= */

static void dns_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof addr) != 0) {
        ESP_LOGE(TAG, "DNS server could not start: phones will need the address typed in");
        vTaskDelete(NULL);
    }
    static uint8_t pkt[512];
    for (;;) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof from;
        int n = recvfrom(sock, pkt, sizeof pkt - 16, 0, (struct sockaddr *)&from, &from_len);
        if (n < 12 || (pkt[2] & 0x80) || pkt[4] != 0 || pkt[5] != 1) {
            continue; /* not a query with one question */
        }
        /* Find the end of the question: the name, then type and class. */
        int p = 12;
        while (p < n && pkt[p] != 0) {
            p += pkt[p] + 1;
        }
        p += 5;
        if (p > n) {
            continue;
        }
        bool type_a = pkt[p - 4] == 0 && pkt[p - 3] == 1;
        pkt[2] = 0x84 | (pkt[2] & 0x01); /* response, authoritative, keep "recursion desired" */
        pkt[3] = 0x00;
        pkt[6] = 0;
        pkt[7] = type_a ? 1 : 0; /* answers */
        memset(&pkt[8], 0, 4);   /* no authority or extra records */
        int len = p;
        if (type_a) {
            static const uint8_t answer[] = {0xc0, 0x0c, 0, 1, 0, 1, 0, 0, 0, 0, 0, 4, 10, 0, 0, 1};
            memcpy(&pkt[len], answer, sizeof answer);
            len += sizeof answer;
        }
        sendto(sock, pkt, (size_t)len, 0, (struct sockaddr *)&from, from_len);
    }
}

/* ================= Web ================= */

static void seen(void)
{
    last_seen_ms = now_ms();
}

/* Read a small request body (a form). False and an error sent if it is too big. */
static bool read_body(httpd_req_t *req, char *buf, size_t size)
{
    if (req->content_len >= size) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "too long");
        return false;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            return false;
        }
        got += (size_t)r;
    }
    buf[got] = '\0';
    return true;
}

/* A form field, URL-decoded. False if absent. */
static bool form_value(const char *body, const char *key, char *out, size_t size)
{
    char raw[96];
    if (httpd_query_key_value(body, key, raw, sizeof raw) != ESP_OK) {
        return false;
    }
    size_t o = 0;
    for (size_t i = 0; raw[i] && o + 1 < size; i++) {
        if (raw[i] == '+') {
            out[o++] = ' ';
        } else if (raw[i] == '%' && isxdigit((unsigned char)raw[i + 1]) && isxdigit((unsigned char)raw[i + 2])) {
            char hex[3] = {raw[i + 1], raw[i + 2], 0};
            out[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            out[o++] = raw[i];
        }
    }
    out[o] = '\0';
    return true;
}

static void json_string(httpd_req_t *req, const char *s)
{
    char buf[80];
    size_t o = 0;
    buf[o++] = '"';
    for (; *s && o < sizeof buf - 8; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            buf[o++] = '\\';
            buf[o++] = (char)c;
        } else if (c >= 0x20 && c < 0x7f) {
            buf[o++] = (char)c;
        }
    }
    buf[o++] = '"';
    buf[o] = '\0';
    httpd_resp_sendstr_chunk(req, buf);
}

static esp_err_t send_json_ok(httpd_req_t *req, bool ok, const char *msg)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, ok ? "{\"ok\":true,\"msg\":" : "{\"ok\":false,\"msg\":");
    json_string(req, msg);
    httpd_resp_sendstr_chunk(req, "}");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t page(httpd_req_t *req)
{
    seen();
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, setup_page_start, setup_page_end - setup_page_start - 1);
}

static const char *reset_reason(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: return "power on";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_BROWNOUT: return "low voltage";
    case ESP_RST_DEEPSLEEP: return "sleep";
    default: return "other";
    }
}

static esp_err_t api_status(httpd_req_t *req)
{
    seen();
    const esp_app_desc_t *app = esp_app_get_description();
    const esp_partition_t *running = esp_ota_get_running_partition();
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    uint16_t net_id;
    uint8_t key[OTC_KEY_BYTES];
    bool paired = device_net(&net_id, key);
    char buf[160];
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "{\"version\":");
    json_string(req, app->version);
    httpd_resp_sendstr_chunk(req, ",\"built\":");
    snprintf(buf, sizeof buf, "%s %s", app->date, app->time);
    json_string(req, buf);
    httpd_resp_sendstr_chunk(req, ",\"idf\":");
    json_string(req, app->idf_ver);
    httpd_resp_sendstr_chunk(req, ",\"name\":");
    json_string(req, device_name());
    httpd_resp_sendstr_chunk(req, ",\"slot\":");
    json_string(req, running ? running->label : "?");
    httpd_resp_sendstr_chunk(req, ",\"last_start\":");
    json_string(req, reset_reason());
    const char *fault;
    uint32_t faults = device_faults(&fault);
    httpd_resp_sendstr_chunk(req, ",\"last_fault\":");
    json_string(req, faults ? fault : "none");
    snprintf(buf, sizeof buf, ",\"faults\":%lu", (unsigned long)faults);
    httpd_resp_sendstr_chunk(req, buf);
    snprintf(buf, sizeof buf,
             ",\"id\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"paired\":%s,\"net_id\":%u,\"battery\":%d,"
             "\"uptime_s\":%lu,\"heap_free\":%lu}",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], paired ? "true" : "false", net_id, ui_battery_pct(),
             (unsigned long)(esp_timer_get_time() / 1000000), (unsigned long)esp_get_free_heap_size());
    httpd_resp_sendstr_chunk(req, buf);
    return httpd_resp_sendstr_chunk(req, NULL);
}

static esp_err_t api_settings_get(httpd_req_t *req)
{
    seen();
    const otc_settings_t *s = pack_settings();
    char buf[96];
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    for (size_t i = 0; i < s->count; i++) {
        const otc_setting_def_t *d = &s->defs[i];
        snprintf(buf, sizeof buf, "%s{\"key\":\"%s\",\"value\":%ld,\"min\":%ld,\"max\":%ld,\"def\":%ld,\"help\":",
                 i ? "," : "", d->key, (long)s->values[i], (long)d->min, (long)d->max, (long)d->def);
        httpd_resp_sendstr_chunk(req, buf);
        json_string(req, d->help);
        httpd_resp_sendstr_chunk(req, "}");
    }
    httpd_resp_sendstr_chunk(req, "]");
    return httpd_resp_sendstr_chunk(req, NULL);
}

/* key=value pairs, every one checked; the good ones are stored. */
static esp_err_t api_settings_post(httpd_req_t *req)
{
    seen();
    static char body[1024];
    if (!read_body(req, body, sizeof body)) {
        return ESP_FAIL;
    }
    otc_settings_t *s = pack_settings();
    int stored = 0;
    char bad[64] = "";
    for (size_t i = 0; i < s->count; i++) {
        char v[16];
        if (!form_value(body, s->defs[i].key, v, sizeof v)) {
            continue;
        }
        char *end;
        long n = strtol(v, &end, 10);
        if (*v == '\0' || *end != '\0' || otc_settings_set(s, (int)i, (int32_t)n) != OTC_OK) {
            if (strlen(bad) + strlen(s->defs[i].key) + 2 < sizeof bad) {
                strcat(bad, bad[0] ? ", " : "");
                strcat(bad, s->defs[i].key);
            }
            continue;
        }
        stored++;
    }
    char msg[96];
    if (bad[0]) {
        snprintf(msg, sizeof msg, "not allowed: %s", bad);
    } else {
        snprintf(msg, sizeof msg, "%d saved", stored);
    }
    return send_json_ok(req, bad[0] == '\0', msg);
}

static esp_err_t api_name(httpd_req_t *req)
{
    seen();
    char body[128], name[32];
    if (!read_body(req, body, sizeof body)) {
        return ESP_FAIL;
    }
    if (!form_value(body, "name", name, sizeof name) || !device_set_name(name)) {
        return send_json_ok(req, false, "up to 12 plain letters, digits or signs");
    }
    return send_json_ok(req, true, "saved");
}

static esp_err_t api_pair(httpd_req_t *req)
{
    seen();
    char body[160], id_s[12], key_s[40], fresh[4];
    if (!read_body(req, body, sizeof body)) {
        return ESP_FAIL;
    }
    if (form_value(body, "clear", fresh, sizeof fresh)) {
        return send_json_ok(req, device_clear_net(), "pairing cleared: development network after restart");
    }
    long id = form_value(body, "net_id", id_s, sizeof id_s) ? strtol(id_s, NULL, 0) : 0;
    if (id < 1 || id > 65535) {
        return send_json_ok(req, false, "network ID is 1 to 65535");
    }
    uint8_t key[OTC_KEY_BYTES];
    bool make = form_value(body, "new", fresh, sizeof fresh);
    if (make) {
        esp_fill_random(key, sizeof key);
    } else if (!form_value(body, "key", key_s, sizeof key_s) || !device_parse_key(key_s, key)) {
        return send_json_ok(req, false, "the key is 32 hex digits");
    }
    if (!device_set_net((uint16_t)id, key)) {
        return send_json_ok(req, false, "could not store it");
    }
    if (!make) {
        return send_json_ok(req, true, "paired: in use after restart");
    }
    char msg[80];
    int o = snprintf(msg, sizeof msg, "new network %ld, key ", id);
    for (size_t i = 0; i < sizeof key && o < (int)sizeof msg - 2; i++) {
        o += snprintf(msg + o, sizeof msg - (size_t)o, "%02x", key[i]);
    }
    return send_json_ok(req, true, msg);
}

/* A firmware image as the raw body. Checked by the OTA layer (image format, checksum) and by
 * us (same project), then booted at the next restart; if it then fails to start, the
 * bootloader goes back to this one. */
static esp_err_t api_update(httpd_req_t *req)
{
    seen();
    const esp_partition_t *slot = esp_ota_get_next_update_partition(NULL);
    if (slot == NULL || req->content_len == 0 || req->content_len > slot->size) {
        return send_json_ok(req, false, "no room for that image");
    }
    esp_ota_handle_t ota;
    if (esp_ota_begin(slot, req->content_len, &ota) != ESP_OK) {
        return send_json_ok(req, false, "could not start the update");
    }
    static char buf[OTA_CHUNK];
    size_t got = 0;
    update_pct = 0;
    update_done = false;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf, sizeof buf);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0 || esp_ota_write(ota, buf, (size_t)r) != ESP_OK) {
            esp_ota_abort(ota);
            update_pct = -1;
            return send_json_ok(req, false, "the upload broke off or the image is not valid");
        }
        got += (size_t)r;
        update_pct = (int)(got * 100u / req->content_len);
        seen();
    }
    esp_app_desc_t desc;
    if (esp_ota_end(ota) != ESP_OK || esp_ota_get_partition_description(slot, &desc) != ESP_OK) {
        update_pct = -1;
        return send_json_ok(req, false, "the image is not valid (checksum or format)");
    }
    if (strcmp(desc.project_name, esp_app_get_description()->project_name) != 0) {
        update_pct = -1;
        return send_json_ok(req, false, "that is not beltpack firmware");
    }
    if (esp_ota_set_boot_partition(slot) != ESP_OK) {
        update_pct = -1;
        return send_json_ok(req, false, "could not select the new firmware");
    }
    update_pct = -1;
    update_done = true;
    ESP_LOGI(TAG, "firmware %s written to %s; restarting into it", desc.version, slot->label);
    restart_at_ms = now_ms() + 1500;
    char msg[64];
    snprintf(msg, sizeof msg, "firmware %s installed: restarting", desc.version);
    return send_json_ok(req, true, msg);
}

static esp_err_t api_pair_radio(httpd_req_t *req)
{
    seen();
    restart_pairing = true;
    restart_at_ms = now_ms() + 1000;
    return send_json_ok(req, true, "restarting to pair: watch the pack's screen");
}

static esp_err_t api_done(httpd_req_t *req)
{
    restart_at_ms = now_ms() + 1000;
    return send_json_ok(req, true, "restarting into the show");
}

static esp_err_t api_factory_reset(httpd_req_t *req)
{
    char body[32], v[8];
    if (!read_body(req, body, sizeof body) || !form_value(body, "confirm", v, sizeof v) || strcmp(v, "yes") != 0) {
        return send_json_ok(req, false, "not confirmed");
    }
    restart_reset = true;
    restart_at_ms = now_ms() + 1000;
    return send_json_ok(req, true, "erasing everything and restarting");
}

/* Anything else (a phone checking for a captive portal, a page from before): to the set-up page. */
static esp_err_t redirect(httpd_req_t *req)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" AP_IP "/");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, NULL, 0);
}

static void web_start(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 12;
    cfg.stack_size = 8192;
    cfg.lru_purge_enable = true;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.recv_wait_timeout = 10;
    httpd_handle_t server;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "web server did not start (%s); %u bytes of internal RAM free", esp_err_to_name(err),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        return; /* the screen still says how to leave */
    }
    const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = page},
        {.uri = "/api/status", .method = HTTP_GET, .handler = api_status},
        {.uri = "/api/settings", .method = HTTP_GET, .handler = api_settings_get},
        {.uri = "/api/settings", .method = HTTP_POST, .handler = api_settings_post},
        {.uri = "/api/name", .method = HTTP_POST, .handler = api_name},
        {.uri = "/api/pair", .method = HTTP_POST, .handler = api_pair},
        {.uri = "/api/pair_radio", .method = HTTP_POST, .handler = api_pair_radio},
        {.uri = "/api/update", .method = HTTP_POST, .handler = api_update},
        {.uri = "/api/done", .method = HTTP_POST, .handler = api_done},
        {.uri = "/api/factory_reset", .method = HTTP_POST, .handler = api_factory_reset},
        {.uri = "/*", .method = HTTP_GET, .handler = redirect},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        ESP_ERROR_CHECK(httpd_register_uri_handler(server, &uris[i]));
    }
}

/* Restarts asked for by the page, and leaving by itself when nobody is using it. */
static void watch_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(200));
        uint32_t now = now_ms();
        if (restart_at_ms && (int32_t)(now - restart_at_ms) >= 0) {
            if (restart_reset) {
                device_factory_reset();
            }
            if (restart_pairing) {
                device_restart_into_pairing();
            }
            device_restart();
        }
        if (phones == 0 && update_pct < 0 && now - last_seen_ms >= IDLE_EXIT_MS) {
            ESP_LOGI(TAG, "nobody connected for %u min: back to the show", (unsigned)(IDLE_EXIT_MS / 60000u));
            device_restart();
        }
    }
}

/* ================= Start ================= */

void setup_mode_start(otc_i2c_t *bus, otc_tca9555_t *main_expander)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ssid, sizeof ssid, "OTC-%02X%02X%02X", mac[3], mac[4], mac[5]);
    make_password();
    char wifi_qr[64];
    snprintf(wifi_qr, sizeof wifi_qr, "WIFI:T:WPA;S:%s;P:%s;;", ssid, password);
    esp_qrcode_config_t qr = {.display_func = qr_into_screen, .max_qrcode_version = 3,
                              .qrcode_ecc_level = ESP_QRCODE_ECC_LOW};
    if (esp_qrcode_generate(&qr, wifi_qr) != ESP_OK) {
        ESP_LOGW(TAG, "no QR code: the name and password are on the screen");
    }
    screen.ssid = ssid;
    screen.password = password;
    screen.address = AP_IP;
    ui_start_setup(bus, main_expander, &screen, screen_line);

    last_seen_ms = now_ms();
    wifi_start();
    xTaskCreatePinnedToCore(dns_task, "dns", 3072, NULL, 4, NULL, 0);
    web_start();
    xTaskCreatePinnedToCore(watch_task, "setup", 3072, NULL, 3, NULL, 0);
    ESP_LOGI(TAG, "setup mode: Wi-Fi \"%s\", password on the screen, page http://%s/ (%u bytes internal RAM free)",
             ssid, AP_IP, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

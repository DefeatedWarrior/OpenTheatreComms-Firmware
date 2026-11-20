#include "otc/esp_nvs_store.h"

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

#define TAG "settings"

static int get(void *ctx, const char *key, int32_t *value)
{
    return nvs_get_i32((nvs_handle_t)(uintptr_t)ctx, key, value) == ESP_OK ? OTC_OK : OTC_ERR_STORE;
}

/* Written and committed at once: a setting must survive the pack being switched off a moment
 * later. Unchanged values are not rewritten, to spare the flash. */
static int set(void *ctx, const char *key, int32_t value)
{
    nvs_handle_t h = (nvs_handle_t)(uintptr_t)ctx;
    int32_t old;
    if (nvs_get_i32(h, key, &old) == ESP_OK && old == value) {
        return OTC_OK;
    }
    esp_err_t err = nvs_set_i32(h, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "could not store %s: %s", key, esp_err_to_name(err));
        return OTC_ERR_STORE;
    }
    return OTC_OK;
}

static int erase_all(void *ctx)
{
    nvs_handle_t h = (nvs_handle_t)(uintptr_t)ctx;
    return nvs_erase_all(h) == ESP_OK && nvs_commit(h) == ESP_OK ? OTC_OK : OTC_ERR_STORE;
}

esp_err_t otc_esp_nvs_store_open(otc_store_t *store, const char *name_space)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "settings storage unreadable (%s): erasing it, settings back to defaults",
                 esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    nvs_handle_t h = 0;
    if (err == ESP_OK) {
        err = nvs_open(name_space, NVS_READWRITE, &h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings storage not available (%s): using defaults, changes will not be kept",
                 esp_err_to_name(err));
        return err;
    }
    store->ctx = (void *)(uintptr_t)h;
    store->get = get;
    store->set = set;
    store->erase_all = erase_all;
    return ESP_OK;
}

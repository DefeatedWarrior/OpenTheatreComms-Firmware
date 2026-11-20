/*
 * The settings store on the boards: one NVS namespace, one 32-bit value per key.
 */
#ifndef OTC_ESP_NVS_STORE_H
#define OTC_ESP_NVS_STORE_H

#include "esp_err.h"
#include "otc/settings.h"

/* Start NVS if needed and open `name_space` (at most 15 characters) for the store. If the NVS
 * partition is unreadable (a different layout, or a new ESP-IDF version's format), it is
 * erased and started afresh, so settings go back to their defaults rather than the pack
 * failing to start. Keeps the namespace open for good: call once at start-up. */
esp_err_t otc_esp_nvs_store_open(otc_store_t *store, const char *name_space);

#endif /* OTC_ESP_NVS_STORE_H */

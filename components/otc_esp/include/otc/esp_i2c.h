/* The chip drivers' I2C bus (otc/drv/i2c.h) on top of ESP-IDF's I2C master driver. */
#ifndef OTC_ESP_I2C_H
#define OTC_ESP_I2C_H

#include <stdbool.h>

#include "esp_err.h"
#include "otc/drv/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int sda_gpio;
    int scl_gpio;
    uint32_t hz;
    /* Turn on the ESP32's weak internal pull-ups as well. Harmless next to the board's real
     * ones, and it lets a beltpack main board be tested without its top board (which is
     * where the real pull-ups are). */
    bool internal_pullups;
} otc_esp_i2c_config_t;

/* Start the bus and fill in *bus for the drivers. One bus per program. */
esp_err_t otc_esp_i2c_init(otc_i2c_t *bus, const otc_esp_i2c_config_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* OTC_ESP_I2C_H */

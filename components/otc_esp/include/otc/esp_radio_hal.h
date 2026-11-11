/*
 * The hardware layer Semtech's LR20xx driver needs (its lr20xx_hal.h), on ESP-IDF: SPI, the
 * NSS, BUSY and NRESET pins. One otc_lr20xx_hal_t per radio; pass its address as the
 * driver's `context`.
 */
#ifndef OTC_ESP_RADIO_HAL_H
#define OTC_ESP_RADIO_HAL_H

#include <stdbool.h>
#include <stdint.h>

#include "driver/spi_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Largest single SPI transfer: a 5-byte command plus a 511-byte packet, with room to spare. */
#define OTC_LR20XX_HAL_BUFFER 600

typedef struct {
    spi_host_device_t host;
    int gpio_sck, gpio_mosi, gpio_miso; /* used only if init_bus is set */
    int gpio_nss, gpio_busy, gpio_nreset;
    uint32_t spi_hz;
    bool init_bus; /* false if another radio on the same bus has already set it up */
} otc_lr20xx_hal_config_t;

typedef struct {
    spi_host_device_t host;
    spi_device_handle_t dev;
    int gpio_nss, gpio_busy, gpio_nreset;
    uint32_t spi_hz;
    bool asleep;
    uint32_t busy_timeouts; /* times BUSY stayed high too long: 0 on a healthy radio */
    /* Transfer buffers, here rather than on a stack so they are in DMA-capable memory and
     * nothing is allocated while running. */
    uint8_t tx[OTC_LR20XX_HAL_BUFFER] __attribute__((aligned(4)));
    uint8_t rx[OTC_LR20XX_HAL_BUFFER] __attribute__((aligned(4)));
} otc_lr20xx_hal_t;

esp_err_t otc_lr20xx_hal_init(otc_lr20xx_hal_t *hal, const otc_lr20xx_hal_config_t *cfg);

/* Change the SPI clock (used by the bring-up app to find the fastest reliable speed). */
esp_err_t otc_lr20xx_hal_set_speed(otc_lr20xx_hal_t *hal, uint32_t spi_hz);

/* Level of the BUSY pin right now. */
int otc_lr20xx_hal_busy(const otc_lr20xx_hal_t *hal);

#ifdef __cplusplus
}
#endif

#endif /* OTC_ESP_RADIO_HAL_H */

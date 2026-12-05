/*
 * lr20xx_hal.h for ESP-IDF. The sequencing follows Semtech's reference implementation
 * (examples/radio_hal/lr20xx_hal.c in Lora-net/usp), with one addition: every wait for BUSY
 * has a time limit, so a dead or missing radio is an error instead of a hang.
 */
#include <string.h>

#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lr20xx_hal.h"
#include "otc/esp_radio_hal.h"
#include "soc/soc_caps.h"

/* Commands answer in microseconds; calibration and start-up take tens of milliseconds. */
#define BUSY_TIMEOUT_US 1000000
#define BUSY_SPIN_US 3000 /* poll flat out this long, then yield between polls */

static esp_err_t add_device(otc_lr20xx_hal_t *hal)
{
    const spi_device_interface_config_t dev = {
        .clock_speed_hz = (int)hal->spi_hz,
        .mode = 0,
        .spics_io_num = -1, /* NSS is driven by hand: a read is two NSS pulses with a wait between */
        .queue_size = 1,
    };
    return spi_bus_add_device(hal->host, &dev, &hal->dev);
}

esp_err_t otc_lr20xx_hal_init(otc_lr20xx_hal_t *hal, const otc_lr20xx_hal_config_t *cfg)
{
    memset(hal, 0, sizeof *hal);
    hal->host = cfg->host;
    hal->gpio_nss = cfg->gpio_nss;
    hal->gpio_busy = cfg->gpio_busy;
    hal->gpio_nreset = cfg->gpio_nreset;
    hal->spi_hz = cfg->spi_hz;

    gpio_set_level(cfg->gpio_nss, 1);
    gpio_set_level(cfg->gpio_nreset, 1);
    const gpio_config_t outputs = {
        .pin_bit_mask = BIT64(cfg->gpio_nss) | BIT64(cfg->gpio_nreset),
        .mode = GPIO_MODE_OUTPUT,
    };
    const gpio_config_t busy = {
        .pin_bit_mask = BIT64(cfg->gpio_busy),
        .mode = GPIO_MODE_INPUT,
        /* Pulled up, so an unconnected BUSY reads "busy" and is caught by the timeout. */
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    esp_err_t err = gpio_config(&outputs);
    if (err == ESP_OK) {
        err = gpio_config(&busy);
    }
    if (err == ESP_OK && cfg->init_bus) {
        const spi_bus_config_t bus = {
            .mosi_io_num = cfg->gpio_mosi,
            .miso_io_num = cfg->gpio_miso,
            .sclk_io_num = cfg->gpio_sck,
            .quadwp_io_num = -1,
            .quadhd_io_num = -1,
            .max_transfer_sz = SOC_SPI_MAXIMUM_BUFFER_SIZE,
        };
        /* No DMA: it added about 8 us to every transaction (DECISIONS.md, 2026-12-05). transfer()
         * splits anything longer than the SPI unit's own 64-byte buffer. */
        err = spi_bus_initialize(cfg->host, &bus, SPI_DMA_DISABLED);
    }
    if (err == ESP_OK) {
        err = add_device(hal);
    }
    return err;
}

esp_err_t otc_lr20xx_hal_set_speed(otc_lr20xx_hal_t *hal, uint32_t spi_hz)
{
    esp_err_t err = spi_bus_remove_device(hal->dev);
    if (err == ESP_OK) {
        hal->spi_hz = spi_hz;
        err = add_device(hal);
    }
    return err;
}

int otc_lr20xx_hal_busy(const otc_lr20xx_hal_t *hal)
{
    return gpio_get_level(hal->gpio_busy);
}

static bool wait_not_busy(otc_lr20xx_hal_t *hal)
{
    int64_t start = esp_timer_get_time();
    while (gpio_get_level(hal->gpio_busy) != 0) {
        int64_t waited = esp_timer_get_time() - start;
        if (waited > BUSY_TIMEOUT_US) {
            hal->busy_timeouts++;
            return false;
        }
        if (waited > BUSY_SPIN_US) {
            vTaskDelay(1);
        }
    }
    return true;
}

static void nss_pulse(otc_lr20xx_hal_t *hal, uint32_t us)
{
    gpio_set_level(hal->gpio_nss, 0);
    esp_rom_delay_us(us);
    gpio_set_level(hal->gpio_nss, 1);
}

/* Wait until the radio can take a command, waking it first if it was put to sleep. */
static bool ready(otc_lr20xx_hal_t *hal)
{
    if (hal->asleep) {
        nss_pulse(hal, 100);
        hal->asleep = false;
    }
    return wait_not_busy(hal);
}

/* One NSS-low period: clock out `len` bytes from hal->tx, capturing the reply in hal->rx. The
 * bus has no DMA, so the SPI unit moves at most 64 bytes a transaction: longer transfers go in
 * pieces while NSS stays low, which the radio does not mind (DECISIONS.md, 2026-12-05). */
static bool transfer(otc_lr20xx_hal_t *hal, size_t len)
{
    esp_err_t err = ESP_OK;
    gpio_set_level(hal->gpio_nss, 0);
    for (size_t at = 0; at < len && err == ESP_OK; at += SOC_SPI_MAXIMUM_BUFFER_SIZE) {
        size_t n = len - at < SOC_SPI_MAXIMUM_BUFFER_SIZE ? len - at : SOC_SPI_MAXIMUM_BUFFER_SIZE;
        spi_transaction_t t = {.length = n * 8, .tx_buffer = hal->tx + at, .rx_buffer = hal->rx + at};
        err = spi_device_polling_transmit(hal->dev, &t);
    }
    gpio_set_level(hal->gpio_nss, 1);
    return err == ESP_OK;
}

lr20xx_hal_status_t lr20xx_hal_reset(const void *context)
{
    otc_lr20xx_hal_t *hal = (otc_lr20xx_hal_t *)context;
    gpio_set_level(hal->gpio_nreset, 0);
    esp_rom_delay_us(1000);
    gpio_set_level(hal->gpio_nreset, 1);
    hal->asleep = false;
    /* Give the chip a moment to raise BUSY, so the next command waits for start-up to end
     * rather than slipping in before it has begun. */
    esp_rom_delay_us(200);
    return LR20XX_HAL_STATUS_OK;
}

lr20xx_hal_status_t lr20xx_hal_wakeup(const void *context)
{
    otc_lr20xx_hal_t *hal = (otc_lr20xx_hal_t *)context;
    nss_pulse(hal, 100);
    hal->asleep = false;
    return LR20XX_HAL_STATUS_OK;
}

lr20xx_hal_status_t lr20xx_hal_write(const void *context, const uint8_t *command,
                                     const uint16_t command_length, const uint8_t *data,
                                     const uint16_t data_length)
{
    otc_lr20xx_hal_t *hal = (otc_lr20xx_hal_t *)context;
    size_t total = (size_t)command_length + data_length;
    if (total == 0 || total > OTC_LR20XX_HAL_BUFFER || !ready(hal)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    memcpy(hal->tx, command, command_length);
    if (data_length > 0) {
        memcpy(hal->tx + command_length, data, data_length);
    }
    if (!transfer(hal, total)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    /* The "set sleep" command (0x01 0x27): the radio now ignores BUSY-based handshaking
     * until it is woken with an NSS pulse. */
    if (command_length >= 2 && command[0] == 0x01 && command[1] == 0x27) {
        hal->asleep = true;
        esp_rom_delay_us(500);
    }
    return LR20XX_HAL_STATUS_OK;
}

lr20xx_hal_status_t lr20xx_hal_read(const void *context, const uint8_t *command,
                                    const uint16_t command_length, uint8_t *data,
                                    const uint16_t data_length)
{
    otc_lr20xx_hal_t *hal = (otc_lr20xx_hal_t *)context;
    /* The reply is two status bytes, then the data. */
    size_t reply = (size_t)data_length + 2;
    if (command_length == 0 || command_length > OTC_LR20XX_HAL_BUFFER ||
        reply > OTC_LR20XX_HAL_BUFFER || !ready(hal)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    memcpy(hal->tx, command, command_length);
    if (!transfer(hal, command_length)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    if (data_length == 0) {
        return LR20XX_HAL_STATUS_OK;
    }
    if (!wait_not_busy(hal)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    /* Only zeros may go out while reading: anything else is taken as a new command. */
    memset(hal->tx, 0, reply);
    if (!transfer(hal, reply)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    memcpy(data, hal->rx + 2, data_length);
    return LR20XX_HAL_STATUS_OK;
}

lr20xx_hal_status_t lr20xx_hal_direct_read(const void *context, uint8_t *data,
                                           const uint16_t data_length)
{
    otc_lr20xx_hal_t *hal = (otc_lr20xx_hal_t *)context;
    if (data_length == 0 || data_length > OTC_LR20XX_HAL_BUFFER || !ready(hal)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    memset(hal->tx, 0, data_length);
    if (!transfer(hal, data_length)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    memcpy(data, hal->rx, data_length);
    return LR20XX_HAL_STATUS_OK;
}

lr20xx_hal_status_t lr20xx_hal_direct_read_fifo(const void *context, const uint8_t *command,
                                                const uint16_t command_length, uint8_t *data,
                                                const uint16_t data_length)
{
    otc_lr20xx_hal_t *hal = (otc_lr20xx_hal_t *)context;
    /* One NSS-low period: the command, then the data straight after it. */
    size_t total = (size_t)command_length + data_length;
    if (total == 0 || total > OTC_LR20XX_HAL_BUFFER || !ready(hal)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    memset(hal->tx, 0, total);
    memcpy(hal->tx, command, command_length);
    if (!transfer(hal, total)) {
        return LR20XX_HAL_STATUS_ERROR;
    }
    if (data_length > 0) {
        memcpy(data, hal->rx + command_length, data_length);
    }
    return LR20XX_HAL_STATUS_OK;
}

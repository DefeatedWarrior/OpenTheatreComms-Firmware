#include "otc/esp_i2c.h"

#include <string.h>

#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define MAX_DEVICES 12
#define XFER_TIMEOUT_MS 50

/* ESP-IDF addresses a device through a handle, the drivers by address: keep one handle per
 * address seen, created the first time it is used. */
static struct {
    i2c_master_bus_handle_t bus;
    uint32_t hz;
    SemaphoreHandle_t lock;
    struct {
        uint8_t addr;
        i2c_master_dev_handle_t handle;
    } dev[MAX_DEVICES];
    int devices;
} s;

static i2c_master_dev_handle_t device(uint8_t addr)
{
    i2c_master_dev_handle_t handle = NULL;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    for (int i = 0; i < s.devices; i++) {
        if (s.dev[i].addr == addr) {
            handle = s.dev[i].handle;
        }
    }
    if (handle == NULL && s.devices < MAX_DEVICES) {
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addr,
            .scl_speed_hz = s.hz,
        };
        if (i2c_master_bus_add_device(s.bus, &cfg, &handle) == ESP_OK) {
            s.dev[s.devices].addr = addr;
            s.dev[s.devices].handle = handle;
            s.devices++;
        } else {
            handle = NULL;
        }
    }
    xSemaphoreGive(s.lock);
    return handle;
}

static int xfer(void *ctx, uint8_t addr, const uint8_t *w, size_t wlen, uint8_t *r, size_t rlen)
{
    (void)ctx;
    esp_err_t err;
    if (wlen == 0 && rlen == 0) {
        err = i2c_master_probe(s.bus, addr, XFER_TIMEOUT_MS);
    } else {
        i2c_master_dev_handle_t dev = device(addr);
        if (dev == NULL) {
            return OTC_ERR_BUS;
        }
        if (rlen == 0) {
            err = i2c_master_transmit(dev, w, wlen, XFER_TIMEOUT_MS);
        } else if (wlen == 0) {
            err = i2c_master_receive(dev, r, rlen, XFER_TIMEOUT_MS);
        } else {
            err = i2c_master_transmit_receive(dev, w, wlen, r, rlen, XFER_TIMEOUT_MS);
        }
    }
    if (err != ESP_OK) {
        /* The IDF driver can leave stray bytes in the buffer when a chip does not answer
         * (seen on a bare board: the address came back as the "value"). Never hand those on. */
        if (r != NULL && rlen > 0) {
            memset(r, 0, rlen);
        }
        return OTC_ERR_BUS;
    }
    return OTC_OK;
}

esp_err_t otc_esp_i2c_init(otc_i2c_t *bus, const otc_esp_i2c_config_t *cfg)
{
    if (s.bus != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s.lock = xSemaphoreCreateMutex();
    if (s.lock == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = -1,
        .sda_io_num = cfg->sda_gpio,
        .scl_io_num = cfg->scl_gpio,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = cfg->internal_pullups,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s.bus);
    if (err != ESP_OK) {
        return err;
    }
    s.hz = cfg->hz;
    bus->xfer = xfer;
    bus->ctx = NULL;
    return ESP_OK;
}

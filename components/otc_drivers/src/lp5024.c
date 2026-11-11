#include "otc/drv/lp5024.h"

#define REG_CONFIG0 0x00
#define REG_CONFIG1 0x01
#define REG_LED0_BRIGHTNESS 0x07
#define REG_OUT0_COLOR 0x0F
#define REG_RESET 0x27

#define CONFIG0_CHIP_EN 0x40
#define CONFIG1_GLOBAL_OFF 0x01

int otc_lp5024_init(otc_lp5024_t *dev, const otc_i2c_t *bus, uint8_t addr)
{
    dev->bus = bus;
    dev->addr = addr;
    /* Reset every register to its default (which leaves the chip in standby), then enable. */
    int err = otc_i2c_write_reg(bus, addr, REG_RESET, 0xFF);
    if (err == OTC_OK) {
        err = otc_i2c_write_reg(bus, addr, REG_CONFIG0, CONFIG0_CHIP_EN);
    }
    uint8_t cfg[2] = {0, 0};
    if (err == OTC_OK) {
        err = otc_i2c_read_regs(bus, addr, REG_CONFIG0, cfg, 2);
    }
    if (err != OTC_OK) {
        return err;
    }
    /* Defaults: logarithmic scale, power save, auto-increment and dithering on; the lower
     * current range (which the 15k resistor on the board sets to 4.9 mA). */
    if (cfg[0] != CONFIG0_CHIP_EN || cfg[1] != OTC_LP5024_CONFIG1_DEFAULT) {
        return OTC_ERR_ID;
    }
    return OTC_OK;
}

int otc_lp5024_set_rgb(otc_lp5024_t *dev, uint8_t led, uint8_t r, uint8_t g, uint8_t b)
{
    if (led >= OTC_LP5024_LEDS) {
        return OTC_ERR_ARG;
    }
    const uint8_t w[4] = {(uint8_t)(REG_OUT0_COLOR + 3u * led), r, g, b};
    return otc_i2c_xfer(dev->bus, dev->addr, w, sizeof w, NULL, 0);
}

int otc_lp5024_set_brightness(otc_lp5024_t *dev, uint8_t led, uint8_t brightness)
{
    if (led >= OTC_LP5024_LEDS) {
        return OTC_ERR_ARG;
    }
    return otc_i2c_write_reg(dev->bus, dev->addr, (uint8_t)(REG_LED0_BRIGHTNESS + led), brightness);
}

int otc_lp5024_all_off(otc_lp5024_t *dev, int off)
{
    return otc_i2c_write_reg(dev->bus, dev->addr, REG_CONFIG1,
                             (uint8_t)(OTC_LP5024_CONFIG1_DEFAULT | (off ? CONFIG1_GLOBAL_OFF : 0)));
}

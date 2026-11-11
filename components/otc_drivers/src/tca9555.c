#include "otc/drv/tca9555.h"

/* Registers come in pairs, port 0 then port 1; a two-byte access covers both. */
#define REG_INPUT 0x00
#define REG_OUTPUT 0x02
#define REG_CONFIG 0x06 /* 1 = input (power-up default), 0 = output */

static int read16(otc_tca9555_t *dev, uint8_t reg, uint16_t *v)
{
    uint8_t b[2];
    int err = otc_i2c_read_regs(dev->bus, dev->addr, reg, b, 2);
    if (err == OTC_OK) {
        *v = (uint16_t)(b[0] | ((uint16_t)b[1] << 8));
    }
    return err;
}

static int write16(otc_tca9555_t *dev, uint8_t reg, uint16_t v)
{
    const uint8_t w[3] = {reg, (uint8_t)(v & 0xffu), (uint8_t)(v >> 8)};
    return otc_i2c_xfer(dev->bus, dev->addr, w, 3, NULL, 0);
}

int otc_tca9555_init(otc_tca9555_t *dev, const otc_i2c_t *bus, uint8_t addr)
{
    dev->bus = bus;
    dev->addr = addr;
    uint16_t config;
    int err = read16(dev, REG_OUTPUT, &dev->out);
    if (err == OTC_OK) {
        err = read16(dev, REG_CONFIG, &config);
    }
    if (err == OTC_OK) {
        dev->outputs = (uint16_t)~config;
    }
    return err;
}

int otc_tca9555_read(otc_tca9555_t *dev, uint16_t *pins)
{
    return read16(dev, REG_INPUT, pins);
}

int otc_tca9555_set_output(otc_tca9555_t *dev, uint8_t pin, int level)
{
    if (pin > 15u) {
        return OTC_ERR_ARG;
    }
    uint16_t bit = (uint16_t)(1u << pin);
    uint16_t out = level ? (uint16_t)(dev->out | bit) : (uint16_t)(dev->out & ~bit);
    int err = write16(dev, REG_OUTPUT, out);
    if (err != OTC_OK) {
        return err;
    }
    dev->out = out;
    if ((dev->outputs & bit) == 0u) {
        uint16_t outputs = (uint16_t)(dev->outputs | bit);
        err = write16(dev, REG_CONFIG, (uint16_t)~outputs);
        if (err == OTC_OK) {
            dev->outputs = outputs;
        }
    }
    return err;
}

int otc_tca9555_set_input(otc_tca9555_t *dev, uint8_t pin)
{
    if (pin > 15u) {
        return OTC_ERR_ARG;
    }
    uint16_t outputs = (uint16_t)(dev->outputs & ~(1u << pin));
    int err = write16(dev, REG_CONFIG, (uint16_t)~outputs);
    if (err == OTC_OK) {
        dev->outputs = outputs;
    }
    return err;
}

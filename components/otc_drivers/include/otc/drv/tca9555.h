/*
 * TI TCA9555 16-bit I2C IO expander (with internal 100k pull-ups on every pin).
 * Pins are numbered 0..15: P00..P07 are 0..7 and P10..P17 are 8..15.
 */
#ifndef OTC_DRV_TCA9555_H
#define OTC_DRV_TCA9555_H

#include "otc/drv/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_TCA9555_PIN(port, bit) ((uint8_t)((port) * 8 + (bit)))

typedef struct {
    const otc_i2c_t *bus;
    uint8_t addr;
    uint16_t out;     /* output latch, as last written or read back */
    uint16_t outputs; /* 1 = pin is an output */
} otc_tca9555_t;

/* Attach to the chip and read back its current latch and direction. Changes no pin. */
int otc_tca9555_init(otc_tca9555_t *dev, const otc_i2c_t *bus, uint8_t addr);

/* Read all 16 pins. Reading also releases the chip's interrupt line. */
int otc_tca9555_read(otc_tca9555_t *dev, uint16_t *pins);

/* Make a pin an output at the given level. The level is latched before the pin is switched
 * to output, so it never glitches to the wrong level. */
int otc_tca9555_set_output(otc_tca9555_t *dev, uint8_t pin, int level);

/* Make a pin an input (the power-up state). */
int otc_tca9555_set_input(otc_tca9555_t *dev, uint8_t pin);

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_TCA9555_H */

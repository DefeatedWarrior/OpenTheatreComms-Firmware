/*
 * TI LP5024 24-channel (eight RGB LED) constant-current driver.
 * Each LED has three 8-bit colour values and one 8-bit brightness that scales all three.
 */
#ifndef OTC_DRV_LP5024_H
#define OTC_DRV_LP5024_H

#include "otc/drv/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_LP5024_LEDS 8u
#define OTC_LP5024_BROADCAST_ADDR 0x3C /* every LP50xx also answers here */
#define OTC_LP5024_CONFIG1_DEFAULT 0x3C

typedef struct {
    const otc_i2c_t *bus;
    uint8_t addr;
} otc_lp5024_t;

/* Reset the chip to its defaults, check it answers like an LP5024 (it has no ID register, so
 * the check is the documented reset value of DEVICE_CONFIG1), and enable it with every LED
 * dark. The EN pin must already be high. */
int otc_lp5024_init(otc_lp5024_t *dev, const otc_i2c_t *bus, uint8_t addr);

/* Colour of one LED, 0..OTC_LP5024_LEDS-1. Outputs 3n, 3n+1, 3n+2 are red, green, blue. */
int otc_lp5024_set_rgb(otc_lp5024_t *dev, uint8_t led, uint8_t r, uint8_t g, uint8_t b);

/* Brightness of one LED. The chip maps it on a logarithmic (eye-linear) scale. */
int otc_lp5024_set_brightness(otc_lp5024_t *dev, uint8_t led, uint8_t brightness);

/* All LEDs dark, colours kept. */
int otc_lp5024_all_off(otc_lp5024_t *dev, int off);

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_LP5024_H */

/*
 * Analog Devices (Maxim) MAX17048 single-cell fuel gauge. Fixed I2C address 0x36.
 * The chip is powered from the cell, so it does not answer when no battery is fitted.
 */
#ifndef OTC_DRV_MAX17048_H
#define OTC_DRV_MAX17048_H

#include <stdbool.h>

#include "otc/drv/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_MAX17048_ADDR 0x36

typedef struct {
    const otc_i2c_t *bus;
    uint16_t version; /* 0x001x for the MAX17048 */
} otc_max17048_t;

typedef struct {
    uint16_t cell_mv;         /* cell voltage */
    uint16_t soc_tenths;      /* state of charge in 0.1 %, can read slightly over 1000 */
    int16_t rate_tenths_per_h; /* charge (+) or discharge (-) rate in 0.1 % per hour */
    bool alert;               /* the ALRT pin is being held low */
} otc_max17048_reading_t;

/* Attach and check the version register. */
int otc_max17048_init(otc_max17048_t *dev, const otc_i2c_t *bus);

int otc_max17048_read(otc_max17048_t *dev, otc_max17048_reading_t *out);

/* Pull ALRT low when the charge falls below `percent` (1..32). */
int otc_max17048_set_low_alert(otc_max17048_t *dev, uint8_t percent);

/* Release the ALRT pin after an alert has been handled. */
int otc_max17048_clear_alert(otc_max17048_t *dev);

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_MAX17048_H */

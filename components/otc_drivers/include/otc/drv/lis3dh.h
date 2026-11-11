/* ST LIS3DH three-axis accelerometer on I2C (address 0x18 with SA0 low, 0x19 with SA0 high). */
#ifndef OTC_DRV_LIS3DH_H
#define OTC_DRV_LIS3DH_H

#include "otc/drv/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_LIS3DH_WHO_AM_I 0x33

typedef struct {
    const otc_i2c_t *bus;
    uint8_t addr;
    uint8_t who_am_i; /* what the chip answered, for the bring-up report */
} otc_lis3dh_t;

/* Check the ID and start measuring: 100 Hz, +/-2 g, high resolution. */
int otc_lis3dh_init(otc_lis3dh_t *dev, const otc_i2c_t *bus, uint8_t addr);

/* Acceleration on X, Y, Z in thousandths of g. A pack lying still reads about 1000 in total. */
int otc_lis3dh_read_mg(otc_lis3dh_t *dev, int16_t mg[3]);

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_LIS3DH_H */

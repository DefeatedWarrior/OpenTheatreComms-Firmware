#include "otc/drv/lis3dh.h"

#define REG_WHO_AM_I 0x0F
#define REG_CTRL1 0x20
#define REG_CTRL4 0x23
#define REG_OUT_X_L 0x28
#define AUTO_INCREMENT 0x80 /* set in the register address to read several in a row */

#define CTRL1_100HZ_XYZ 0x57 /* ODR 100 Hz, normal power, X, Y and Z on */
#define CTRL4_BDU_HR_2G 0x88 /* block data update, high resolution (12 bit), +/-2 g */

int otc_lis3dh_init(otc_lis3dh_t *dev, const otc_i2c_t *bus, uint8_t addr)
{
    dev->bus = bus;
    dev->addr = addr;
    dev->who_am_i = 0;
    int err = otc_i2c_read_regs(bus, addr, REG_WHO_AM_I, &dev->who_am_i, 1);
    if (err != OTC_OK) {
        return err;
    }
    if (dev->who_am_i != OTC_LIS3DH_WHO_AM_I) {
        return OTC_ERR_ID;
    }
    err = otc_i2c_write_reg(bus, addr, REG_CTRL1, CTRL1_100HZ_XYZ);
    if (err == OTC_OK) {
        err = otc_i2c_write_reg(bus, addr, REG_CTRL4, CTRL4_BDU_HR_2G);
    }
    return err;
}

int otc_lis3dh_read_mg(otc_lis3dh_t *dev, int16_t mg[3])
{
    uint8_t b[6];
    int err = otc_i2c_read_regs(dev->bus, dev->addr, REG_OUT_X_L | AUTO_INCREMENT, b, sizeof b);
    if (err != OTC_OK) {
        return err;
    }
    for (int i = 0; i < 3; i++) {
        /* 12-bit value, left-justified in 16 bits; 1 mg per count at +/-2 g. */
        int16_t raw = (int16_t)(uint16_t)(b[2 * i] | ((uint16_t)b[2 * i + 1] << 8));
        mg[i] = (int16_t)(raw / 16);
    }
    return OTC_OK;
}

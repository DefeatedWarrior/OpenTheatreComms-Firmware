#include "otc/drv/max17048.h"

/* 16-bit registers, most significant byte first. */
#define REG_VCELL 0x02   /* 78.125 uV per count */
#define REG_SOC 0x04     /* 1/256 % per count */
#define REG_VERSION 0x08
#define REG_CONFIG 0x0C  /* RCOMP in the high byte; SLEEP, ALSC, ALRT, ATHD[4:0] in the low */
#define REG_CRATE 0x16   /* 0.208 % per hour per count, signed */
#define REG_STATUS 0x1A

#define CONFIG_ALRT 0x0020u
#define CONFIG_ATHD_MASK 0x001Fu

static int read16(otc_max17048_t *dev, uint8_t reg, uint16_t *v)
{
    uint8_t b[2];
    int err = otc_i2c_read_regs(dev->bus, OTC_MAX17048_ADDR, reg, b, 2);
    if (err == OTC_OK) {
        *v = (uint16_t)(((uint16_t)b[0] << 8) | b[1]);
    }
    return err;
}

static int write16(otc_max17048_t *dev, uint8_t reg, uint16_t v)
{
    const uint8_t w[3] = {reg, (uint8_t)(v >> 8), (uint8_t)(v & 0xffu)};
    return otc_i2c_xfer(dev->bus, OTC_MAX17048_ADDR, w, 3, NULL, 0);
}

int otc_max17048_init(otc_max17048_t *dev, const otc_i2c_t *bus)
{
    dev->bus = bus;
    int err = read16(dev, REG_VERSION, &dev->version);
    if (err != OTC_OK) {
        return err;
    }
    return (dev->version & 0xFFF0u) == 0x0010u ? OTC_OK : OTC_ERR_ID;
}

int otc_max17048_read(otc_max17048_t *dev, otc_max17048_reading_t *out)
{
    uint16_t vcell, soc, crate, config;
    int err = read16(dev, REG_VCELL, &vcell);
    if (err == OTC_OK) {
        err = read16(dev, REG_SOC, &soc);
    }
    if (err == OTC_OK) {
        err = read16(dev, REG_CRATE, &crate);
    }
    if (err == OTC_OK) {
        err = read16(dev, REG_CONFIG, &config);
    }
    if (err != OTC_OK) {
        return err;
    }
    out->cell_mv = (uint16_t)(((uint32_t)vcell * 625u + 4000u) / 8000u); /* x 78.125 uV */
    out->soc_tenths = (uint16_t)(((uint32_t)soc * 10u + 128u) / 256u);
    out->rate_tenths_per_h = (int16_t)(((int32_t)(int16_t)crate * 208) / 100);
    out->alert = (config & CONFIG_ALRT) != 0u;
    return OTC_OK;
}

int otc_max17048_set_low_alert(otc_max17048_t *dev, uint8_t percent)
{
    if (percent < 1u || percent > 32u) {
        return OTC_ERR_ARG;
    }
    uint16_t config;
    int err = read16(dev, REG_CONFIG, &config);
    if (err != OTC_OK) {
        return err;
    }
    /* The field holds 32 minus the threshold. */
    config = (uint16_t)((config & ~CONFIG_ATHD_MASK) | (32u - percent));
    return write16(dev, REG_CONFIG, config);
}

int otc_max17048_clear_alert(otc_max17048_t *dev)
{
    uint16_t config;
    int err = read16(dev, REG_CONFIG, &config);
    if (err == OTC_OK) {
        err = write16(dev, REG_CONFIG, (uint16_t)(config & ~CONFIG_ALRT));
    }
    if (err == OTC_OK) {
        err = write16(dev, REG_STATUS, 0x0000); /* clear the latched cause flags too */
    }
    return err;
}

/*
 * The I2C bus as the chip drivers see it. The drivers have no ESP-IDF calls in them: the
 * firmware hands them a bus that talks to the hardware, the host tests hand them a fake one.
 */
#ifndef OTC_DRV_I2C_H
#define OTC_DRV_I2C_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Driver return codes. 0 is success. */
#define OTC_OK 0
#define OTC_ERR_BUS (-1) /* no acknowledge, bus error or timeout */
#define OTC_ERR_ID (-2)  /* a chip answered, but not the expected one */
#define OTC_ERR_ARG (-3) /* argument out of range */

typedef struct otc_i2c {
    /* One transaction with the device at 7-bit address `addr`: write wlen bytes, then (if
     * rlen > 0) a repeated start and read rlen bytes. wlen = rlen = 0 is a probe: address
     * only. Returns OTC_OK or OTC_ERR_BUS. */
    int (*xfer)(void *ctx, uint8_t addr, const uint8_t *w, size_t wlen, uint8_t *r, size_t rlen);
    void *ctx;
} otc_i2c_t;

static inline int otc_i2c_xfer(const otc_i2c_t *bus, uint8_t addr, const uint8_t *w, size_t wlen,
                               uint8_t *r, size_t rlen)
{
    return bus->xfer(bus->ctx, addr, w, wlen, r, rlen);
}

/* True if a device acknowledges the address. */
static inline int otc_i2c_probe(const otc_i2c_t *bus, uint8_t addr)
{
    return otc_i2c_xfer(bus, addr, NULL, 0, NULL, 0) == OTC_OK;
}

static inline int otc_i2c_write_reg(const otc_i2c_t *bus, uint8_t addr, uint8_t reg, uint8_t value)
{
    const uint8_t w[2] = {reg, value};
    return otc_i2c_xfer(bus, addr, w, 2, NULL, 0);
}

static inline int otc_i2c_read_regs(const otc_i2c_t *bus, uint8_t addr, uint8_t reg, uint8_t *out,
                                    size_t len)
{
    return otc_i2c_xfer(bus, addr, &reg, 1, out, len);
}

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_I2C_H */

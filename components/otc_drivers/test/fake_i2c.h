/*
 * A pretend I2C bus for the driver tests. It holds up to four pretend chips, each a table of
 * 256 byte registers with a register pointer, which is how all the real chips here behave:
 *
 *   write [reg, data...]  sets the pointer to reg and stores the data from there on
 *   read                  returns bytes from the pointer on
 *
 * Every write is also logged, so tests can check the exact bytes a driver sent.
 */
#ifndef FAKE_I2C_H
#define FAKE_I2C_H

#include <stdbool.h>
#include <string.h>

#include "otc/drv/i2c.h"

#define FAKE_MAX_CHIPS 4
#define FAKE_LOG_BYTES 4096

typedef struct {
    uint8_t addr;
    uint8_t reg[256];
    uint8_t pointer;
    /* LIS3DH style: the pointer only advances if bit 7 of the register address was set, and
     * the top bit is not part of the address. */
    bool autoinc_needs_bit7;
    bool advancing;
    /* SH1106 style: no register pointer at all, writes are just logged. */
    bool stream_only;
    /* NAU88C22 style: 9-bit registers. A write is [register << 1 | bit 8][bits 7..0]; a read
     * is a one-byte write of [register << 1], then two bytes back: [bit 8][bits 7..0]. */
    bool nine_bit;
    uint16_t wide[128];
} fake_chip_t;

typedef struct {
    fake_chip_t chip[FAKE_MAX_CHIPS];
    int chips;
    bool fail_all;       /* every transaction fails: a dead bus */
    int fail_after;      /* if > 0, the Nth transaction from now and all later ones fail */
    int transactions;
    uint8_t log[FAKE_LOG_BYTES]; /* each write: [addr][len][bytes...] */
    size_t log_len;
} fake_bus_t;

static inline fake_chip_t *fake_find(fake_bus_t *b, uint8_t addr)
{
    for (int i = 0; i < b->chips; i++) {
        if (b->chip[i].addr == addr) {
            return &b->chip[i];
        }
    }
    return NULL;
}

static inline int fake_xfer(void *ctx, uint8_t addr, const uint8_t *w, size_t wlen, uint8_t *r,
                            size_t rlen)
{
    fake_bus_t *b = ctx;
    b->transactions++;
    if (b->fail_all || (b->fail_after > 0 && --b->fail_after == 0 && (b->fail_all = true))) {
        return OTC_ERR_BUS;
    }
    fake_chip_t *c = fake_find(b, addr);
    if (c == NULL) {
        return OTC_ERR_BUS; /* nobody acknowledges */
    }
    if (wlen > 0) {
        if (b->log_len + 2 + wlen <= FAKE_LOG_BYTES && wlen <= 255) {
            b->log[b->log_len++] = addr;
            b->log[b->log_len++] = (uint8_t)wlen;
            memcpy(b->log + b->log_len, w, wlen);
            b->log_len += wlen;
        }
        if (c->nine_bit) {
            c->pointer = (uint8_t)(w[0] >> 1);
            if (wlen == 2) {
                c->wide[c->pointer] = (uint16_t)(((w[0] & 1u) << 8) | w[1]);
            }
            for (size_t i = 0; i < rlen; i++) {
                uint16_t v = c->wide[(c->pointer + i / 2) & 0x7F];
                r[i] = (i & 1) ? (uint8_t)(v & 0xFF) : (uint8_t)(v >> 8);
            }
            return OTC_OK;
        }
        if (!c->stream_only) {
            c->advancing = !c->autoinc_needs_bit7 || (w[0] & 0x80) != 0;
            c->pointer = c->autoinc_needs_bit7 ? (uint8_t)(w[0] & 0x7F) : w[0];
            for (size_t i = 1; i < wlen; i++) {
                c->reg[c->pointer] = w[i];
                if (c->advancing) {
                    c->pointer++;
                }
            }
        }
    }
    for (size_t i = 0; i < rlen; i++) {
        r[i] = c->stream_only ? 0 : c->reg[c->pointer];
        if (c->advancing) {
            c->pointer++;
        }
    }
    return OTC_OK;
}

static inline fake_chip_t *fake_add(fake_bus_t *b, uint8_t addr)
{
    fake_chip_t *c = &b->chip[b->chips++];
    memset(c, 0, sizeof *c);
    c->addr = addr;
    c->advancing = true;
    return c;
}

static inline otc_i2c_t fake_bus(fake_bus_t *b)
{
    memset(b, 0, sizeof *b);
    return (otc_i2c_t){.xfer = fake_xfer, .ctx = b};
}

/* The nth logged write (0 = first). Returns its bytes and sets *len, or NULL if there is none. */
static inline const uint8_t *fake_write(const fake_bus_t *b, int n, uint8_t *addr, size_t *len)
{
    size_t at = 0;
    while (at + 2 <= b->log_len) {
        if (n-- == 0) {
            *addr = b->log[at];
            *len = b->log[at + 1];
            return &b->log[at + 2];
        }
        at += 2u + b->log[at + 1];
    }
    return NULL;
}

#endif /* FAKE_I2C_H */

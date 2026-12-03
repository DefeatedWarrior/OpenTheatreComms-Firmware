#include "otc/drv/sh1106.h"

#include <string.h>

#define CTRL_COMMANDS 0x00 /* the bytes that follow are commands */
#define CTRL_DATA 0x40     /* the bytes that follow are display data */
#define RAM_COLUMNS 132u

static int commands(otc_sh1106_t *dev, const uint8_t *cmds, size_t n)
{
    uint8_t w[1 + 32];
    if (n > sizeof w - 1u) {
        return OTC_ERR_ARG;
    }
    w[0] = CTRL_COMMANDS;
    memcpy(w + 1, cmds, n);
    return otc_i2c_xfer(dev->bus, dev->cfg.addr, w, n + 1u, NULL, 0);
}

/* Write `len` bytes of one page (a band of 8 rows) starting at RAM column `col`. */
static int write_page(otc_sh1106_t *dev, uint8_t page, uint8_t col, const uint8_t *data, size_t len)
{
    const uint8_t at[3] = {(uint8_t)(0xB0u | page), (uint8_t)(col & 0x0Fu),
                           (uint8_t)(0x10u | (col >> 4))};
    int err = commands(dev, at, sizeof at);
    if (err != OTC_OK) {
        return err;
    }
    uint8_t w[1 + RAM_COLUMNS];
    w[0] = CTRL_DATA;
    memcpy(w + 1, data, len);
    return otc_i2c_xfer(dev->bus, dev->cfg.addr, w, len + 1u, NULL, 0);
}

int otc_sh1106_init(otc_sh1106_t *dev, const otc_i2c_t *bus, const otc_sh1106_config_t *cfg)
{
    if (cfg->col_offset + OTC_FB_WIDTH > RAM_COLUMNS) {
        return OTC_ERR_ARG;
    }
    dev->bus = bus;
    dev->cfg = *cfg;
    const uint8_t init[] = {
        0xAE,       /* display off while configuring */
        0xD5, 0x80, /* clock: default divide and frequency */
        0xA8, 0x3F, /* 64 rows */
        0xD3, 0x00, /* no vertical offset */
        0x40,       /* start at row 0 */
        0xAD, 0x8B, /* internal charge pump on */
        0x32,       /* pump voltage 8.0 V (the reset value) */
        /* The same for SSD1306/SSD1309 controllers, which many "SH1106" panels really carry.
         * An SH1106 ignores 0x8D and reads 0x14 as a column address, set again before any
         * data. Being tried on the first beltpack, whose panel's pump did not start. */
        0x8D, 0x14,
        (uint8_t)(cfg->flip ? 0xA0 : 0xA1), /* column order */
        (uint8_t)(cfg->flip ? 0xC0 : 0xC8), /* row order */
        0xDA, 0x12, /* row wiring: alternating, as on every 128x64 panel */
        0x81, 0x80, /* contrast: mid */
        0xD9, 0x22, /* pre-charge: reset value */
        0xDB, 0x35, /* VCOM level: reset value */
        0xA4,       /* show memory contents */
        0xA6,       /* not inverted */
    };
    int err = commands(dev, init, sizeof init);
    /* Blank all 132 columns, including the ones outside the panel. */
    static const uint8_t zeros[RAM_COLUMNS] = {0};
    for (uint8_t page = 0; err == OTC_OK && page < OTC_FB_PAGES; page++) {
        err = write_page(dev, page, 0, zeros, RAM_COLUMNS);
    }
    if (err == OTC_OK) {
        err = otc_sh1106_power(dev, true);
    }
    return err;
}

int otc_sh1106_show(otc_sh1106_t *dev, const otc_fb_t *fb)
{
    int err = OTC_OK;
    for (uint8_t page = 0; err == OTC_OK && page < OTC_FB_PAGES; page++) {
        err = write_page(dev, page, dev->cfg.col_offset, &fb->px[page * OTC_FB_WIDTH], OTC_FB_WIDTH);
    }
    return err;
}

int otc_sh1106_set_contrast(otc_sh1106_t *dev, uint8_t contrast)
{
    const uint8_t c[2] = {0x81, contrast};
    return commands(dev, c, sizeof c);
}

int otc_sh1106_power(otc_sh1106_t *dev, bool on)
{
    const uint8_t c = on ? 0xAF : 0xAE;
    return commands(dev, &c, 1);
}

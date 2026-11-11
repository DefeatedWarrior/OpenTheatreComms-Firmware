/*
 * SH1106 128x64 monochrome OLED on I2C: the beltpack's bare panel (0x3D) and the base
 * station's module (0x3C). The controller has 132 columns of memory; a 128-column panel is
 * normally wired to the middle 128, which is the column offset of 2.
 */
#ifndef OTC_DRV_SH1106_H
#define OTC_DRV_SH1106_H

#include <stdbool.h>

#include "otc/drv/gfx.h"
#include "otc/drv/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t addr;
    uint8_t col_offset; /* normally 2 */
    bool flip;          /* rotate the picture 180 degrees */
} otc_sh1106_config_t;

typedef struct {
    const otc_i2c_t *bus;
    otc_sh1106_config_t cfg;
} otc_sh1106_t;

/* Configure the controller (internal charge pump on), blank its memory and switch the panel
 * on. Pulse the panel's reset line before calling this. */
int otc_sh1106_init(otc_sh1106_t *dev, const otc_i2c_t *bus, const otc_sh1106_config_t *cfg);

/* Send a whole picture to the panel. */
int otc_sh1106_show(otc_sh1106_t *dev, const otc_fb_t *fb);

int otc_sh1106_set_contrast(otc_sh1106_t *dev, uint8_t contrast);
int otc_sh1106_power(otc_sh1106_t *dev, bool on);

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_SH1106_H */

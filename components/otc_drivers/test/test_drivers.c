#include <string.h>

#include "fake_i2c.h"
#include "otc/drv/gfx.h"
#include "otc/drv/lis3dh.h"
#include "otc/drv/lp5024.h"
#include "otc/drv/max17048.h"
#include "otc/drv/nau88c22.h"
#include "otc/drv/sh1106.h"
#include "otc/drv/tca9555.h"
#include "otc_test.h"

static void test_probe(void)
{
    fake_bus_t fb;
    otc_i2c_t bus = fake_bus(&fb);
    fake_add(&fb, 0x21);
    CHECK(otc_i2c_probe(&bus, 0x21));
    CHECK(!otc_i2c_probe(&bus, 0x20));
    fb.fail_all = true;
    CHECK(!otc_i2c_probe(&bus, 0x21));
}

static void test_tca9555(void)
{
    fake_bus_t fb;
    otc_i2c_t bus = fake_bus(&fb);
    fake_chip_t *c = fake_add(&fb, 0x20);
    /* Power-up state: latch all ones, every pin an input. */
    c->reg[2] = c->reg[3] = 0xFF;
    c->reg[6] = c->reg[7] = 0xFF;

    otc_tca9555_t dev;
    CHECK_EQ(otc_tca9555_init(&dev, &bus, 0x20), OTC_OK);
    CHECK_EQ(dev.out, 0xFFFF);
    CHECK_EQ(dev.outputs, 0x0000);
    CHECK_EQ(fb.log_len, 0 + 2 * 3); /* init only set the register pointer twice, wrote nothing */

    /* Pins: P00..P07 are bits 0..7 (register 0), P10..P17 are bits 8..15 (register 1). */
    c->reg[0] = 0xF5; /* P01 and P03 low */
    c->reg[1] = 0x7F; /* P17 low */
    uint16_t pins;
    CHECK_EQ(otc_tca9555_read(&dev, &pins), OTC_OK);
    CHECK_EQ(pins, 0x7FF5);
    CHECK_EQ(OTC_TCA9555_PIN(1, 7), 15);

    /* Drive P04 low (the OLED reset line): the latch is written before the direction. */
    size_t before = fb.log_len;
    CHECK_EQ(otc_tca9555_set_output(&dev, OTC_TCA9555_PIN(0, 4), 0), OTC_OK);
    CHECK_EQ(c->reg[2], 0xEF);
    CHECK_EQ(c->reg[6], 0xEF);
    CHECK_EQ(c->reg[7], 0xFF);
    CHECK_EQ(fb.log[before + 2], 0x02); /* first write went to the output register */
    CHECK_EQ(fb.log[before + 2 + 3 + 2], 0x06); /* then the configuration register */
    /* Raising it again touches only the latch. */
    before = fb.log_len;
    CHECK_EQ(otc_tca9555_set_output(&dev, OTC_TCA9555_PIN(0, 4), 1), OTC_OK);
    CHECK_EQ(c->reg[2], 0xFF);
    CHECK_EQ(fb.log_len, before + 5);
    /* A pin on port 1. */
    CHECK_EQ(otc_tca9555_set_output(&dev, OTC_TCA9555_PIN(1, 2), 0), OTC_OK);
    CHECK_EQ(c->reg[3], 0xFB);
    CHECK_EQ(c->reg[7], 0xFB);
    CHECK_EQ(otc_tca9555_set_input(&dev, OTC_TCA9555_PIN(1, 2)), OTC_OK);
    CHECK_EQ(c->reg[7], 0xFF);
    CHECK_EQ(c->reg[6], 0xEF); /* P04 still an output */
    CHECK_EQ(otc_tca9555_set_output(&dev, 16, 0), OTC_ERR_ARG);

    /* A chip that was already configured (after a restart without power loss) is read back,
     * not assumed. */
    otc_tca9555_t again;
    CHECK_EQ(otc_tca9555_init(&again, &bus, 0x20), OTC_OK);
    CHECK_EQ(again.outputs, 0x0010);

    /* Missing chip and dead bus. */
    CHECK_EQ(otc_tca9555_init(&again, &bus, 0x21), OTC_ERR_BUS);
    fb.fail_all = true;
    CHECK_EQ(otc_tca9555_read(&dev, &pins), OTC_ERR_BUS);
    /* A failed write must not change what the driver believes the pin state is. */
    uint16_t out = dev.out;
    CHECK_EQ(otc_tca9555_set_output(&dev, 0, 0), OTC_ERR_BUS);
    CHECK_EQ(dev.out, out);
}

static void test_lp5024(void)
{
    fake_bus_t fb;
    otc_i2c_t bus = fake_bus(&fb);
    fake_chip_t *c = fake_add(&fb, 0x28);
    c->reg[1] = OTC_LP5024_CONFIG1_DEFAULT;

    otc_lp5024_t dev;
    CHECK_EQ(otc_lp5024_init(&dev, &bus, 0x28), OTC_OK);
    CHECK_EQ(c->reg[0x27], 0xFF); /* reset was written */
    CHECK_EQ(c->reg[0x00], 0x40); /* Chip_EN */
    uint8_t addr;
    size_t len;
    const uint8_t *w = fake_write(&fb, 0, &addr, &len);
    CHECK(w != NULL && w[0] == 0x27); /* reset comes first, enable after */

    /* LED 3 (talk key 3 on the beltpack) is outputs 9, 10, 11 = registers 0x18..0x1A. */
    CHECK_EQ(otc_lp5024_set_rgb(&dev, 3, 0x11, 0x22, 0x33), OTC_OK);
    CHECK_EQ(c->reg[0x18], 0x11);
    CHECK_EQ(c->reg[0x19], 0x22);
    CHECK_EQ(c->reg[0x1A], 0x33);
    CHECK_EQ(otc_lp5024_set_rgb(&dev, 0, 1, 2, 3), OTC_OK);
    CHECK_EQ(c->reg[0x0F], 1);
    CHECK_EQ(otc_lp5024_set_rgb(&dev, 7, 4, 5, 6), OTC_OK);
    CHECK_EQ(c->reg[0x26], 6);
    CHECK_EQ(otc_lp5024_set_rgb(&dev, 8, 0, 0, 0), OTC_ERR_ARG);
    CHECK_EQ(otc_lp5024_set_brightness(&dev, 5, 0x80), OTC_OK);
    CHECK_EQ(c->reg[0x0C], 0x80);
    CHECK_EQ(otc_lp5024_set_brightness(&dev, 8, 0), OTC_ERR_ARG);
    CHECK_EQ(otc_lp5024_all_off(&dev, 1), OTC_OK);
    CHECK_EQ(c->reg[0x01], 0x3D);
    CHECK_EQ(otc_lp5024_all_off(&dev, 0), OTC_OK);
    CHECK_EQ(c->reg[0x01], 0x3C);

    /* Something else at that address (or an LP5024 with a stuck data line) is reported as
     * the wrong chip, not as a pass. */
    c->reg[1] = 0x00;
    CHECK_EQ(otc_lp5024_init(&dev, &bus, 0x28), OTC_ERR_ID);
    CHECK_EQ(otc_lp5024_init(&dev, &bus, 0x29), OTC_ERR_BUS);
}

static void test_max17048(void)
{
    fake_bus_t fb;
    otc_i2c_t bus = fake_bus(&fb);
    fake_chip_t *c = fake_add(&fb, OTC_MAX17048_ADDR);
    c->reg[0x08] = 0x00;
    c->reg[0x09] = 0x12; /* version 0x0012 */
    /* 3.800 V = 48640 counts of 78.125 uV = 0xBE00. */
    c->reg[0x02] = 0xBE;
    c->reg[0x03] = 0x00;
    /* 57.5 % = 57 + 128/256. */
    c->reg[0x04] = 57;
    c->reg[0x05] = 128;
    /* -24 counts x 0.208 = -4.99 % per hour: discharging. */
    c->reg[0x16] = 0xFF;
    c->reg[0x17] = 0xE8;
    c->reg[0x0C] = 0x97;
    c->reg[0x0D] = 0x1C; /* reset value: alert at 4 % */

    otc_max17048_t dev;
    CHECK_EQ(otc_max17048_init(&dev, &bus), OTC_OK);
    CHECK_EQ(dev.version, 0x0012);
    otc_max17048_reading_t r;
    CHECK_EQ(otc_max17048_read(&dev, &r), OTC_OK);
    CHECK_EQ(r.cell_mv, 3800);
    CHECK_EQ(r.soc_tenths, 575);
    CHECK_EQ(r.rate_tenths_per_h, -49);
    CHECK(!r.alert);

    /* Full and empty ends of the range. */
    c->reg[0x02] = 0xD2;
    c->reg[0x03] = 0x00; /* 53760 counts = 4.200 V */
    c->reg[0x04] = 100;
    c->reg[0x05] = 0;
    CHECK_EQ(otc_max17048_read(&dev, &r), OTC_OK);
    CHECK_EQ(r.cell_mv, 4200);
    CHECK_EQ(r.soc_tenths, 1000);

    CHECK_EQ(otc_max17048_set_low_alert(&dev, 10), OTC_OK);
    CHECK_EQ(c->reg[0x0C], 0x97);      /* RCOMP untouched */
    CHECK_EQ(c->reg[0x0D], 32 - 10);   /* threshold field */
    CHECK_EQ(otc_max17048_set_low_alert(&dev, 0), OTC_ERR_ARG);
    CHECK_EQ(otc_max17048_set_low_alert(&dev, 33), OTC_ERR_ARG);

    c->reg[0x0D] |= 0x20; /* the chip raises the alert */
    CHECK_EQ(otc_max17048_read(&dev, &r), OTC_OK);
    CHECK(r.alert);
    CHECK_EQ(otc_max17048_clear_alert(&dev), OTC_OK);
    CHECK_EQ(c->reg[0x0D], 32 - 10);
    CHECK_EQ(otc_max17048_read(&dev, &r), OTC_OK);
    CHECK(!r.alert);

    c->reg[0x09] = 0x34; /* some other chip at 0x36 */
    CHECK_EQ(otc_max17048_init(&dev, &bus), OTC_ERR_ID);
    fb.chips = 0; /* no battery: the gauge is unpowered and silent */
    CHECK_EQ(otc_max17048_init(&dev, &bus), OTC_ERR_BUS);
}

static void test_lis3dh(void)
{
    fake_bus_t fb;
    otc_i2c_t bus = fake_bus(&fb);
    fake_chip_t *c = fake_add(&fb, 0x18);
    c->autoinc_needs_bit7 = true;
    c->reg[0x0F] = 0x33;

    otc_lis3dh_t dev;
    CHECK_EQ(otc_lis3dh_init(&dev, &bus, 0x18), OTC_OK);
    CHECK_EQ(dev.who_am_i, 0x33);
    CHECK_EQ(c->reg[0x20], 0x57);
    CHECK_EQ(c->reg[0x23], 0x88);

    /* Lying face up: X = +16 mg, Y = -32 mg, Z = +1000 mg. Values are 12-bit, left-justified. */
    const int16_t want[3] = {16, -32, 1000};
    for (int i = 0; i < 3; i++) {
        uint16_t raw = (uint16_t)(want[i] * 16);
        c->reg[0x28 + 2 * i] = (uint8_t)(raw & 0xFF);
        c->reg[0x29 + 2 * i] = (uint8_t)(raw >> 8);
    }
    int16_t mg[3];
    CHECK_EQ(otc_lis3dh_read_mg(&dev, mg), OTC_OK);
    /* If the driver forgot the auto-increment bit, all six bytes would be the first one. */
    CHECK_EQ(mg[0], 16);
    CHECK_EQ(mg[1], -32);
    CHECK_EQ(mg[2], 1000);

    c->reg[0x0F] = 0x32;
    CHECK_EQ(otc_lis3dh_init(&dev, &bus, 0x18), OTC_ERR_ID);
    CHECK_EQ(dev.who_am_i, 0x32); /* reported, so the bring-up log can show it */
    CHECK_EQ(otc_lis3dh_init(&dev, &bus, 0x19), OTC_ERR_BUS);
}

static void test_gfx(void)
{
    otc_fb_t fb;
    otc_fb_clear(&fb);
    otc_fb_pixel(&fb, 0, 0, true);
    otc_fb_pixel(&fb, 127, 63, true);
    otc_fb_pixel(&fb, 5, 9, true);
    CHECK_EQ(fb.px[0], 0x01);
    CHECK_EQ(fb.px[7 * 128 + 127], 0x80);
    CHECK_EQ(fb.px[1 * 128 + 5], 0x02);
    CHECK(otc_fb_get(&fb, 5, 9));
    CHECK(!otc_fb_get(&fb, 5, 10));
    otc_fb_pixel(&fb, 5, 9, false);
    CHECK(!otc_fb_get(&fb, 5, 9));
    /* Off-screen drawing is ignored rather than wrapping round or writing out of bounds. */
    otc_fb_pixel(&fb, -1, 0, true);
    otc_fb_pixel(&fb, 128, 0, true);
    otc_fb_pixel(&fb, 0, 64, true);
    otc_fb_fill(&fb, 120, 60, 50, 50, true);
    CHECK(otc_fb_get(&fb, 127, 63));
    CHECK(!otc_fb_get(&fb, 119, 60));

    otc_fb_clear(&fb);
    otc_fb_rect(&fb, 10, 10, 5, 4, true);
    int lit = 0;
    for (int y = 0; y < OTC_FB_HEIGHT; y++) {
        for (int x = 0; x < OTC_FB_WIDTH; x++) {
            lit += otc_fb_get(&fb, x, y);
        }
    }
    CHECK_EQ(lit, 14); /* outline of a 5x4 box */
    CHECK(!otc_fb_get(&fb, 12, 11));

    /* Text: 'T' is a top bar with a stem. */
    otc_fb_clear(&fb);
    CHECK_EQ(otc_fb_text(&fb, 0, 0, "T", 1, true), 6);
    for (int x = 0; x < 5; x++) {
        CHECK(otc_fb_get(&fb, x, 0));
    }
    for (int y = 0; y < 7; y++) {
        CHECK(otc_fb_get(&fb, 2, y));
    }
    CHECK(!otc_fb_get(&fb, 0, 1));
    CHECK(!otc_fb_get(&fb, 2, 7));
    CHECK_EQ(otc_fb_text(&fb, 0, 20, "AB", 2, true), 24);
    CHECK_EQ(otc_fb_text(&fb, 120, 56, "long text off the edge", 2, true), 120 + 22 * 12);
    CHECK(otc_font_glyph('\x01') == otc_font_glyph('?'));
    CHECK(otc_font_glyph('\x7f') == otc_font_glyph('?'));
}

static void test_sh1106(void)
{
    fake_bus_t fbus;
    otc_i2c_t bus = fake_bus(&fbus);
    fake_chip_t *c = fake_add(&fbus, 0x3D);
    c->stream_only = true;

    otc_sh1106_t dev;
    const otc_sh1106_config_t cfg = {.addr = 0x3D, .col_offset = 2, .flip = false};
    CHECK_EQ(otc_sh1106_init(&dev, &bus, &cfg), OTC_OK);

    uint8_t addr;
    size_t len;
    const uint8_t *w = fake_write(&fbus, 0, &addr, &len);
    CHECK(w != NULL);
    CHECK_EQ(addr, 0x3D);
    CHECK_EQ(w[0], 0x00); /* a command stream */
    CHECK_EQ(w[1], 0xAE); /* display off first */
    /* The charge pump must be switched on: the panel has no other high-voltage supply. */
    bool pump = false, pump_ssd = false;
    for (size_t i = 1; i + 1 < len; i++) {
        pump |= w[i] == 0xAD && w[i + 1] == 0x8B;
        pump_ssd |= w[i] == 0x8D && w[i + 1] == 0x14; /* and for SSD130x panels sold as SH1106 */
    }
    CHECK(pump);
    CHECK(pump_ssd);
    /* Then 8 pages of blanking across all 132 columns, then display on. */
    w = fake_write(&fbus, 1, &addr, &len);
    CHECK(w != NULL && len == 4 && w[1] == 0xB0 && w[2] == 0x00 && w[3] == 0x10);
    w = fake_write(&fbus, 2, &addr, &len);
    CHECK(w != NULL && len == 133 && w[0] == 0x40);
    w = fake_write(&fbus, 17, &addr, &len);
    CHECK(w != NULL && len == 2 && w[0] == 0x00 && w[1] == 0xAF);
    CHECK(fake_write(&fbus, 18, &addr, &len) == NULL);

    /* A picture goes out as 8 pages of 128 bytes starting at column 2. */
    otc_fb_t pic;
    otc_fb_clear(&pic);
    otc_fb_pixel(&pic, 0, 0, true);
    otc_fb_pixel(&pic, 127, 63, true);
    fbus.log_len = 0;
    CHECK_EQ(otc_sh1106_show(&dev, &pic), OTC_OK);
    w = fake_write(&fbus, 0, &addr, &len);
    CHECK(w != NULL && len == 4 && w[1] == 0xB0 && w[2] == 0x02 && w[3] == 0x10);
    w = fake_write(&fbus, 1, &addr, &len);
    CHECK(w != NULL && len == 129 && w[0] == 0x40 && w[1] == 0x01 && w[128] == 0x00);
    w = fake_write(&fbus, 14, &addr, &len);
    CHECK(w != NULL && w[1] == 0xB7);
    w = fake_write(&fbus, 15, &addr, &len);
    CHECK(w != NULL && len == 129 && w[128] == 0x80);

    /* Flipped: the other column and row order. */
    fbus.log_len = 0;
    const otc_sh1106_config_t flipped = {.addr = 0x3D, .col_offset = 2, .flip = true};
    CHECK_EQ(otc_sh1106_init(&dev, &bus, &flipped), OTC_OK);
    w = fake_write(&fbus, 0, &addr, &len);
    bool a0 = false, c0 = false;
    for (size_t i = 1; w != NULL && i < len; i++) {
        a0 |= w[i] == 0xA0;
        c0 |= w[i] == 0xC0;
    }
    CHECK(a0 && c0);

    const otc_sh1106_config_t bad = {.addr = 0x3D, .col_offset = 5};
    CHECK_EQ(otc_sh1106_init(&dev, &bus, &bad), OTC_ERR_ARG);
    /* A panel that stops answering part-way through is an error, not a silent success. */
    fbus.fail_after = 5;
    CHECK_EQ(otc_sh1106_init(&dev, &bus, &cfg), OTC_ERR_BUS);
}

static void test_nau88c22(void)
{
    fake_bus_t fb;
    otc_i2c_t bus = fake_bus(&fb);
    fake_chip_t *c = fake_add(&fb, OTC_NAU88C22_ADDR);
    c->nine_bit = true;
    c->wide[63] = 0x01A;
    c->wide[62] = 0x07F;
    /* Reset values the driver reads back and modifies. */
    c->wide[50] = 0x001;
    c->wide[51] = 0x001;
    for (int r = 52; r <= 55; r++) {
        c->wide[r] = 0x039;
    }

    otc_nau88c22_t dev;
    CHECK_EQ(otc_nau88c22_init(&dev, &bus), OTC_OK);
    CHECK_EQ(dev.device_id, 0x01A);
    CHECK_EQ(dev.revision, 0x07F);
    /* Reference charging through 80k with the tie-off and bias buffers on, nothing else. */
    CHECK_EQ(c->wide[1], 0x00D);
    CHECK_EQ(c->wide[49], 0x002); /* output boosts off: the speaker supply is 3.3 V */
    uint8_t addr;
    size_t len;
    const uint8_t *w = fake_write(&fb, 0, &addr, &len);
    CHECK(w != NULL && len == 2 && w[0] == 0x00); /* the first thing sent is a software reset */

    /* A 9-bit value: bit 8 travels in the address byte. */
    CHECK_EQ(otc_nau88c22_write_reg(&dev, 11, 0x1FF), OTC_OK);
    w = fake_write(&fb, 5, &addr, &len);
    uint16_t v;
    CHECK_EQ(otc_nau88c22_read_reg(&dev, 11, &v), OTC_OK);
    CHECK_EQ(v, 0x1FF);
    CHECK_EQ(otc_nau88c22_write_reg(&dev, 11, 0x200), OTC_ERR_ARG);
    CHECK_EQ(otc_nau88c22_write_reg(&dev, 128, 0), OTC_ERR_ARG);

    CHECK_EQ(otc_nau88c22_configure(&dev), OTC_OK);
    CHECK_EQ(c->wide[6], 0x000);  /* MCLK direct, slave: the reset value 0x140 would use the PLL */
    CHECK_EQ(c->wide[7], 0x006);  /* 16 kHz */
    CHECK_EQ(c->wide[4], 0x010);  /* 16-bit I2S */
    CHECK_EQ(c->wide[49], 0x042); /* left DAC also into the right mixer */
    CHECK_EQ(c->wide[50], 0x001);
    CHECK_EQ(c->wide[51], 0x000);

    /* Clock master from a clean 10 MHz: PLL at 98.304 MHz (R = 9.8304), / 4 / 6 = 4.096 MHz
     * = 256 x 16 kHz, BCLK / 8 = 512 kHz. */
    CHECK_EQ(otc_nau88c22_clock_master(&dev, 10000000u, 16000u), OTC_OK);
    CHECK_EQ(c->wide[36], 0x009);
    uint32_t k = ((uint32_t)c->wide[37] << 18) | ((uint32_t)c->wide[38] << 9) | c->wide[39];
    CHECK_EQ(k, 13931800u); /* 0.8304 x 2^24 = 13931800.2 */
    CHECK_EQ(c->wide[1] & 0x020, 0x020); /* PLL on */
    CHECK_EQ(c->wide[1] & 0x01F, 0x00D); /* nothing else in R1 touched */
    CHECK_EQ(c->wide[6], 0x1AD);         /* PLL, divide by 6, BCLK / 8, master */
    /* The datasheet's own example: 12 MHz to 12.288 MHz (48 kHz): R = 8.192, K = 0x3126E9. */
    CHECK_EQ(otc_nau88c22_clock_master(&dev, 12000000u, 48000u), OTC_OK);
    CHECK_EQ(c->wide[36], 0x008);
    k = ((uint32_t)c->wide[37] << 18) | ((uint32_t)c->wide[38] << 9) | c->wide[39];
    CHECK_EQ(k, 0x3126E9u);
    /* Out of the PLL's reach. */
    CHECK_EQ(otc_nau88c22_clock_master(&dev, 1000000u, 16000u), OTC_ERR_ARG);
    CHECK_EQ(otc_nau88c22_configure(&dev), OTC_OK); /* back to slave for the rest */
    CHECK_EQ(c->wide[43], 0x010); /* right speaker output inverted: bridged drive */
    CHECK_EQ(c->wide[54] & 0x40, 0x40); /* outputs start muted */
    CHECK_EQ(c->wide[2], 0x000);  /* and powered down */

    /* XLR headset: left mic input, left ADC, speaker outputs, no mic bias. */
    CHECK_EQ(otc_nau88c22_select_headset(&dev, OTC_HEADSET_XLR), OTC_OK);
    CHECK_EQ(c->wide[44], 0x003);
    CHECK_EQ(c->wide[2], 0x015);
    CHECK_EQ(c->wide[3], 0x06D);
    CHECK_EQ(c->wide[1], 0x00D);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, 44), OTC_OK); /* 24 dB + the 20 dB boost */
    CHECK_EQ(c->wide[47], 0x100);
    CHECK_EQ(c->wide[45], 0x100 | 0x30);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, 0), OTC_OK);
    CHECK_EQ(c->wide[47], 0x000);
    CHECK_EQ(c->wide[45], 0x100 | 0x10);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, -12), OTC_OK);
    CHECK_EQ(c->wide[45], 0x100 | 0x00);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, 35), OTC_OK);
    CHECK_EQ(c->wide[45], 0x100 | 0x3F); /* 35.25 dB is the top of the amplifier */
    CHECK_EQ(c->wide[47], 0x000);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, 55), OTC_OK);
    CHECK_EQ(c->wide[45], 0x100 | 0x3F);
    CHECK_EQ(c->wide[47], 0x100);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, 56), OTC_ERR_ARG);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, -13), OTC_ERR_ARG);

    CHECK_EQ(otc_nau88c22_set_volume(&dev, -10), OTC_OK);
    CHECK_EQ(c->wide[54], 0x039 - 10);         /* unmuted */
    CHECK_EQ(c->wide[55], 0x100 | (0x039 - 10)); /* update bit on the second of the pair */
    CHECK_EQ(c->wide[52] & 0x40, 0x40);        /* headphones untouched and still muted */
    CHECK_EQ(otc_nau88c22_set_volume(&dev, 6), OTC_OK);
    CHECK_EQ(c->wide[54], 0x03F);
    CHECK_EQ(otc_nau88c22_set_volume(&dev, -57), OTC_OK);
    CHECK_EQ(c->wide[54], 0x000);
    CHECK_EQ(otc_nau88c22_set_volume(&dev, 7), OTC_ERR_ARG);
    CHECK_EQ(otc_nau88c22_set_volume(&dev, -58), OTC_ERR_ARG);
    CHECK_EQ(otc_nau88c22_set_volume(&dev, -20), OTC_OK);
    CHECK_EQ(otc_nau88c22_mute(&dev, true), OTC_OK);
    CHECK_EQ(c->wide[54], 0x040 | (0x039 - 20)); /* muted, volume remembered */
    CHECK_EQ(otc_nau88c22_mute(&dev, false), OTC_OK);
    CHECK_EQ(c->wide[54], 0x039 - 20);

    /* Sidetone: the left mic's bypass path into the left mixer. */
    CHECK_EQ(otc_nau88c22_set_sidetone(&dev, 6), OTC_OK); /* level 6 = 0 dB = gain code 5 */
    CHECK_EQ(c->wide[50], 0x001 | 0x002 | (5 << 2));
    CHECK_EQ(c->wide[51], 0x000);
    CHECK_EQ(otc_nau88c22_set_sidetone(&dev, 1), OTC_OK); /* -15 dB */
    CHECK_EQ(c->wide[50], 0x001 | 0x002);
    CHECK_EQ(otc_nau88c22_set_sidetone(&dev, 9), OTC_ERR_ARG);

    /* 3.5 mm headset: right mic input with bias, right ADC, headphone outputs. Switching
     * mutes the outputs and moves the sidetone off the old side. */
    CHECK_EQ(otc_nau88c22_select_headset(&dev, OTC_HEADSET_JACK), OTC_OK);
    CHECK_EQ(c->wide[44], 0x030);
    CHECK_EQ(c->wide[2], 0x1AA);
    CHECK_EQ(c->wide[3], 0x00D);
    CHECK_EQ(c->wide[1], 0x01D); /* mic bias on */
    CHECK_EQ(c->wide[50], 0x001);
    CHECK_EQ(c->wide[54] & 0x40, 0x40);
    CHECK_EQ(otc_nau88c22_set_mic_gain(&dev, 30), OTC_OK);
    CHECK_EQ(c->wide[46], 0x100 | 0x38); /* 30 dB = 56 steps above -12 dB */
    CHECK_EQ(c->wide[48], 0x000);
    CHECK_EQ(otc_nau88c22_set_volume(&dev, 0), OTC_OK);
    CHECK_EQ(c->wide[52], 0x039);
    CHECK_EQ(c->wide[53], 0x139);
    CHECK_EQ(otc_nau88c22_set_sidetone(&dev, 8), OTC_OK);
    CHECK_EQ(c->wide[51], 0x002 | (7 << 2));
    CHECK_EQ(otc_nau88c22_set_sidetone(&dev, 0), OTC_OK);
    CHECK_EQ(c->wide[51], 0x000);

    /* Back to XLR: the bias must go off again (no DC on a dynamic mic). */
    CHECK_EQ(otc_nau88c22_select_headset(&dev, OTC_HEADSET_XLR), OTC_OK);
    CHECK_EQ(c->wide[1], 0x00D);
    /* Jack sense needs the bias on even with the XLR headset selected. */
    CHECK_EQ(otc_nau88c22_set_micbias(&dev, true), OTC_OK);
    CHECK_EQ(c->wide[1], 0x01D);

    c->wide[63] = 0x01B;
    CHECK_EQ(otc_nau88c22_init(&dev, &bus), OTC_ERR_ID);
    CHECK_EQ(dev.device_id, 0x01B);
    fb.fail_all = true;
    CHECK_EQ(otc_nau88c22_init(&dev, &bus), OTC_ERR_BUS);
    CHECK_EQ(otc_nau88c22_set_volume(&dev, 0), OTC_ERR_BUS);
}

int main(void)
{
    test_probe();
    test_nau88c22();
    test_tca9555();
    test_lp5024();
    test_max17048();
    test_lis3dh();
    test_gfx();
    test_sh1106();
    return TEST_RESULT();
}

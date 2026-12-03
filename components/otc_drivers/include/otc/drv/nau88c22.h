/*
 * Nuvoton NAU88C22 audio codec, as wired on the beltpack main board:
 *
 *   XLR-4 headset   dynamic mic on the left mic input, earpiece bridged across both speaker
 *                   outputs
 *   3.5 mm headset  electret mic on the right mic input (needs MICBIAS), earpieces on the
 *                   headphone outputs
 *
 * The ESP32 is the I2S master and supplies MCLK at 256 x the sample rate; the codec's PLL is
 * not used. Audio is mono: the ESP32 sends it in the left slot and the codec routes the left
 * DAC to both output mixers. The mic arrives in the left slot for the XLR headset and the
 * right slot for the 3.5 mm one.
 *
 * Registers are 9 bits wide. Register numbers below are the datasheet's (decimal).
 */
#ifndef OTC_DRV_NAU88C22_H
#define OTC_DRV_NAU88C22_H

#include <stdbool.h>

#include "otc/drv/i2c.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_NAU88C22_ADDR 0x1A
#define OTC_NAU88C22_DEVICE_ID 0x01A
#define OTC_NAU88C22_STARTUP_WAIT_MS 250

typedef enum {
    OTC_HEADSET_XLR = 0,
    OTC_HEADSET_JACK = 1, /* 3.5 mm */
} otc_headset_t;

typedef struct {
    const otc_i2c_t *bus;
    uint16_t device_id; /* register 63 as read, for the bring-up report */
    uint16_t revision;  /* register 62 */
    otc_headset_t headset;
} otc_nau88c22_t;

/* Reset the chip, check its ID, and start its reference charging slowly (which avoids a pop
 * in the earpiece). Wait OTC_NAU88C22_STARTUP_WAIT_MS before calling otc_nau88c22_configure. */
int otc_nau88c22_init(otc_nau88c22_t *dev, const otc_i2c_t *bus);

/* Set clocks, format (16-bit I2S, 16 kHz, slave) and the mono routing, with every output
 * muted and powered down. */
int otc_nau88c22_configure(otc_nau88c22_t *dev);

/* Make the chip the clock master: its PLL turns `mclk_hz` on the MCLK pin into exactly
 * 256 x `sample_rate` for its converters, and it drives BCLK (32 x the sample rate, for
 * 16-bit stereo) and FS itself; the processor's I2S must then be a slave. Call after
 * otc_nau88c22_configure, with MCLK running. A processor that can only make the audio clock
 * by a fractional division (the ESP32-S3) feeds its converters a jittery clock, which sounds
 * grainy; a whole-number division into this PLL does not. Returns OTC_ERR_ARG if no PLL
 * setting reaches that rate from `mclk_hz`. */
int otc_nau88c22_clock_master(otc_nau88c22_t *dev, uint32_t mclk_hz, uint32_t sample_rate);

/* Power the mic input and the outputs for one headset and power the other's down. Leaves
 * the outputs muted: set a volume to hear anything. */
int otc_nau88c22_select_headset(otc_nau88c22_t *dev, otc_headset_t headset);

/* Total mic gain for the selected headset, -12 to +55 dB. Above +35 dB the +20 dB boost
 * stage is switched in. The gain amplifier moves in 0.75 dB steps. */
int otc_nau88c22_set_mic_gain(otc_nau88c22_t *dev, int gain_db);

/* Earpiece volume for the selected headset, -57 to +6 dB in 1 dB steps. */
int otc_nau88c22_set_volume(otc_nau88c22_t *dev, int volume_db);
int otc_nau88c22_mute(otc_nau88c22_t *dev, bool mute);

/* Sidetone: the mic fed straight to the earpiece inside the codec, with no digital delay.
 * level 0 is off; 1 to 8 are -15 dB to +6 dB in 3 dB steps. With the XLR headset it reaches
 * one side of the bridged earpiece; with the 3.5 mm headset it reaches the right ear only. */
int otc_nau88c22_set_sidetone(otc_nau88c22_t *dev, int level);

/* Mic bias on or off, independent of the headset selection. The 3.5 mm jack sense reads the
 * bias voltage on the mic line, so it needs the bias on. */
int otc_nau88c22_set_micbias(otc_nau88c22_t *dev, bool on);

/* Raw register access, for the bring-up app and for experiments. */
int otc_nau88c22_read_reg(otc_nau88c22_t *dev, uint8_t reg, uint16_t *value);
int otc_nau88c22_write_reg(otc_nau88c22_t *dev, uint8_t reg, uint16_t value);

#ifdef __cplusplus
}
#endif

#endif /* OTC_DRV_NAU88C22_H */

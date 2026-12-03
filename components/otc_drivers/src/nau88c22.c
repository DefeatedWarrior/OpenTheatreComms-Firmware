#include "otc/drv/nau88c22.h"

/* Register numbers and bits, from the datasheet's register map (Rev 2.2). */
enum {
    R_RESET = 0,
    R_POWER1 = 1,
    R_POWER2 = 2,
    R_POWER3 = 3,
    R_AUDIO_INTERFACE = 4,
    R_CLOCK1 = 6,
    R_CLOCK2 = 7,
    R_DAC_CONTROL = 10,
    R_LEFT_DAC_VOLUME = 11,
    R_RIGHT_DAC_VOLUME = 12,
    R_ADC_CONTROL = 14,
    R_LEFT_ADC_VOLUME = 15,
    R_RIGHT_ADC_VOLUME = 16,
    R_PLL_N = 36,
    R_PLL_K1 = 37,
    R_PLL_K2 = 38,
    R_PLL_K3 = 39,
    R_RIGHT_SPEAKER_SUBMIX = 43,
    R_INPUT_CONTROL = 44,
    R_LEFT_PGA_GAIN = 45,
    R_RIGHT_PGA_GAIN = 46,
    R_LEFT_ADC_BOOST = 47,
    R_RIGHT_ADC_BOOST = 48,
    R_OUTPUT_CONTROL = 49,
    R_LEFT_MIXER = 50,
    R_RIGHT_MIXER = 51,
    R_LHP_VOLUME = 52,
    R_RHP_VOLUME = 53,
    R_LSPK_VOLUME = 54,
    R_RSPK_VOLUME = 55,
    R_REVISION = 62,
    R_DEVICE_ID = 63,
};

/* R1 power management 1 */
#define P1_REFIMP_80K 0x001u
#define P1_IOBUFEN 0x004u
#define P1_ABIASEN 0x008u
#define P1_MICBIASEN 0x010u
#define P1_PLLEN 0x020u
/* R2 power management 2 */
#define P2_LADCEN 0x001u
#define P2_RADCEN 0x002u
#define P2_LPGAEN 0x004u
#define P2_RPGAEN 0x008u
#define P2_LBSTEN 0x010u
#define P2_RBSTEN 0x020u
#define P2_LHPEN 0x080u
#define P2_RHPEN 0x100u
/* R3 power management 3 */
#define P3_LDACEN 0x001u
#define P3_LMIXEN 0x004u
#define P3_RMIXEN 0x008u
#define P3_RSPKEN 0x020u
#define P3_LSPKEN 0x040u
/* R44 input control */
#define IN_LMICP 0x001u
#define IN_LMICN 0x002u
#define IN_RMICP 0x010u
#define IN_RMICN 0x020u
/* R45/R46 PGA gain, R52..R55 output volume */
#define GAIN_UPDATE 0x100u
#define OUT_MUTE 0x040u
/* R47/R48 */
#define BOOST_20DB 0x100u
/* R50/R51 mixers */
#define MIX_DAC 0x001u
#define MIX_BYPASS 0x002u
#define MIX_BYPASS_GAIN_SHIFT 2
/* R49 output control */
#define OUT_TSEN 0x002u
#define OUT_LDACRMX 0x040u
/* R43 */
#define SUBMIX_RSUBBYP 0x010u

#define VOLUME_0DB 0x39 /* output volume code for 0 dB; 1 dB per step */
#define PGA_0DB 0x10    /* PGA gain code for 0 dB; 0.75 dB per step */

int otc_nau88c22_write_reg(otc_nau88c22_t *dev, uint8_t reg, uint16_t value)
{
    if (reg > 127u || value > 0x1FFu) {
        return OTC_ERR_ARG;
    }
    /* Seven address bits, then the nine data bits. */
    const uint8_t w[2] = {(uint8_t)((reg << 1) | (value >> 8)), (uint8_t)(value & 0xFFu)};
    return otc_i2c_xfer(dev->bus, OTC_NAU88C22_ADDR, w, 2, NULL, 0);
}

int otc_nau88c22_read_reg(otc_nau88c22_t *dev, uint8_t reg, uint16_t *value)
{
    if (reg > 127u) {
        return OTC_ERR_ARG;
    }
    const uint8_t w = (uint8_t)(reg << 1);
    uint8_t r[2];
    int err = otc_i2c_xfer(dev->bus, OTC_NAU88C22_ADDR, &w, 1, r, 2);
    if (err == OTC_OK) {
        *value = (uint16_t)(((uint16_t)(r[0] & 1u) << 8) | r[1]);
    }
    return err;
}

/* Write a list of register values, stopping at the first failure. */
typedef struct {
    uint8_t reg;
    uint16_t value;
} reg_value_t;

static int write_all(otc_nau88c22_t *dev, const reg_value_t *list, int n)
{
    int err = OTC_OK;
    for (int i = 0; err == OTC_OK && i < n; i++) {
        err = otc_nau88c22_write_reg(dev, list[i].reg, list[i].value);
    }
    return err;
}

/* Change some bits of a register, leaving the rest. */
static int update(otc_nau88c22_t *dev, uint8_t reg, uint16_t mask, uint16_t bits)
{
    uint16_t v;
    int err = otc_nau88c22_read_reg(dev, reg, &v);
    if (err == OTC_OK) {
        err = otc_nau88c22_write_reg(dev, reg, (uint16_t)((v & ~mask) | (bits & mask)));
    }
    return err;
}

int otc_nau88c22_init(otc_nau88c22_t *dev, const otc_i2c_t *bus)
{
    dev->bus = bus;
    dev->device_id = 0;
    dev->revision = 0;
    dev->headset = OTC_HEADSET_XLR;
    int err = otc_nau88c22_write_reg(dev, R_RESET, 0);
    if (err == OTC_OK) {
        err = otc_nau88c22_read_reg(dev, R_DEVICE_ID, &dev->device_id);
    }
    if (err == OTC_OK) {
        err = otc_nau88c22_read_reg(dev, R_REVISION, &dev->revision);
    }
    if (err != OTC_OK) {
        return err;
    }
    if (dev->device_id != OTC_NAU88C22_DEVICE_ID) {
        return OTC_ERR_ID;
    }
    /* The datasheet's power-up procedure for a 3.3 V speaker supply: output boosts off,
     * tie-off buffers on, then charge the reference through its 80k resistors. */
    const reg_value_t start[] = {
        {R_OUTPUT_CONTROL, OUT_TSEN},
        {R_POWER1, P1_IOBUFEN},
        {R_POWER1, P1_IOBUFEN | P1_ABIASEN | P1_REFIMP_80K},
    };
    return write_all(dev, start, sizeof start / sizeof start[0]);
}

int otc_nau88c22_configure(otc_nau88c22_t *dev)
{
    const reg_value_t setup[] = {
        {R_CLOCK1, 0x000},          /* MCLK pin used directly (256 x fs), codec is the slave */
        {R_CLOCK2, 0x006},          /* filters scaled for 16 kHz */
        {R_AUDIO_INTERFACE, 0x010}, /* I2S format, 16-bit words */
        {R_DAC_CONTROL, 0x008},     /* 128 x oversampling */
        {R_ADC_CONTROL, 0x108},     /* high-pass filter on, 128 x oversampling */
        {R_LEFT_DAC_VOLUME, 0x1FF}, /* 0 dB */
        {R_RIGHT_DAC_VOLUME, 0x1FF},
        {R_LEFT_ADC_VOLUME, 0x1FF},
        {R_RIGHT_ADC_VOLUME, 0x1FF},
        /* Mono: the left DAC feeds both mixers. */
        {R_OUTPUT_CONTROL, OUT_TSEN | OUT_LDACRMX},
        {R_LEFT_MIXER, MIX_DAC},
        {R_RIGHT_MIXER, 0x000},
        /* The right speaker output carries the right mixer inverted, which with the left
         * output makes the bridged drive for the XLR earpiece. */
        {R_RIGHT_SPEAKER_SUBMIX, SUBMIX_RSUBBYP},
        {R_LHP_VOLUME, OUT_MUTE | VOLUME_0DB},
        {R_RHP_VOLUME, GAIN_UPDATE | OUT_MUTE | VOLUME_0DB},
        {R_LSPK_VOLUME, OUT_MUTE | VOLUME_0DB},
        {R_RSPK_VOLUME, GAIN_UPDATE | OUT_MUTE | VOLUME_0DB},
        {R_POWER2, 0x000},
        {R_POWER3, P3_LDACEN | P3_LMIXEN | P3_RMIXEN},
    };
    int err = write_all(dev, setup, sizeof setup / sizeof setup[0]);
    /* MCLK direct: the PLL (otc_nau88c22_clock_master) off. */
    return err == OTC_OK ? update(dev, R_POWER1, P1_PLLEN, 0) : err;
}

int otc_nau88c22_clock_master(otc_nau88c22_t *dev, uint32_t mclk_hz, uint32_t sample_rate)
{
    /* Master clock prescaler: divide-by values and their R6[7:5] codes (1.5 is left out). */
    static const uint8_t DIVS[] = {1, 2, 3, 4, 6, 8, 12};
    static const uint8_t CODES[] = {0, 2, 3, 4, 5, 6, 7};
    const uint64_t imclk = 256u * (uint64_t)sample_rate;
    for (unsigned p = 0; p < sizeof DIVS; p++) {
        /* The PLL output is divided by 4, then by the prescaler, to give the 256 fs clock;
         * it works best between 90 and 100 MHz. */
        uint64_t f2 = 4u * DIVS[p] * imclk;
        if (f2 < 90000000u || f2 > 100000000u) {
            continue;
        }
        for (uint32_t d = 1; d <= 2; d++) {
            uint64_t f1 = mclk_hz / d;
            uint64_t n = f1 ? f2 / f1 : 0;
            if (mclk_hz % d != 0u || n < 6u || n > 12u) {
                continue;
            }
            /* R = f2 / f1 = N + K / 2^24, K rounded. */
            uint32_t k = (uint32_t)((((f2 % f1) << 24) + f1 / 2u) / f1);
            const reg_value_t pll[] = {
                {R_PLL_N, (uint16_t)((d == 2u ? 0x010u : 0u) | n)},
                {R_PLL_K1, (uint16_t)((k >> 18) & 0x3Fu)},
                {R_PLL_K2, (uint16_t)((k >> 9) & 0x1FFu)},
                {R_PLL_K3, (uint16_t)(k & 0x1FFu)},
            };
            /* The PLL must be off while it is programmed. */
            int err = update(dev, R_POWER1, P1_PLLEN, 0);
            if (err == OTC_OK) {
                err = write_all(dev, pll, sizeof pll / sizeof pll[0]);
            }
            if (err == OTC_OK) {
                err = update(dev, R_POWER1, P1_PLLEN, P1_PLLEN);
            }
            /* PLL as the master clock, the prescaler, BCLK = 256 fs / 8, FS and BCLK out. */
            if (err == OTC_OK) {
                err = otc_nau88c22_write_reg(dev, R_CLOCK1,
                                             (uint16_t)(0x100u | ((unsigned)CODES[p] << 5) | (3u << 2) | 1u));
            }
            return err;
        }
    }
    return OTC_ERR_ARG;
}

int otc_nau88c22_select_headset(otc_nau88c22_t *dev, otc_headset_t headset)
{
    bool jack = headset == OTC_HEADSET_JACK;
    int err = otc_nau88c22_mute(dev, true);
    /* Mic input: both pins of the chosen side go to its gain amplifier (the positive pin is
     * AC-grounded on the board). The top two bits (bias voltage) stay at 0.9 x VDDA. */
    if (err == OTC_OK) {
        err = otc_nau88c22_write_reg(dev, R_INPUT_CONTROL,
                                     jack ? (IN_RMICP | IN_RMICN) : (IN_LMICP | IN_LMICN));
    }
    if (err == OTC_OK) {
        err = otc_nau88c22_write_reg(dev, R_POWER2,
                                     jack ? (P2_RADCEN | P2_RPGAEN | P2_RBSTEN | P2_LHPEN | P2_RHPEN)
                                          : (P2_LADCEN | P2_LPGAEN | P2_LBSTEN));
    }
    if (err == OTC_OK) {
        err = otc_nau88c22_write_reg(dev, R_POWER3,
                                     (uint16_t)(P3_LDACEN | P3_LMIXEN | P3_RMIXEN |
                                                (jack ? 0u : (P3_LSPKEN | P3_RSPKEN))));
    }
    /* The electret needs its bias; the dynamic mic must not have DC on it. */
    if (err == OTC_OK) {
        err = otc_nau88c22_set_micbias(dev, jack);
    }
    /* Sidetone follows the mic: clear the other side's bypass path. */
    if (err == OTC_OK) {
        err = update(dev, jack ? R_LEFT_MIXER : R_RIGHT_MIXER, MIX_BYPASS, 0);
    }
    if (err == OTC_OK) {
        dev->headset = headset;
    }
    return err;
}

int otc_nau88c22_set_mic_gain(otc_nau88c22_t *dev, int gain_db)
{
    if (gain_db < -12 || gain_db > 55) {
        return OTC_ERR_ARG;
    }
    bool boost = gain_db > 35;
    int pga_db = boost ? gain_db - 20 : gain_db;
    /* 0.75 dB per step from -12 dB: code = (dB + 12) / 0.75, rounded. */
    int code = ((pga_db + 12) * 4 + 1) / 3;
    if (code > 0x3F) {
        code = 0x3F;
    }
    bool jack = dev->headset == OTC_HEADSET_JACK;
    int err = otc_nau88c22_write_reg(dev, jack ? R_RIGHT_ADC_BOOST : R_LEFT_ADC_BOOST,
                                     boost ? BOOST_20DB : 0u);
    if (err == OTC_OK) {
        err = otc_nau88c22_write_reg(dev, jack ? R_RIGHT_PGA_GAIN : R_LEFT_PGA_GAIN,
                                     (uint16_t)(GAIN_UPDATE | (unsigned)code));
    }
    return err;
}

static int write_volume(otc_nau88c22_t *dev, uint16_t code_and_mute)
{
    bool jack = dev->headset == OTC_HEADSET_JACK;
    /* The second write carries the update bit, so both sides change together. */
    int err = otc_nau88c22_write_reg(dev, jack ? R_LHP_VOLUME : R_LSPK_VOLUME, code_and_mute);
    if (err == OTC_OK) {
        err = otc_nau88c22_write_reg(dev, jack ? R_RHP_VOLUME : R_RSPK_VOLUME,
                                     (uint16_t)(GAIN_UPDATE | code_and_mute));
    }
    return err;
}

int otc_nau88c22_set_volume(otc_nau88c22_t *dev, int volume_db)
{
    if (volume_db < -57 || volume_db > 6) {
        return OTC_ERR_ARG;
    }
    return write_volume(dev, (uint16_t)(VOLUME_0DB + volume_db));
}

int otc_nau88c22_mute(otc_nau88c22_t *dev, bool mute)
{
    /* Mute or unmute all four outputs, keeping their volume settings. */
    static const uint8_t regs[4] = {R_LHP_VOLUME, R_RHP_VOLUME, R_LSPK_VOLUME, R_RSPK_VOLUME};
    int err = OTC_OK;
    for (int i = 0; err == OTC_OK && i < 4; i++) {
        uint16_t v;
        err = otc_nau88c22_read_reg(dev, regs[i], &v);
        if (err == OTC_OK) {
            v = (uint16_t)((v & 0x3Fu) | (mute ? OUT_MUTE : 0u) | ((i & 1) ? GAIN_UPDATE : 0u));
            err = otc_nau88c22_write_reg(dev, regs[i], v);
        }
    }
    return err;
}

int otc_nau88c22_set_sidetone(otc_nau88c22_t *dev, int level)
{
    if (level < 0 || level > 8) {
        return OTC_ERR_ARG;
    }
    bool jack = dev->headset == OTC_HEADSET_JACK;
    uint16_t bits = level == 0 ? 0u : (uint16_t)(MIX_BYPASS | ((unsigned)(level - 1) << MIX_BYPASS_GAIN_SHIFT));
    return update(dev, jack ? R_RIGHT_MIXER : R_LEFT_MIXER,
                  (uint16_t)(MIX_BYPASS | (7u << MIX_BYPASS_GAIN_SHIFT)), bits);
}

int otc_nau88c22_set_micbias(otc_nau88c22_t *dev, bool on)
{
    return update(dev, R_POWER1, P1_MICBIASEN, on ? P1_MICBIASEN : 0u);
}

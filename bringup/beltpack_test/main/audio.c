/* Beltpack bring-up: codec, I2S, both headsets and jack sense. */
#include "audio.h"

#include <math.h>
#include <string.h>

#include "driver/i2s_std.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "otc/board_beltpack.h"
#include "otc/bringup.h"
#include "otc/drv/nau88c22.h"

#define SAMPLE_RATE 16000
#define BLOCK_FRAMES 160 /* 10 ms */
#define JACK_ADC_CHANNEL ADC_CHANNEL_0 /* IO1 */

static const otc_i2c_t *bus;
static otc_nau88c22_t codec;
static i2s_chan_handle_t tx, rx;
static bool started;

void audio_set_bus(const otc_i2c_t *i2c)
{
    bus = i2c;
}

/* Bring up I2S (which also provides the codec's master clock) and the codec, once. Reports
 * each step, so it is itself the codec test. */
static bool audio_start(void)
{
    if (started) {
        return true;
    }
    if (tx == NULL) {
        i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
        chan.dma_frame_num = BLOCK_FRAMES;
        chan.auto_clear = true; /* send silence, not the last block, when nothing is written */
        i2s_std_config_t std = {
            .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(SAMPLE_RATE),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {.mclk = BP_GPIO_I2S_MCLK,
                         .bclk = BP_GPIO_I2S_BCLK,
                         .ws = BP_GPIO_I2S_FS,
                         .dout = BP_GPIO_I2S_DOUT,
                         .din = BP_GPIO_I2S_DIN},
        };
        std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
        bool ok = i2s_new_channel(&chan, &tx, &rx) == ESP_OK &&
                  i2s_channel_init_std_mode(tx, &std) == ESP_OK &&
                  i2s_channel_init_std_mode(rx, &std) == ESP_OK &&
                  i2s_channel_enable(tx) == ESP_OK && i2s_channel_enable(rx) == ESP_OK;
        if (!bu_check(ok, "I2S", "started: 16 kHz, 16-bit, MCLK 4.096 MHz on IO15")) {
            return false;
        }
    }
    int err = otc_nau88c22_init(&codec, bus);
    if (!bu_check(err == OTC_OK, "NAU88C22 0x1A", "device ID reads 0x%03X, expected 0x01A%s",
                  codec.device_id, err == OTC_ERR_BUS ? " (no answer)" : "")) {
        return false;
    }
    bu_info("codec revision register 0x%03X (0x07F on current parts)", codec.revision);
    bu_delay_ms(OTC_NAU88C22_STARTUP_WAIT_MS);
    if (!bu_check(otc_nau88c22_configure(&codec) == OTC_OK, "NAU88C22", "configured")) {
        return false;
    }
    /* Read one register back: proves writes land, not just that the chip acknowledges. */
    uint16_t clock1 = 0xFFFF;
    otc_nau88c22_read_reg(&codec, 6, &clock1);
    if (!bu_check(clock1 == 0x000, "NAU88C22 register 6", "reads back 0x%03X, expected 0x000", clock1)) {
        return false;
    }
    started = true;
    return true;
}

void test_codec(void)
{
    started = false; /* always redo the whole start-up when asked by name */
    audio_start();
}

static const char *headset_name(otc_headset_t h)
{
    return h == OTC_HEADSET_XLR ? "XLR headset" : "3.5 mm headset";
}

static void play_tone(int ms)
{
    static int16_t block[BLOCK_FRAMES * 2];
    for (int i = 0; i < BLOCK_FRAMES; i++) {
        /* 1 kHz at a quarter of full scale (-12 dBFS), the same in both slots. */
        int16_t s = (int16_t)(8192.0f * sinf(2.0f * (float)M_PI * 1000.0f * (float)i / SAMPLE_RATE));
        block[2 * i] = s;
        block[2 * i + 1] = s;
    }
    for (int t = 0; t < ms; t += 10) {
        size_t written;
        i2s_channel_write(tx, block, sizeof block, &written, 100);
    }
}

void test_tone(void)
{
    if (!audio_start()) {
        return;
    }
    for (int h = 0; h < 2; h++) {
        otc_headset_t headset = h == 0 ? OTC_HEADSET_XLR : OTC_HEADSET_JACK;
        bool ok = otc_nau88c22_select_headset(&codec, headset) == OTC_OK &&
                  otc_nau88c22_set_volume(&codec, -20) == OTC_OK;
        bu_check(ok, headset_name(headset), "1 kHz tone for 3 s%s",
                 h == 0 ? " in the XLR earpiece" : " in both 3.5 mm earpieces");
        play_tone(3000);
        otc_nau88c22_mute(&codec, true);
        bu_delay_ms(300);
    }
    bu_info("No tone in either: I2S clocks or DOUT (IO4, IO5, IO6, IO15). XLR only silent: "
            "R27/R28, the J3 wires, or a bridge on R29. One 3.5 mm ear silent: C35/C36 or the jack.");
}

static float dbfs(double mean_square)
{
    return mean_square <= 0.0 ? -96.0f : (float)(10.0 * log10(mean_square / (32768.0 * 32768.0)));
}

/* Mic to earpiece through the ESP32, with a level reading once a second. */
static void loopback(otc_headset_t headset, int mic_gain_db)
{
    if (!audio_start()) {
        return;
    }
    bool ok = otc_nau88c22_select_headset(&codec, headset) == OTC_OK &&
              otc_nau88c22_set_mic_gain(&codec, mic_gain_db) == OTC_OK &&
              otc_nau88c22_set_volume(&codec, -10) == OTC_OK;
    if (!bu_check(ok, headset_name(headset), "selected, mic gain %d dB", mic_gain_db)) {
        return;
    }
    bu_info("Speak into the %s mic for 10 s: you should hear yourself.", headset_name(headset));
    static int16_t in[BLOCK_FRAMES * 2], out[BLOCK_FRAMES * 2];
    int channel = headset == OTC_HEADSET_XLR ? 0 : 1; /* left slot for XLR, right for 3.5 mm */
    double sum_sq = 0, sum = 0, quietest = 1e30, loudest = 0;
    int peak = 0, n = 0, blocks = 0, read_errors = 0;
    int16_t first = 0;
    bool varied = false;
    for (int t = 0; t < 1000; t++) { /* 1000 blocks of 10 ms */
        size_t got = 0;
        if (i2s_channel_read(rx, in, sizeof in, &got, 100) != ESP_OK || got != sizeof in) {
            read_errors++;
            continue;
        }
        for (int i = 0; i < BLOCK_FRAMES; i++) {
            int16_t s = in[2 * i + channel];
            out[2 * i] = s;
            out[2 * i + 1] = s;
            sum_sq += (double)s * s;
            sum += s;
            if (abs(s) > peak) {
                peak = abs(s);
            }
            if (blocks == 0 && i == 0) {
                first = s;
            }
            varied |= s != first;
        }
        size_t written;
        i2s_channel_write(tx, out, sizeof out, &written, 100);
        n += BLOCK_FRAMES;
        blocks++;
        if (blocks % 100 == 0) {
            double ms = sum_sq / n;
            bu_info("mic level %6.1f dBFS, peak %6.1f dBFS, offset %+.0f", dbfs(ms),
                    dbfs((double)peak * peak), sum / n);
            if (blocks > 100) { /* skip the first second: the codec is still settling */
                quietest = ms < quietest ? ms : quietest;
                loudest = ms > loudest ? ms : loudest;
            }
            sum_sq = 0;
            sum = 0;
            peak = 0;
            n = 0;
        }
    }
    otc_nau88c22_mute(&codec, true);
    bu_check(read_errors == 0 && blocks > 900, "I2S input", "%d of 1000 blocks read, expected all "
             "(none: BCLK or FS not running)", blocks);
    bu_check(varied, "mic data (IO7)", "%s", varied ? "samples change, as expected"
             : "every sample identical: DIN stuck, or the ADC is not running (MCLK on IO15?)");
    bu_check(dbfs(loudest) > -40.0f, "speech level", "loudest second %.1f dBFS, expected above -40 "
             "dBFS when speaking (lower: mic not connected, or needs more gain)", dbfs(loudest));
    bu_check(dbfs(loudest) < -1.0f, "clipping", "loudest second %.1f dBFS, expected below -1 dBFS",
             dbfs(loudest));
    bu_info("quietest second %.1f dBFS: the noise floor if you paused (send me this number)",
            dbfs(quietest));
}

void test_loop_xlr(void)
{
    loopback(OTC_HEADSET_XLR, 44);
}

void test_loop_jack(void)
{
    loopback(OTC_HEADSET_JACK, 30);
}

static int jack_mv(adc_oneshot_unit_handle_t adc, adc_cali_handle_t cali)
{
    int total = 0, mv = 0;
    for (int i = 0; i < 16; i++) {
        adc_oneshot_get_calibrated_result(adc, cali, JACK_ADC_CHANNEL, &mv);
        total += mv;
    }
    return total / 16;
}

void test_jack(void)
{
    if (!audio_start()) {
        return;
    }
    static adc_oneshot_unit_handle_t adc;
    static adc_cali_handle_t cali;
    if (adc == NULL) {
        const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
        const adc_oneshot_chan_cfg_t chan = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
        const adc_cali_curve_fitting_config_t fit = {
            .unit_id = ADC_UNIT_1, .chan = JACK_ADC_CHANNEL, .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT};
        bool ok = adc_oneshot_new_unit(&unit, &adc) == ESP_OK &&
                  adc_oneshot_config_channel(adc, JACK_ADC_CHANNEL, &chan) == ESP_OK &&
                  adc_cali_create_scheme_curve_fitting(&fit, &cali) == ESP_OK;
        if (!bu_check(ok, "ADC on IO1", "started")) {
            return;
        }
    }
    /* Jack sense is the 3.5 mm mic line, which sits at the mic bias voltage (0.9 x 3.3 V)
     * until a mic loads it. With the bias off it must read near zero. */
    bu_info("Unplug the 3.5 mm headset if one is in. Measuring in 3 s.");
    bu_delay_ms(3000);
    bu_check(otc_nau88c22_set_micbias(&codec, false) == OTC_OK, "mic bias off", "codec accepted it");
    /* With the bias off the line is left floating and drains slowly through the sense divider:
     * after the `jack` test it took longer than 300 ms. Wait up to 3 s for it. */
    int off = jack_mv(adc, cali);
    for (int i = 0; i < 30 && off >= 200; i++) {
        bu_delay_ms(100);
        off = jack_mv(adc, cali);
    }
    bu_check(off < 200, "jack sense, bias off", "%d mV, expected under 200 mV within 3 s", off);
    otc_nau88c22_set_micbias(&codec, true);
    bu_delay_ms(300);
    int open = jack_mv(adc, cali);
    bu_check(open > 2500 && open < 3200, "jack sense, bias on, nothing plugged in",
             "%d mV, expected about 2900 mV (0: MICBIAS, R32 or R33; low: something loading the line)",
             open);
    bu_info("Now plug in the 3.5 mm headset (15 s).");
    int lowest = open;
    uint32_t start = bu_ms();
    while (bu_ms() - start < 15000 && lowest > open - 150) {
        int mv = jack_mv(adc, cali);
        lowest = mv < lowest ? mv : lowest;
        bu_delay_ms(50);
    }
    bu_delay_ms(500);
    int plugged = jack_mv(adc, cali);
    bu_check(plugged < open - 150, "jack sense, headset plugged in",
             "%d mV, expected clearly below the %d mV open reading (a mic pulls the line down)",
             plugged, open);
    bu_info("%s", plugged < 300 ? "Near 0 V: a 3-pole plug (no mic), or the mic line is shorted."
                                : "Send me these numbers: they set the detection thresholds.");
    otc_nau88c22_set_micbias(&codec, false);
}

#include "pack_settings.h"

#include <stdlib.h>

#include "esp_log.h"
#include "otc/battery.h"
#include "otc/esp_nvs_store.h"

#define TAG "settings"

static const int32_t BANDS[] = {4000, 6000, 8000};

/* In pack_setting_t order. Keys are also the console names (`set vol -6`). */
static const otc_setting_def_t DEFS[PS_COUNT] = {
    [PS_HEADSET] = {"headset", 0, 2, PS_HEADSET_AUTO, NULL, 0, "0 = by jack sense, 1 = XLR, 2 = 3.5 mm"},
    [PS_GAIN_XLR] = {"gain_xlr", -12, 55, 44, NULL, 0, "XLR headset mic gain, dB (dynamic mic)"},
    [PS_GAIN_JACK] = {"gain_jack", -12, 55, 0, NULL, 0, "3.5 mm headset mic gain at the converter, dB (20 clipped it)"},
    /* Gain at the converter stays low enough that a shout never clips it; the boost adds the
     * level back after it, with a limiter (docs/DECISIONS.md). XLR: not yet heard. */
    [PS_BOOST_XLR] = {"boost_xlr", 0, 24, 0, NULL, 0, "XLR mic digital boost before the limiter, dB"},
    [PS_BOOST_JACK] = {"boost_jack", 0, 24, 8, NULL, 0, "3.5 mm mic digital boost before the limiter, dB (20 made word tails gritty)"},
    [PS_VOLUME] = {"vol", -57, 6, -10, NULL, 0, "earpiece volume, dB"},
    [PS_SIDETONE] = {"side", 0, 8, 4, NULL, 0, "sidetone: 0 = off, 1..8 = -15..+6 dB"},
    [PS_BITRATE] = {"rate", 6000, 24000, 24000, NULL, 0, "Opus bit rate, b/s (below 24000 narrows the band)"},
    /* Complexity 2, variable rate, audio to 8 kHz, with the loss-recovery copy: Opus only
     * sends that copy in wideband from complexity 2. Real speech on the first beltpack: 56 %
     * of the frame on average, a rare frame just over (absorbed by the I2S buffers; counted
     * in `stats`). Will heard it clearly better than 6 kHz (docs/DECISIONS.md). */
    [PS_COMPLEXITY] = {"cx", 0, 10, 2, NULL, 0, "Opus complexity (3 and up do not fit in time)"},
    [PS_FEC] = {"fec", 0, 1, 1, NULL, 0, "loss recovery copy in each packet"},
    [PS_VBR] = {"vbr", 0, 1, 1, NULL, 0, "variable bit rate, never over the slot"},
    [PS_BAND] = {"band", 4000, 8000, 8000, BANDS, 3, "highest audio frequency sent, Hz"},
    [PS_DEPTH] = {"depth", 1, 4, 2, NULL, 0, "playout buffer, frames (2 can rebuild a lost one)"},
    [PS_LEVEL1] = {"lvl1", 0, 15, 10, NULL, 0, "listen level of talk key 1 (left dial)"},
    [PS_LEVEL2] = {"lvl2", 0, 15, 10, NULL, 0, "listen level of talk key 2 (left dial)"},
    [PS_LEVEL3] = {"lvl3", 0, 15, 10, NULL, 0, "listen level of talk key 3 (right dial)"},
    [PS_LEVEL4] = {"lvl4", 0, 15, 10, NULL, 0, "listen level of talk key 4 (right dial)"},
    [PS_BRIGHT] = {"bright", 1, 8, 6, NULL, 0, "screen and key light brightness"},
    [PS_DIM] = {"dim", 0, 12, 3, NULL, 0, "dim the screen after this many 10 s untouched, 0 = never"},
    [PS_MODE1] = {"mode1", 0, 3, 2, NULL, 0, "talk key 1: 0 latch, 1 momentary, 2 auto, 3 off"},
    [PS_MODE2] = {"mode2", 0, 3, 2, NULL, 0, "talk key 2: 0 latch, 1 momentary, 2 auto, 3 off"},
    [PS_MODE3] = {"mode3", 0, 3, 2, NULL, 0, "talk key 3: 0 latch, 1 momentary, 2 auto, 3 off"},
    [PS_MODE4] = {"mode4", 0, 3, 2, NULL, 0, "talk key 4: 0 latch, 1 momentary, 2 auto, 3 off"},
    [PS_OFF_MV] = {"off_mv", 3000, 3600, OTC_BATTERY_OFF_MV_DEFAULT, NULL, 0,
                   "switch off when the battery stays below this for 10 s, mV (not on USB)"},
};

static int32_t values[PS_COUNT];
static otc_store_t store;
static otc_settings_t s = {DEFS, PS_COUNT, values, NULL};

void pack_settings_init(void)
{
    if (otc_esp_nvs_store_open(&store, "pack") == ESP_OK) {
        s.store = &store;
    }
    int rejected = otc_settings_load(&s);
    if (rejected < 0) {
        ESP_LOGE(TAG, "the settings table is wrong (a key too long or a bad default): fix pack_settings.c");
        abort();
    }
    if (rejected > 0) {
        ESP_LOGW(TAG, "%d stored setting(s) not allowed by this firmware: using the defaults for them", rejected);
    }
}

otc_settings_t *pack_settings(void)
{
    return &s;
}

int32_t pack_setting(pack_setting_t which)
{
    return values[which];
}

void pack_settings_to_audio(audio_settings_t *out, bool jack_in_use)
{
    int32_t h = values[PS_HEADSET];
    *out = (audio_settings_t){
        .headset = h == PS_HEADSET_JACK || (h == PS_HEADSET_AUTO && jack_in_use),
        .mic_gain = {values[PS_GAIN_XLR], values[PS_GAIN_JACK]},
        .boost = {values[PS_BOOST_XLR], values[PS_BOOST_JACK]},
        .volume = values[PS_VOLUME],
        .sidetone = values[PS_SIDETONE],
        .bitrate = values[PS_BITRATE],
        .complexity = values[PS_COMPLEXITY],
        .fec = values[PS_FEC],
        .vbr = values[PS_VBR],
        .band = values[PS_BAND],
        .loss = 0,
        .depth = values[PS_DEPTH],
        .loop = AUDIO_LOOP_CODEC,
    };
}

int pack_setting_audio_id(pack_setting_t which)
{
    static const int ids[PS_COUNT] = {
        [PS_HEADSET] = -1,
        [PS_GAIN_XLR] = AUDIO_SET_GAIN_XLR,
        [PS_GAIN_JACK] = AUDIO_SET_GAIN_JACK,
        [PS_BOOST_XLR] = AUDIO_SET_BOOST_XLR,
        [PS_BOOST_JACK] = AUDIO_SET_BOOST_JACK,
        [PS_VOLUME] = AUDIO_SET_VOLUME,
        [PS_SIDETONE] = AUDIO_SET_SIDETONE,
        [PS_BITRATE] = AUDIO_SET_BITRATE,
        [PS_COMPLEXITY] = AUDIO_SET_COMPLEXITY,
        [PS_FEC] = AUDIO_SET_FEC,
        [PS_VBR] = AUDIO_SET_VBR,
        [PS_BAND] = AUDIO_SET_BAND,
        [PS_DEPTH] = AUDIO_SET_DEPTH,
        [PS_LEVEL1] = -1,
        [PS_LEVEL2] = -1,
        [PS_LEVEL3] = -1,
        [PS_LEVEL4] = -1,
        [PS_BRIGHT] = -1,
        [PS_DIM] = -1,
        [PS_MODE1] = -1,
        [PS_MODE2] = -1,
        [PS_MODE3] = -1,
        [PS_MODE4] = -1,
        [PS_OFF_MV] = -1,
    };
    return ids[which];
}

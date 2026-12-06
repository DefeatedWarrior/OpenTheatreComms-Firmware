#include "audio.h"

#include <string.h>

#include "driver/i2s_std.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "otc/board_beltpack.h"
#include "otc/codec.h"
#include "otc/drv/nau88c22.h"
#include "otc/jitter.h"
#include "otc/limiter.h"

#define TAG "audio"
#define N OTC_CODEC_FRAME_SAMPLES

/* Opus keeps its working arrays on the stack. Sized generously here; the `stats` command
 * reports how much is really left, and milestone 1 trims this to that figure plus margin. */
#define AUDIO_STACK_BYTES (48 * 1024)
#define AUDIO_PRIORITY 20
#define AUDIO_CORE 1 /* core 0 is kept for the radio */

typedef struct {
    audio_setting_t what;
    int value;
} audio_cmd_t;

/* Everything is static: nothing is allocated once audio is running. */
static StackType_t task_stack[AUDIO_STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t task_tcb;
static TaskHandle_t task;
static StaticQueue_t cmd_queue_storage;
static uint8_t cmd_queue_buffer[8 * sizeof(audio_cmd_t)];
static QueueHandle_t cmd_queue;

static otc_nau88c22_t codec;
static i2s_chan_handle_t i2s_tx, i2s_rx;
static uint8_t encoder[OTC_ENCODER_BYTES] __attribute__((aligned(8)));
static uint8_t decoder[OTC_DECODER_BYTES] __attribute__((aligned(8)));
static otc_jitter_t playout;

/* To and from the radio task. */
typedef struct {
    uint16_t seq;
    uint8_t len;
    uint8_t data[OTC_CODEC_MAX_BYTES];
} radio_frame_t;
#define UP_FRAMES 2   /* the radio takes one per frame; more would only add delay */
#define DOWN_FRAMES 4
static StaticQueue_t up_storage, down_storage;
static uint8_t up_buffer[UP_FRAMES * sizeof(radio_frame_t)];
static uint8_t down_buffer[DOWN_FRAMES * sizeof(radio_frame_t)];
static QueueHandle_t up_queue, down_queue;

/* Set by audio_start from the stored settings (defaults: pack_settings.c). */
static audio_settings_t settings;
static audio_stats_t stats;
static portMUX_TYPE stats_lock = portMUX_INITIALIZER_UNLOCKED;

static otc_codec_config_t codec_config(void)
{
    const otc_codec_config_t cfg = {
        .bitrate = settings.bitrate,
        .complexity = settings.complexity,
        .fec = settings.fec != 0,
        .expected_loss_pct = 10,
        .vbr = settings.vbr != 0,
        .audio_hz = settings.band,
        .max_bytes = OTC_CODEC_MAX_BYTES, /* a radio packet holds a 60-byte frame */
    };
    return cfg;
}

/* Point the codec chip at one headset, with that headset's gain, and the common volume and
 * sidetone. The mic bias stays on whichever is selected: it only reaches the 3.5 mm jack,
 * and jack sense needs it. */
/* Boost and peak limiter on the mic, after the converter (limiter.h). */
static otc_limiter_t limiter;

static void apply_headset(void)
{
    otc_limiter_set_boost(&limiter, settings.boost[settings.headset ? 1 : 0]);
    otc_headset_t h = settings.headset ? OTC_HEADSET_JACK : OTC_HEADSET_XLR;
    int err = otc_nau88c22_select_headset(&codec, h);
    err |= otc_nau88c22_set_micbias(&codec, true);
    err |= otc_nau88c22_set_mic_gain(&codec, settings.mic_gain[settings.headset ? 1 : 0]);
    err |= otc_nau88c22_set_sidetone(&codec, settings.sidetone);
    err |= otc_nau88c22_set_volume(&codec, settings.volume);
    if (err != OTC_OK) {
        ESP_LOGE(TAG, "codec chip did not accept the %s headset settings", settings.headset ? "3.5 mm" : "XLR");
    }
}

static void apply(const audio_cmd_t *cmd)
{
    int v = cmd->value;
    int err = OTC_OK;
    switch (cmd->what) {
    case AUDIO_SET_HEADSET:
        settings.headset = v ? 1 : 0;
        apply_headset();
        break;
    case AUDIO_SET_GAIN_XLR:
    case AUDIO_SET_GAIN_JACK: {
        /* Each headset keeps its own gain; the chip only hears about the one in use. */
        int which = cmd->what == AUDIO_SET_GAIN_JACK ? 1 : 0;
        if (which == settings.headset) {
            err = otc_nau88c22_set_mic_gain(&codec, v);
        }
        if (err == OTC_OK) {
            settings.mic_gain[which] = v;
        }
        break;
    }
    case AUDIO_SET_BOOST_XLR:
    case AUDIO_SET_BOOST_JACK: {
        int which = cmd->what == AUDIO_SET_BOOST_JACK ? 1 : 0;
        settings.boost[which] = v < 0 ? 0 : v > OTC_LIMITER_BOOST_MAX_DB ? OTC_LIMITER_BOOST_MAX_DB : v;
        if (which == settings.headset) {
            otc_limiter_set_boost(&limiter, settings.boost[which]);
        }
        break;
    }
    case AUDIO_SET_VOLUME:
        if ((err = otc_nau88c22_set_volume(&codec, v)) == OTC_OK) {
            settings.volume = v;
        }
        break;
    case AUDIO_SET_SIDETONE:
        if ((err = otc_nau88c22_set_sidetone(&codec, v)) == OTC_OK) {
            settings.sidetone = v;
        }
        break;
    case AUDIO_SET_BITRATE:
    case AUDIO_SET_COMPLEXITY:
    case AUDIO_SET_FEC:
    case AUDIO_SET_VBR:
    case AUDIO_SET_BAND: {
        audio_settings_t old = settings;
        if (cmd->what == AUDIO_SET_BITRATE) {
            settings.bitrate = v;
        } else if (cmd->what == AUDIO_SET_COMPLEXITY) {
            settings.complexity = v;
        } else if (cmd->what == AUDIO_SET_FEC) {
            settings.fec = v ? 1 : 0;
        } else if (cmd->what == AUDIO_SET_VBR) {
            settings.vbr = v ? 1 : 0;
        } else {
            settings.band = v;
        }
        otc_codec_config_t cfg = codec_config();
        if (otc_encoder_configure(encoder, &cfg) != 0) {
            settings = old;
            err = OTC_ERR_ARG;
        }
        break;
    }
    case AUDIO_SET_LOSS:
        settings.loss = v < 0 ? 0 : v > 90 ? 90 : v;
        break;
    case AUDIO_SET_DEPTH:
        settings.depth = v < 1 ? 1 : v > OTC_JITTER_MAX_DEPTH ? OTC_JITTER_MAX_DEPTH : v;
        otc_jitter_init(&playout, (uint8_t)settings.depth);
        break;
    case AUDIO_SET_LOOP:
        if (v >= AUDIO_LOOP_RADIO && v <= AUDIO_LOOP_OFF) {
            settings.loop = v;
            otc_jitter_init(&playout, (uint8_t)settings.depth);
        } else {
            err = OTC_ERR_ARG;
        }
        break;
    }
    if (err != OTC_OK) {
        ESP_LOGW(TAG, "setting %d = %d refused (out of range, or the codec chip did not answer)",
                 (int)cmd->what, v);
    }
}

static void decode_next(int16_t *out, audio_stats_t *frame)
{
    const uint8_t *data;
    uint8_t dlen;
    int64_t t0 = esp_timer_get_time();
    int err = 0;
    switch (otc_jitter_get(&playout, &data, &dlen)) {
    case OTC_JITTER_FRAME:
        if (dlen > 0) {
            err = otc_decode(decoder, data, dlen, out);
        } else {
            memset(out, 0, N * sizeof out[0]);
        }
        break;
    case OTC_JITTER_RECOVER:
        err = otc_decode_recover(decoder, data, dlen, out);
        frame->recovered = 1;
        break;
    case OTC_JITTER_LOST:
        err = otc_decode_lost(decoder, out);
        frame->concealed = 1;
        break;
    default:
        memset(out, 0, N * sizeof out[0]);
        break;
    }
    if (err != 0) {
        memset(out, 0, N * sizeof out[0]);
    }
    frame->decode_us_total = (uint32_t)(esp_timer_get_time() - t0);
}

static int encode(const int16_t *mic, uint8_t *packet, audio_stats_t *frame)
{
    int64_t t0 = esp_timer_get_time();
    int len = otc_encode(encoder, mic, packet);
    frame->encode_us_total = (uint32_t)(esp_timer_get_time() - t0);
    frame->bytes_per_frame = len > 0 ? (uint32_t)len : 0;
    return len;
}

/* One frame through the encoder, the playout buffer and the decoder, with frames thrown
 * away on purpose if the loss setting says so. */
static void codec_loop(const int16_t *mic, int16_t *out, uint16_t seq, audio_stats_t *frame)
{
    static uint32_t dice = 12345;
    uint8_t packet[OTC_CODEC_MAX_BYTES];
    int len = encode(mic, packet, frame);
    dice = dice * 1664525u + 1013904223u;
    if (len > 0 && (int)((dice >> 16) % 100u) >= settings.loss) {
        otc_jitter_put(&playout, seq, packet, (uint8_t)len);
    } else {
        frame->dropped = 1;
    }
    decode_next(out, frame);
}

/* One frame to and from the radio task. The audio clock still paces this loop: the radio
 * takes one frame per base frame, and the two clocks slip by a frame every few minutes at
 * most, which the queue (one way) and the playout buffer (the other) absorb. */
static void radio_loop(const int16_t *mic, int16_t *out, audio_stats_t *frame)
{
    radio_frame_t f;
    int len = encode(mic, f.data, frame);
    if (len > 0) {
        f.len = (uint8_t)len;
        if (xQueueSend(up_queue, &f, 0) != pdTRUE) {
            radio_frame_t stale;
            xQueueReceive(up_queue, &stale, 0); /* drop the oldest: the newest is worth more */
            xQueueSend(up_queue, &f, 0);
        }
    }
    while (xQueueReceive(down_queue, &f, 0) == pdTRUE) {
        otc_jitter_put(&playout, f.seq, f.len ? f.data : NULL, f.len);
        frame->from_radio++;
    }
    decode_next(out, frame);
}

/* Counts the audio task's loops, for the watchdog; stays 0 if audio never started. */
static volatile uint32_t heartbeat;

uint32_t audio_heartbeat(void)
{
    return heartbeat;
}

static void audio_task(void *arg)
{
    (void)arg;
    static int16_t rx[N * 2], tx[N * 2], mic[N], out[N];
    uint16_t seq = 0;
    int64_t last_start = 0;
    for (;;) {
        heartbeat++;
        audio_cmd_t cmd;
        while (xQueueReceive(cmd_queue, &cmd, 0) == pdTRUE) {
            apply(&cmd);
        }

        /* Wait for 20 ms of microphone. This read paces the loop. (Pacing it from the base's
         * frame clock instead, with the drift buffers of resync.h, is still to come.) */
        size_t got = 0;
        audio_stats_t frame = {0};
        if (i2s_channel_read(i2s_rx, rx, sizeof rx, &got, 100) != ESP_OK || got != sizeof rx) {
            frame.i2s_errors = 1;
            memset(rx, 0, sizeof rx);
        }
        int64_t start = esp_timer_get_time();
        uint32_t period = last_start ? (uint32_t)(start - last_start) : 0;
        last_start = start;

        /* The XLR mic is on the left input, the 3.5 mm mic on the right. */
        int channel = settings.headset ? 1 : 0;
        int32_t peak = 0;
        uint64_t square_sum = 0;
        static int16_t prev;
        for (int i = 0; i < N; i++) {
            int16_t s = rx[2 * i + channel];
            mic[i] = s;
            int32_t a = s < 0 ? -(int32_t)s : s;
            peak = a > peak ? a : peak;
            square_sum += (uint64_t)((int32_t)s * s);
            frame.mic_full += a >= 32000;
            /* Speech filtered to 8 kHz cannot step half of full scale in one 62.5 us sample. */
            int32_t step = (int32_t)s - prev;
            frame.mic_jumps += step > 16384 || step < -16384;
            prev = s;
        }
        /* The counts above are of the converter's own samples; the boost comes after. */
        uint32_t limited_before = limiter.limited;
        otc_limiter_run(&limiter, mic, N);
        frame.mic_limited = limiter.limited - limited_before;

        switch (settings.loop) {
        case AUDIO_LOOP_RADIO:
            radio_loop(mic, out, &frame);
            break;
        case AUDIO_LOOP_CODEC:
            codec_loop(mic, out, seq++, &frame);
            break;
        case AUDIO_LOOP_DIRECT:
            memcpy(out, mic, sizeof out);
            break;
        default:
            memset(out, 0, sizeof out);
            break;
        }
        for (int i = 0; i < N; i++) {
            tx[2 * i] = out[i];
            tx[2 * i + 1] = out[i];
        }
        size_t written = 0;
        /* Longer than a frame: the I2S buffers absorb the odd one, but many in a row would
         * run them dry. */
        frame.over_budget = esp_timer_get_time() - start > 20000;
        if (i2s_channel_write(i2s_tx, tx, sizeof tx, &written, 100) != ESP_OK) {
            frame.i2s_errors++;
        }

        uint32_t stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t);
        taskENTER_CRITICAL(&stats_lock);
        stats.frames++;
        stats.encode_us_total += frame.encode_us_total;
        stats.decode_us_total += frame.decode_us_total;
        if (frame.encode_us_total > stats.encode_us_max) {
            stats.encode_us_max = frame.encode_us_total;
        }
        if (frame.decode_us_total > stats.decode_us_max) {
            stats.decode_us_max = frame.decode_us_total;
        }
        if (period > stats.frame_us_max) {
            stats.frame_us_max = period;
        }
        stats.dropped += frame.dropped;
        stats.recovered += frame.recovered;
        stats.concealed += frame.concealed;
        stats.from_radio += frame.from_radio;
        stats.i2s_errors += frame.i2s_errors;
        if (peak > stats.mic_peak) {
            stats.mic_peak = peak;
        }
        stats.mic_square_sum += square_sum;
        stats.mic_full += frame.mic_full;
        stats.mic_jumps += frame.mic_jumps;
        stats.mic_limited += frame.mic_limited;
        stats.over_budget += frame.over_budget;
        stats.stack_free = stack_free;
        if (frame.bytes_per_frame) {
            stats.bytes_per_frame = frame.bytes_per_frame;
        }
        taskEXIT_CRITICAL(&stats_lock);
    }
}

/* The codec chip's reference clock: 10 MHz, the 80 MHz bus clock divided by 8 exactly.
 * The chip's PLL makes its 4.096 MHz converter clock from it and drives the I2S clocks
 * itself (otc_nau88c22_clock_master). The ESP32-S3's I2S can only make 4.096 MHz by a
 * fractional division, whose jitter made every digital path sound crunchy while the
 * chip's analogue sidetone stayed clean (docs/DECISIONS.md). */
#define MCLK_HZ 10000000u

static esp_err_t start_mclk(void)
{
    const ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                       .duty_resolution = LEDC_TIMER_1_BIT,
                                       .timer_num = LEDC_TIMER_3,
                                       .freq_hz = MCLK_HZ,
                                       .clk_cfg = LEDC_USE_APB_CLK};
    ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "MCLK timer");
    const ledc_channel_config_t ch = {.gpio_num = BP_GPIO_I2S_MCLK,
                                      .speed_mode = LEDC_LOW_SPEED_MODE,
                                      .channel = LEDC_CHANNEL_7,
                                      .timer_sel = LEDC_TIMER_3,
                                      .duty = 1, /* half of the 2-step period: a square wave */
                                      .hpoint = 0};
    return ledc_channel_config(&ch);
}

esp_err_t audio_start(const otc_i2c_t *bus, const audio_settings_t *initial)
{
    settings = *initial;
    otc_limiter_init(&limiter, OTC_CODEC_SAMPLE_RATE, settings.boost[settings.headset ? 1 : 0]);
    settings.loss = 0;
    settings.loop = AUDIO_LOOP_RADIO;
    /* The reference clock first: the codec chip runs from it. */
    ESP_RETURN_ON_ERROR(start_mclk(), TAG, "MCLK");

    int err = otc_nau88c22_init(&codec, bus);
    if (err != OTC_OK) {
        ESP_LOGE(TAG, "codec chip: %s (device ID read as 0x%03X, expected 0x01A)",
                 err == OTC_ERR_ID ? "wrong chip" : "no answer on I2C", codec.device_id);
        return ESP_ERR_NOT_FOUND;
    }
    vTaskDelay(pdMS_TO_TICKS(OTC_NAU88C22_STARTUP_WAIT_MS));
    if (otc_nau88c22_configure(&codec) != OTC_OK ||
        otc_nau88c22_clock_master(&codec, MCLK_HZ, OTC_CODEC_SAMPLE_RATE) != OTC_OK) {
        ESP_LOGE(TAG, "codec chip stopped answering during set-up");
        return ESP_FAIL;
    }

    /* The chip now drives BCLK and FS: the I2S follows them. */
    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_SLAVE);
    chan.dma_frame_num = 160; /* 10 ms per block: a short queue keeps the delay down */
    chan.dma_desc_num = 4;
    chan.auto_clear = true;
    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(OTC_CODEC_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {.mclk = I2S_GPIO_UNUSED,
                     .bclk = BP_GPIO_I2S_BCLK,
                     .ws = BP_GPIO_I2S_FS,
                     .dout = BP_GPIO_I2S_DOUT,
                     .din = BP_GPIO_I2S_DIN},
    };
    /* A slave samples BCLK with its own clock, which must be at least 8 times faster. */
    std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_512;
    ESP_RETURN_ON_ERROR(i2s_new_channel(&chan, &i2s_tx, &i2s_rx), TAG, "I2S channel");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(i2s_tx, &std), TAG, "I2S transmit");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(i2s_rx, &std), TAG, "I2S receive");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(i2s_tx), TAG, "I2S transmit enable");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(i2s_rx), TAG, "I2S receive enable");
    apply_headset();

    otc_codec_config_t cfg = codec_config();
    if (otc_encoder_init(encoder, sizeof encoder, &cfg) != 0 || otc_decoder_init(decoder, sizeof decoder) != 0) {
        ESP_LOGE(TAG, "Opus would not start (encoder needs %u bytes, decoder %u)",
                 (unsigned)otc_encoder_size(), (unsigned)otc_decoder_size());
        return ESP_ERR_NO_MEM;
    }
    otc_jitter_init(&playout, (uint8_t)settings.depth);

    cmd_queue = xQueueCreateStatic(8, sizeof(audio_cmd_t), cmd_queue_buffer, &cmd_queue_storage);
    up_queue = xQueueCreateStatic(UP_FRAMES, sizeof(radio_frame_t), up_buffer, &up_storage);
    down_queue = xQueueCreateStatic(DOWN_FRAMES, sizeof(radio_frame_t), down_buffer, &down_storage);
    task = xTaskCreateStaticPinnedToCore(audio_task, "audio", AUDIO_STACK_BYTES / sizeof(StackType_t),
                                         NULL, AUDIO_PRIORITY, task_stack, &task_tcb, AUDIO_CORE);
    ESP_LOGI(TAG, "running: Opus %d b/s, complexity %d, encoder %u bytes, decoder %u bytes",
             settings.bitrate, settings.complexity, (unsigned)otc_encoder_size(), (unsigned)otc_decoder_size());
    return task != NULL ? ESP_OK : ESP_FAIL;
}

bool audio_set(audio_setting_t what, int value)
{
    const audio_cmd_t cmd = {.what = what, .value = value};
    return cmd_queue != NULL && xQueueSend(cmd_queue, &cmd, pdMS_TO_TICKS(50)) == pdTRUE;
}

void audio_get_settings(audio_settings_t *out)
{
    *out = settings; /* plain integers written by one task: a momentarily mixed view is harmless */
}

void audio_get_stats(audio_stats_t *out, bool reset)
{
    taskENTER_CRITICAL(&stats_lock);
    *out = stats;
    if (reset) {
        memset(&stats, 0, sizeof stats);
    }
    taskEXIT_CRITICAL(&stats_lock);
}

bool audio_take_uplink(uint8_t *data, uint8_t *len)
{
    radio_frame_t f;
    if (up_queue == NULL || xQueueReceive(up_queue, &f, 0) != pdTRUE) {
        return false;
    }
    memcpy(data, f.data, f.len);
    *len = f.len;
    return true;
}

bool audio_put_downlink(uint16_t seq, const uint8_t *data, uint8_t len)
{
    if (down_queue == NULL) {
        return true; /* audio is not running: nothing to hand it to, and nothing to report */
    }
    radio_frame_t f = {.seq = seq, .len = len > OTC_CODEC_MAX_BYTES ? OTC_CODEC_MAX_BYTES : len};
    if (f.len > 0) {
        memcpy(f.data, data, f.len);
    }
    return xQueueSend(down_queue, &f, 0) == pdTRUE;
}

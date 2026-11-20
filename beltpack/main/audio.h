/*
 * Beltpack audio: the codec chip, I2S, and the audio task that turns microphone samples
 * into Opus frames and Opus frames into earpiece samples.
 *
 * Milestone 1: the two halves are joined back to back (mic -> Opus -> decode -> earpiece)
 * so the whole audio path can be heard and measured before there is a radio link.
 */
#ifndef BELTPACK_AUDIO_H
#define BELTPACK_AUDIO_H

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "otc/drv/i2c.h"

/* What the earpiece carries in milestone 1. */
typedef enum {
    AUDIO_LOOP_CODEC = 0, /* mic -> Opus encode -> playout buffer -> Opus decode -> earpiece */
    AUDIO_LOOP_DIRECT,    /* mic -> earpiece through the processor, no codec (for comparison) */
    AUDIO_LOOP_OFF,       /* silence (sidetone, which is inside the codec chip, still works) */
} audio_loop_t;

/* Settings a command can change while audio runs. */
typedef enum {
    AUDIO_SET_HEADSET,    /* 0 = XLR, 1 = 3.5 mm */
    AUDIO_SET_GAIN_XLR,   /* mic gain for the XLR headset, dB, -12..55 */
    AUDIO_SET_GAIN_JACK,  /* mic gain for the 3.5 mm headset, dB, -12..55 */
    AUDIO_SET_VOLUME,     /* dB, -57..6 */
    AUDIO_SET_SIDETONE,   /* 0 = off, 1..8 */
    AUDIO_SET_BITRATE,    /* bits per second */
    AUDIO_SET_COMPLEXITY, /* 0..10 */
    AUDIO_SET_FEC,        /* 0 or 1 */
    AUDIO_SET_VBR,        /* 0 = constant bit rate, 1 = variable (capped at the radio slot) */
    AUDIO_SET_BAND,       /* highest audio frequency sent, Hz: 4000, 6000 or 8000 */
    AUDIO_SET_LOSS,       /* percent of frames to throw away on purpose, 0..90 */
    AUDIO_SET_DEPTH,      /* playout buffer depth in frames, 1..4 */
    AUDIO_SET_LOOP,       /* an audio_loop_t */
} audio_setting_t;

typedef struct {
    int headset, mic_gain[2], volume, sidetone, bitrate, complexity, fec, vbr, band, loss, depth, loop;
} audio_settings_t;

typedef struct {
    uint32_t frames;          /* 20 ms frames processed since the last reset */
    uint32_t encode_us_total, encode_us_max;
    uint32_t decode_us_total, decode_us_max;
    uint32_t frame_us_max;    /* longest gap between two frames starting: 20000 when healthy */
    uint32_t dropped;         /* frames thrown away by the loss setting */
    uint32_t recovered, concealed;
    uint32_t i2s_errors;
    int32_t mic_peak;         /* largest sample magnitude */
    uint64_t mic_square_sum;  /* for the RMS level */
    uint32_t stack_free;      /* least free stack the audio task has had, bytes */
    uint32_t bytes_per_frame; /* size of the last encoded frame */
} audio_stats_t;

/* Start the codec chip, I2S and the audio task, with these settings (loss and loop are
 * ignored: audio always starts on the codec loop with no frames thrown away). */
esp_err_t audio_start(const otc_i2c_t *bus, const audio_settings_t *initial);

/* Ask the audio task to change a setting. Returns false if its queue is full. */
bool audio_set(audio_setting_t what, int value);

void audio_get_settings(audio_settings_t *out);

/* Copy the counters; if `reset`, start them again from zero. */
void audio_get_stats(audio_stats_t *out, bool reset);

#endif /* BELTPACK_AUDIO_H */

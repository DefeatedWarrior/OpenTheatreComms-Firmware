/*
 * The intercom's speech codec: Opus, 16 kHz mono, one 20 ms frame per packet, constant
 * bit rate so every packet is the same size and fits its radio slot.
 *
 * Nothing here allocates: the caller supplies the memory for each encoder and decoder
 * (OTC_ENCODER_BYTES / OTC_DECODER_BYTES, typically a static array), once, at start-up.
 * Encoding needs a deep stack: see docs/ARCHITECTURE.md for the measured figure.
 */
#ifndef OTC_CODEC_H
#define OTC_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_CODEC_SAMPLE_RATE 16000
#define OTC_CODEC_FRAME_SAMPLES 320 /* 20 ms */
#define OTC_CODEC_MAX_BYTES 60      /* the most one encoded frame may take in a packet */

/* Room for one encoder / decoder state. Checked at init; the unit tests print the real sizes. */
#define OTC_ENCODER_BYTES 16384
#define OTC_DECODER_BYTES 19456

typedef struct {
    int bitrate;           /* bits per second, 6000..24000 (24000 = 60 bytes per frame) */
    int complexity;        /* 0 (least CPU) .. 10 (best quality) */
    bool fec;              /* carry a low-rate copy of the previous frame in each packet */
    int expected_loss_pct; /* tells the encoder how much to spend on that copy, 0..100 */
    bool vbr;              /* variable rate: frames average `bitrate` and vary in size */
    int max_bytes;         /* the radio slot: no frame is ever bigger. 0: bitrate / 400 */
    int audio_hz;          /* highest audio frequency carried: 4000, 6000 or 8000 (0: 8000) */
} otc_codec_config_t;

/* What the beltpack uses: 24 kb/s variable rate, complexity 1, audio to 6 kHz, loss recovery
 * on for 10 % loss. These fit the ESP32-S3's time budget with room to spare; Opus 1.6 only
 * adds the recovery copy at complexity 1 and up, and in wideband (8 kHz) only from
 * complexity 2, which does not fit (measured: docs/ARCHITECTURE.md, "Codec settings"). */
#define OTC_CODEC_CONFIG_DEFAULT {24000, 1, true, 10, true, 0, 6000}

/* Set up an encoder in `mem`. Returns 0, or a negative number if the memory is too small or
 * a setting is out of range. */
int otc_encoder_init(void *mem, size_t mem_bytes, const otc_codec_config_t *cfg);

/* Change the settings of a running encoder. */
int otc_encoder_configure(void *enc, const otc_codec_config_t *cfg);

/* Encode one frame. Returns the number of bytes written to `out` (at most the configured
 * max_bytes), or a negative number on error. */
int otc_encode(void *enc, const int16_t pcm[OTC_CODEC_FRAME_SAMPLES], uint8_t out[OTC_CODEC_MAX_BYTES]);

int otc_decoder_init(void *mem, size_t mem_bytes);

/* Decode one received frame. */
int otc_decode(void *dec, const uint8_t *packet, int len, int16_t pcm[OTC_CODEC_FRAME_SAMPLES]);

/* The frame was lost and nothing can recover it: synthesise a plausible continuation. */
int otc_decode_lost(void *dec, int16_t pcm[OTC_CODEC_FRAME_SAMPLES]);

/* The frame was lost but the one after it has arrived: rebuild the lost frame from the copy
 * that packet carries (or conceal it, if the packet carries none). The following packet
 * must still be passed to otc_decode() afterwards, as usual. */
int otc_decode_recover(void *dec, const uint8_t *next_packet, int next_len,
                       int16_t pcm[OTC_CODEC_FRAME_SAMPLES]);

/* Real sizes of the states, for the tests and for start-up logs. */
size_t otc_encoder_size(void);
size_t otc_decoder_size(void);

#ifdef __cplusplus
}
#endif

#endif /* OTC_CODEC_H */

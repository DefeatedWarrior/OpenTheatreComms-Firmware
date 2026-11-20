#include "otc/codec.h"

#include "opus.h"

#define CHANNELS 1
#define ERR_ARG (-1)

/* The caller's encoder memory holds a small header (what Opus has no setting for), then the
 * Opus state itself, 8-byte aligned. */
typedef struct {
    int max_bytes;
} enc_header_t;

#define HEADER_BYTES ((sizeof(enc_header_t) + 7u) & ~(size_t)7u)

static OpusEncoder *opus_of(void *enc)
{
    return (OpusEncoder *)((uint8_t *)enc + HEADER_BYTES);
}

size_t otc_encoder_size(void)
{
    return HEADER_BYTES + (size_t)opus_encoder_get_size(CHANNELS);
}

size_t otc_decoder_size(void)
{
    return (size_t)opus_decoder_get_size(CHANNELS);
}

int otc_encoder_configure(void *enc, const otc_codec_config_t *cfg)
{
    /* The top rate is the one whose 20 ms frame exactly fills OTC_CODEC_MAX_BYTES. */
    if (cfg->bitrate < 6000 || cfg->bitrate > OTC_CODEC_MAX_BYTES * 8 * 50 || cfg->complexity < 0 ||
        cfg->complexity > 10 || cfg->expected_loss_pct < 0 || cfg->expected_loss_pct > 100 ||
        cfg->max_bytes < 0 || cfg->max_bytes > OTC_CODEC_MAX_BYTES) {
        return ERR_ARG;
    }
    int band = cfg->audio_hz == 0 || cfg->audio_hz == 8000 ? OPUS_BANDWIDTH_WIDEBAND
               : cfg->audio_hz == 6000                     ? OPUS_BANDWIDTH_MEDIUMBAND
               : cfg->audio_hz == 4000                     ? OPUS_BANDWIDTH_NARROWBAND
                                                           : -1;
    if (band < 0) {
        return ERR_ARG;
    }
    /* The slot must hold an average frame (for constant rate, every frame). */
    int slot = cfg->max_bytes ? cfg->max_bytes : cfg->bitrate / (8 * 50);
    if (slot * 8 * 50 < cfg->bitrate) {
        return ERR_ARG;
    }
    OpusEncoder *e = opus_of(enc);
    int err = opus_encoder_ctl(e, OPUS_SET_BITRATE(cfg->bitrate));
    /* A radio slot is a fixed size, so a frame must never be bigger than it: otc_encode gives
     * Opus the slot size as a hard limit. Constant rate makes every frame bitrate / 400
     * bytes, which costs SILK extra encoding passes to hit exactly; variable rate with the
     * average a little under the slot size rarely needs them (measured: docs/ARCHITECTURE.md). */
    err |= opus_encoder_ctl(e, OPUS_SET_VBR(cfg->vbr ? 1 : 0));
    err |= opus_encoder_ctl(e, OPUS_SET_VBR_CONSTRAINT(1));
    err |= opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(cfg->complexity));
    /* A ceiling, not a fixed band: Opus may still narrow it further on its own. */
    err |= opus_encoder_ctl(e, OPUS_SET_MAX_BANDWIDTH(band));
    err |= opus_encoder_ctl(e, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    err |= opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(cfg->fec ? 1 : 0));
    err |= opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(cfg->expected_loss_pct));
    /* No discontinuous transmission inside the codec: whether a pack sends audio at all is
     * decided by its talk keys, one level up. */
    err |= opus_encoder_ctl(e, OPUS_SET_DTX(0));
    if (err != OPUS_OK) {
        return ERR_ARG;
    }
    ((enc_header_t *)enc)->max_bytes = slot;
    return 0;
}

int otc_encoder_init(void *mem, size_t mem_bytes, const otc_codec_config_t *cfg)
{
    if (mem == NULL || mem_bytes < otc_encoder_size()) {
        return ERR_ARG;
    }
    if (opus_encoder_init(opus_of(mem), OTC_CODEC_SAMPLE_RATE, CHANNELS, OPUS_APPLICATION_VOIP) != OPUS_OK) {
        return ERR_ARG;
    }
    return otc_encoder_configure(mem, cfg);
}

int otc_encode(void *enc, const int16_t pcm[OTC_CODEC_FRAME_SAMPLES], uint8_t out[OTC_CODEC_MAX_BYTES])
{
    return opus_encode(opus_of(enc), pcm, OTC_CODEC_FRAME_SAMPLES, out, ((enc_header_t *)enc)->max_bytes);
}

int otc_decoder_init(void *mem, size_t mem_bytes)
{
    if (mem == NULL || mem_bytes < otc_decoder_size()) {
        return ERR_ARG;
    }
    return opus_decoder_init(mem, OTC_CODEC_SAMPLE_RATE, CHANNELS) == OPUS_OK ? 0 : ERR_ARG;
}

static int samples_ok(int n)
{
    return n == OTC_CODEC_FRAME_SAMPLES ? 0 : (n < 0 ? n : ERR_ARG);
}

int otc_decode(void *dec, const uint8_t *packet, int len, int16_t pcm[OTC_CODEC_FRAME_SAMPLES])
{
    if (packet == NULL || len <= 0) {
        return ERR_ARG;
    }
    return samples_ok(opus_decode(dec, packet, len, pcm, OTC_CODEC_FRAME_SAMPLES, 0));
}

int otc_decode_lost(void *dec, int16_t pcm[OTC_CODEC_FRAME_SAMPLES])
{
    return samples_ok(opus_decode(dec, NULL, 0, pcm, OTC_CODEC_FRAME_SAMPLES, 0));
}

int otc_decode_recover(void *dec, const uint8_t *next_packet, int next_len,
                       int16_t pcm[OTC_CODEC_FRAME_SAMPLES])
{
    if (next_packet == NULL || next_len <= 0) {
        return otc_decode_lost(dec, pcm);
    }
    /* decode_fec = 1: decode the redundant copy of the frame before this packet. Opus
     * conceals by itself if the packet has no such copy. */
    return samples_ok(opus_decode(dec, next_packet, next_len, pcm, OTC_CODEC_FRAME_SAMPLES, 1));
}

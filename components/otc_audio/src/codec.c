#include "otc/codec.h"

#include "opus.h"

#define CHANNELS 1
#define ERR_ARG (-1)

size_t otc_encoder_size(void)
{
    return (size_t)opus_encoder_get_size(CHANNELS);
}

size_t otc_decoder_size(void)
{
    return (size_t)opus_decoder_get_size(CHANNELS);
}

int otc_encoder_configure(void *enc, const otc_codec_config_t *cfg)
{
    OpusEncoder *e = enc;
    /* The top rate is the one whose 20 ms frame exactly fills OTC_CODEC_MAX_BYTES. */
    if (cfg->bitrate < 6000 || cfg->bitrate > OTC_CODEC_MAX_BYTES * 8 * 50 || cfg->complexity < 0 ||
        cfg->complexity > 10 || cfg->expected_loss_pct < 0 || cfg->expected_loss_pct > 100) {
        return ERR_ARG;
    }
    int err = opus_encoder_ctl(e, OPUS_SET_BITRATE(cfg->bitrate));
    /* Constant bit rate: a radio slot is a fixed size, so a frame must never be bigger. */
    err |= opus_encoder_ctl(e, OPUS_SET_VBR(0));
    err |= opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(cfg->complexity));
    err |= opus_encoder_ctl(e, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    err |= opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(cfg->fec ? 1 : 0));
    err |= opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(cfg->expected_loss_pct));
    /* No discontinuous transmission inside the codec: whether a pack sends audio at all is
     * decided by its talk keys, one level up. */
    err |= opus_encoder_ctl(e, OPUS_SET_DTX(0));
    return err == OPUS_OK ? 0 : ERR_ARG;
}

int otc_encoder_init(void *mem, size_t mem_bytes, const otc_codec_config_t *cfg)
{
    if (mem == NULL || mem_bytes < otc_encoder_size()) {
        return ERR_ARG;
    }
    if (opus_encoder_init(mem, OTC_CODEC_SAMPLE_RATE, CHANNELS, OPUS_APPLICATION_VOIP) != OPUS_OK) {
        return ERR_ARG;
    }
    return otc_encoder_configure(mem, cfg);
}

int otc_encode(void *enc, const int16_t pcm[OTC_CODEC_FRAME_SAMPLES], uint8_t out[OTC_CODEC_MAX_BYTES])
{
    return opus_encode(enc, pcm, OTC_CODEC_FRAME_SAMPLES, out, OTC_CODEC_MAX_BYTES);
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

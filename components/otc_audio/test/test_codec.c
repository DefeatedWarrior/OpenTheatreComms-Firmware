#include <math.h>
#include <string.h>

#include "otc/codec.h"
#include "otc_test.h"

#define N OTC_CODEC_FRAME_SAMPLES
#define FRAMES 150 /* 3 s */

static uint8_t enc_mem[OTC_ENCODER_BYTES];
static uint8_t dec_mem[3][OTC_DECODER_BYTES];
static int16_t speech[FRAMES * N];

/* Something voice-like: a buzz whose pitch glides and whose loudness comes in syllables,
 * so that guessing a lost frame from the one before it is not good enough. */
static void make_speech(void)
{
    double phase = 0;
    for (int i = 0; i < FRAMES * N; i++) {
        double t = (double)i / OTC_CODEC_SAMPLE_RATE;
        double pitch = 140.0 + 60.0 * sin(2 * M_PI * 1.3 * t) + 25.0 * sin(2 * M_PI * 5.1 * t);
        phase += 2 * M_PI * pitch / OTC_CODEC_SAMPLE_RATE;
        double syllable = 0.55 + 0.45 * sin(2 * M_PI * 3.7 * t);
        double v = 0;
        for (int h = 1; h <= 12; h++) {
            v += sin(h * phase) / h * (h == 3 || h == 4 || h == 9 ? 2.0 : 1.0);
        }
        speech[i] = (int16_t)(5000.0 * syllable * v);
    }
}

static double energy(const int16_t *a, int n)
{
    double e = 0;
    for (int i = 0; i < n; i++) {
        e += (double)a[i] * a[i];
    }
    return e;
}

static double diff_energy(const int16_t *a, const int16_t *b, int n)
{
    double e = 0;
    for (int i = 0; i < n; i++) {
        double d = (double)a[i] - b[i];
        e += d * d;
    }
    return e;
}

static void test_sizes_and_arguments(void)
{
    printf("encoder state %zu bytes (room for %d), decoder state %zu bytes (room for %d)\n",
           otc_encoder_size(), OTC_ENCODER_BYTES, otc_decoder_size(), OTC_DECODER_BYTES);
    CHECK(otc_encoder_size() <= OTC_ENCODER_BYTES);
    CHECK(otc_decoder_size() <= OTC_DECODER_BYTES);
    /* Not wastefully large either: this is static RAM on the pack. */
    CHECK(otc_encoder_size() * 2 > OTC_ENCODER_BYTES);
    CHECK(otc_decoder_size() * 2 > OTC_DECODER_BYTES);

    otc_codec_config_t cfg = OTC_CODEC_CONFIG_DEFAULT;
    CHECK(otc_encoder_init(enc_mem, otc_encoder_size() - 1, &cfg) < 0);
    CHECK(otc_decoder_init(dec_mem[0], otc_decoder_size() - 1) < 0);
    CHECK(otc_encoder_init(NULL, sizeof enc_mem, &cfg) < 0);
    CHECK_EQ(otc_encoder_init(enc_mem, sizeof enc_mem, &cfg), 0);
    cfg.bitrate = 26000; /* would need 65 bytes a frame */
    CHECK(otc_encoder_configure(enc_mem, &cfg) < 0);
    cfg.bitrate = 24000;
    cfg.complexity = 11;
    CHECK(otc_encoder_configure(enc_mem, &cfg) < 0);
    CHECK_EQ(otc_decoder_init(dec_mem[0], sizeof dec_mem[0]), 0);
    int16_t pcm[N];
    CHECK(otc_decode(dec_mem[0], NULL, 0, pcm) < 0);
}

/* Encode, decode, and compare with what went in. */
static void test_round_trip(int bitrate, int expected_bytes)
{
    otc_codec_config_t cfg = OTC_CODEC_CONFIG_DEFAULT;
    cfg.bitrate = bitrate;
    CHECK_EQ(otc_encoder_init(enc_mem, sizeof enc_mem, &cfg), 0);
    CHECK_EQ(otc_decoder_init(dec_mem[0], sizeof dec_mem[0]), 0);
    static int16_t decoded[FRAMES * N];
    int wrong_size = 0;
    for (int f = 0; f < FRAMES; f++) {
        uint8_t pkt[OTC_CODEC_MAX_BYTES];
        int len = otc_encode(enc_mem, &speech[f * N], pkt);
        /* Constant bit rate: every packet the same size, never over the slot's limit. */
        wrong_size += len != expected_bytes;
        CHECK(len > 0 && len <= OTC_CODEC_MAX_BYTES);
        CHECK_EQ(otc_decode(dec_mem[0], pkt, len, &decoded[f * N]), 0);
    }
    CHECK_EQ(wrong_size, 0);

    /* Skip the first half second (the codec settling), then line the output up with the
     * input: the codec delays the sound by a few milliseconds. */
    const int from = 25 * N, span = 100 * N;
    double best = -1;
    int best_lag = 0;
    for (int lag = 0; lag <= 400; lag++) {
        double dot = 0;
        for (int i = 0; i < span; i++) {
            dot += (double)speech[from + i] * decoded[from + i + lag];
        }
        double c = dot / sqrt(energy(&speech[from], span) * energy(&decoded[from + lag], span));
        if (c > best) {
            best = c;
            best_lag = lag;
        }
    }
    double level = energy(&decoded[from + best_lag], span) / energy(&speech[from], span);
    printf("%d b/s: %d bytes a frame, delay %.1f ms, similarity %.2f, level ratio %.2f\n", bitrate,
           expected_bytes, best_lag / 16.0, best, level);
    CHECK(best > 0.8);                   /* recognisably the same waveform */
    CHECK(level > 0.6 && level < 1.6);   /* at about the same loudness */
    CHECK(best_lag >= 40 && best_lag <= 240); /* 2.5 to 15 ms of codec delay */
}

/* Lose every tenth frame. One decoder hears everything (the reference), one recovers each
 * lost frame from the packet after it, one can only conceal. Recovery must land closer to
 * the reference than concealment does, or the redundancy is not earning its bits. */
static void test_loss_recovery(void)
{
    otc_codec_config_t cfg = OTC_CODEC_CONFIG_DEFAULT; /* recovery on, 10 % expected loss */
    CHECK_EQ(otc_encoder_init(enc_mem, sizeof enc_mem, &cfg), 0);
    for (int d = 0; d < 3; d++) {
        CHECK_EQ(otc_decoder_init(dec_mem[d], sizeof dec_mem[d]), 0);
    }
    static uint8_t pkts[FRAMES][OTC_CODEC_MAX_BYTES];
    static int lens[FRAMES];
    for (int f = 0; f < FRAMES; f++) {
        lens[f] = otc_encode(enc_mem, &speech[f * N], pkts[f]);
    }
    double err_recover = 0, err_conceal = 0, lost_energy = 0;
    int lost = 0;
    for (int f = 0; f + 1 < FRAMES; f++) {
        int16_t ref[N], rec[N], con[N];
        CHECK_EQ(otc_decode(dec_mem[0], pkts[f], lens[f], ref), 0);
        if (f >= 30 && f % 10 == 5) {
            CHECK_EQ(otc_decode_recover(dec_mem[1], pkts[f + 1], lens[f + 1], rec), 0);
            CHECK_EQ(otc_decode_lost(dec_mem[2], con), 0);
            err_recover += diff_energy(rec, ref, N);
            err_conceal += diff_energy(con, ref, N);
            lost_energy += energy(ref, N);
            lost++;
        } else {
            CHECK_EQ(otc_decode(dec_mem[1], pkts[f], lens[f], rec), 0);
            CHECK_EQ(otc_decode(dec_mem[2], pkts[f], lens[f], con), 0);
        }
    }
    printf("%d lost frames: error after recovery %.0f %% of the signal, after concealment %.0f %%\n",
           lost, 100 * err_recover / lost_energy, 100 * err_conceal / lost_energy);
    CHECK(lost >= 10);
    CHECK(err_recover < err_conceal);

    /* A long outage: concealment must fade away, not drone on at full level. (Opus leaves a
     * little background noise rather than dead silence; the playout buffer cuts to silence
     * itself after a few lost frames.) */
    int16_t pcm[N];
    for (int i = 0; i < 25; i++) {
        CHECK_EQ(otc_decode_lost(dec_mem[2], pcm), 0);
    }
    double faded = energy(pcm, N) / N, normal = lost_energy / lost / N;
    printf("after half a second of loss: %.2f %% of the speech level remains\n", 100 * sqrt(faded / normal));
    CHECK(faded < 0.01 * normal); /* under a tenth of the amplitude */
    /* With no next packet to hand, "recover" quietly falls back to concealment. */
    CHECK_EQ(otc_decode_recover(dec_mem[1], NULL, 0, pcm), 0);
}

int main(void)
{
    make_speech();
    test_sizes_and_arguments();
    test_round_trip(24000, 60);
    test_round_trip(16000, 40);
    test_round_trip(25600, 64);
    test_loss_recovery();
    return TEST_RESULT();
}

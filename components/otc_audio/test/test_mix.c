#include <math.h>
#include <string.h>

#include "otc/mix.h"
#include "otc_test.h"

#define N OTC_CODEC_FRAME_SAMPLES

static int16_t tone_a[N], tone_b[N], loud[N], out[N];

static void make_signals(void)
{
    for (int i = 0; i < N; i++) {
        tone_a[i] = (int16_t)(6000 * sin(2 * M_PI * 300 * i / 16000.0));
        tone_b[i] = (int16_t)(4000 * sin(2 * M_PI * 520 * i / 16000.0));
        loud[i] = (int16_t)(30000 * sin(2 * M_PI * 250 * i / 16000.0));
    }
}

static otc_mix_listener_t listener(uint8_t id, uint8_t own, uint16_t channels)
{
    otc_mix_listener_t l = {.id = id, .own_source = own, .listen_channels = channels,
                            .limiter_gain = OTC_MIX_UNITY};
    for (int c = 0; c < OTC_MIX_CHANNELS; c++) {
        l.gain[c] = OTC_MIX_UNITY;
    }
    return l;
}

static int peak(const int16_t *a)
{
    int p = 0;
    for (int i = 0; i < N; i++) {
        int v = a[i] < 0 ? -a[i] : a[i];
        p = v > p ? v : p;
    }
    return p;
}

static void test_levels(void)
{
    CHECK_EQ(otc_mix_level_gain(0), 0);
    CHECK_EQ(otc_mix_level_gain(15), OTC_MIX_UNITY);
    CHECK_EQ(otc_mix_level_gain(200), OTC_MIX_UNITY);
    for (int level = 1; level <= 15; level++) {
        /* 2 dB a step down from full. */
        double want = OTC_MIX_UNITY * pow(10.0, -2.0 * (15 - level) / 20.0);
        CHECK(fabs(otc_mix_level_gain((uint8_t)level) - want) < 1.0);
    }
}

static void test_routing(void)
{
    /* Source 0 is pack A on channel 0. Source 1 is pack B on channels 1 and 2. */
    otc_mix_source_t src[2] = {
        {.pcm = tone_a, .talk_channels = 1u << 0, .private_to = OTC_MIX_NOBODY},
        {.pcm = tone_b, .talk_channels = (1u << 1) | (1u << 2), .private_to = OTC_MIX_NOBODY},
    };
    uint16_t active;

    /* A listener on channel 0 hears A exactly as sent. */
    otc_mix_listener_t l = listener(10, OTC_MIX_NOBODY, 1u << 0);
    CHECK(otc_mix(src, 2, &l, out, &active));
    CHECK(memcmp(out, tone_a, sizeof out) == 0);
    CHECK_EQ(active, 1u << 0);

    /* Pack A itself, listening to its own channel, hears nothing: no echo of its own voice. */
    l = listener(11, 0, 1u << 0);
    memset(out, 0x11, sizeof out);
    CHECK(!otc_mix(src, 2, &l, out, &active));
    CHECK_EQ(peak(out), 0);
    CHECK_EQ(active, 0);

    /* Listening to nothing that is in use: silence, and "nothing to hear". */
    l = listener(12, OTC_MIX_NOBODY, 1u << 5);
    CHECK(!otc_mix(src, 2, &l, out, &active));
    CHECK_EQ(peak(out), 0);

    /* B talks on two channels this listener has, at different levels: heard once, at the
     * louder level, not twice. */
    l = listener(13, OTC_MIX_NOBODY, (1u << 1) | (1u << 2));
    l.gain[1] = OTC_MIX_UNITY / 4;
    l.gain[2] = OTC_MIX_UNITY / 2;
    CHECK(otc_mix(src, 2, &l, out, &active));
    CHECK_EQ(active, (1u << 1) | (1u << 2));
    int wrong = 0;
    for (int i = 0; i < N; i++) {
        wrong += out[i] != (tone_b[i] * (OTC_MIX_UNITY / 2)) >> 12;
    }
    CHECK_EQ(wrong, 0);

    /* Both talkers at once: the sum. */
    l = listener(14, OTC_MIX_NOBODY, 0x0007);
    CHECK(otc_mix(src, 2, &l, out, &active));
    wrong = 0;
    for (int i = 0; i < N; i++) {
        wrong += out[i] != tone_a[i] + tone_b[i];
    }
    CHECK_EQ(wrong, 0);

    /* A channel turned right down is not heard, though it still shows as active. */
    l = listener(15, OTC_MIX_NOBODY, 1u << 0);
    l.gain[0] = 0;
    CHECK(!otc_mix(src, 2, &l, out, &active));
    CHECK_EQ(active, 1u << 0);

    /* A silent source and an empty list are both fine. */
    src[0].pcm = NULL;
    l = listener(16, OTC_MIX_NOBODY, 1u << 0);
    CHECK(!otc_mix(src, 2, &l, out, &active));
    CHECK(!otc_mix(src, 0, &l, out, NULL));
}

static void test_private(void)
{
    /* Pack A replies privately to listener 21, on no channel at all. */
    otc_mix_source_t src[1] = {{.pcm = tone_a, .talk_channels = 0, .private_to = 21}};
    otc_mix_listener_t target = listener(21, OTC_MIX_NOBODY, 1u << 3);
    otc_mix_listener_t other = listener(22, OTC_MIX_NOBODY, 1u << 3);
    CHECK(otc_mix(src, 1, &target, out, NULL));
    CHECK(memcmp(out, tone_a, sizeof out) == 0);
    CHECK(!otc_mix(src, 1, &other, out, NULL));
    /* Even with the shared channel turned down, a private call comes through at full level. */
    src[0].talk_channels = 1u << 3;
    target.gain[3] = OTC_MIX_UNITY / 8;
    CHECK(otc_mix(src, 1, &target, out, NULL));
    CHECK(memcmp(out, tone_a, sizeof out) == 0);
}

static void test_limiter(void)
{
    /* Three loud talkers in step add up to nearly three times full scale. */
    otc_mix_source_t src[3];
    for (int s = 0; s < 3; s++) {
        src[s] = (otc_mix_source_t){.pcm = loud, .talk_channels = 1, .private_to = OTC_MIX_NOBODY};
    }
    otc_mix_listener_t l = listener(30, OTC_MIX_NOBODY, 1);
    int wrapped = 0;
    for (int frame = 0; frame < 5; frame++) {
        CHECK(otc_mix(src, 3, &l, out, NULL));
        CHECK(peak(out) <= 32767);
        /* The output must keep the sign of the input: a wrapped sum would flip it. */
        for (int i = 0; i < N; i++) {
            wrapped += (loud[i] > 500 && out[i] < 0) || (loud[i] < -500 && out[i] > 0);
        }
    }
    CHECK_EQ(wrapped, 0);
    CHECK(l.limiter_gain < OTC_MIX_UNITY / 2); /* turned down to about a third */
    /* From the second frame on the gain is settled and the tone is clean, not clipped:
     * its shape matches the input's. */
    CHECK(otc_mix(src, 3, &l, out, NULL));
    int clipped = 0;
    for (int i = 0; i < N; i++) {
        clipped += out[i] == 32767 || out[i] == -32767;
    }
    CHECK(clipped <= 3);
    CHECK(peak(out) > 30000); /* and it uses the range rather than being over-attenuated */

    /* Back to one quiet talker: the gain comes back up over a few frames, not in a jump. */
    otc_mix_source_t quiet[1] = {{.pcm = tone_a, .talk_channels = 1, .private_to = OTC_MIX_NOBODY}};
    int32_t before = l.limiter_gain;
    CHECK(otc_mix(quiet, 1, &l, out, NULL));
    CHECK(l.limiter_gain > before && l.limiter_gain < OTC_MIX_UNITY);
    for (int frame = 0; frame < 60; frame++) {
        otc_mix(quiet, 1, &l, out, NULL);
    }
    CHECK_EQ(l.limiter_gain, OTC_MIX_UNITY);
    CHECK(memcmp(out, tone_a, sizeof out) == 0);
}

int main(void)
{
    make_signals();
    test_levels();
    test_routing();
    test_private();
    test_limiter();
    return TEST_RESULT();
}

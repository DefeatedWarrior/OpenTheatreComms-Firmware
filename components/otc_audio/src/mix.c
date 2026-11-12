#include "otc/mix.h"

#include <string.h>

#define N OTC_CODEC_FRAME_SAMPLES
#define FULL_SCALE 32767

uint16_t otc_mix_level_gain(uint8_t level)
{
    /* 4096 x 10^(-2 dB x (15 - level) / 20), level 1..15; level 0 is off. */
    static const uint16_t table[OTC_MIX_LEVELS] = {0,    163,  205,  258,  325,  410,  516,  649,
                                                   817,  1029, 1295, 1631, 2053, 2584, 3254, 4096};
    return table[level < OTC_MIX_LEVELS ? level : OTC_MIX_LEVELS - 1];
}

bool otc_mix(const otc_mix_source_t *sources, int n_sources, otc_mix_listener_t *listener,
             int16_t out[N], uint16_t *active)
{
    static int32_t sum[N]; /* not re-entrant: one mixer task */
    bool heard = false;
    uint16_t active_channels = 0;
    memset(sum, 0, sizeof sum);

    for (int s = 0; s < n_sources; s++) {
        const otc_mix_source_t *src = &sources[s];
        if (src->pcm == NULL || s == listener->own_source) {
            continue;
        }
        uint16_t shared = src->talk_channels & listener->listen_channels;
        active_channels |= shared;
        /* Heard once, at the loudest of the channels in common. */
        int32_t gain = 0;
        for (int c = 0; c < OTC_MIX_CHANNELS; c++) {
            if ((shared >> c) & 1u && listener->gain[c] > gain) {
                gain = listener->gain[c];
            }
        }
        if (src->private_to != OTC_MIX_NOBODY && src->private_to == listener->id && gain < OTC_MIX_UNITY) {
            gain = OTC_MIX_UNITY;
        }
        if (gain == 0) {
            continue;
        }
        heard = true;
        for (int i = 0; i < N; i++) {
            sum[i] += (src->pcm[i] * gain) >> 12;
        }
    }
    if (active != NULL) {
        *active = active_channels;
    }
    if (!heard) {
        memset(out, 0, N * sizeof out[0]);
        /* Let the limiter recover while there is nothing to limit. */
        listener->limiter_gain = OTC_MIX_UNITY;
        return false;
    }

    /* Limiter: several people talking at once can add up past full scale. Rather than clip,
     * turn the whole frame down just enough, sliding from the last frame's gain to this
     * one's so there is no step, and recover slowly afterwards. */
    int32_t peak = 0;
    for (int i = 0; i < N; i++) {
        int32_t a = sum[i] < 0 ? -sum[i] : sum[i];
        if (a > peak) {
            peak = a;
        }
    }
    int32_t start = listener->limiter_gain > 0 ? listener->limiter_gain : OTC_MIX_UNITY;
    int32_t target = OTC_MIX_UNITY;
    if (peak > FULL_SCALE) {
        target = (int32_t)(((int64_t)FULL_SCALE << 12) / peak);
    }
    if (target > start) {
        /* Recover by at most 1/8 of the way per frame (about 3 dB in 100 ms). */
        target = start + (target - start + 7) / 8;
    }
    for (int i = 0; i < N; i++) {
        int32_t gain = start + (int32_t)(((int64_t)(target - start) * i) / (N - 1));
        int32_t v = (int32_t)(((int64_t)sum[i] * gain) >> 12);
        /* The slide starts from the old gain, so the first samples of a sudden peak can
         * still be over: those few are clipped. */
        out[i] = (int16_t)(v > FULL_SCALE ? FULL_SCALE : v < -FULL_SCALE ? -FULL_SCALE : v);
    }
    listener->limiter_gain = target;
    return true;
}

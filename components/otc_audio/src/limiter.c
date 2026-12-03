#include "otc/limiter.h"

#include <math.h>
#include <string.h>

#define L OTC_LIMITER_LOOKAHEAD

/* Below this much gain reduction a sample does not count as limited: 1 dB. */
#define LIMITED_RATIO 0.891f

void otc_limiter_set_boost(otc_limiter_t *l, int boost_db)
{
    if (boost_db < 0) {
        boost_db = 0;
    } else if (boost_db > OTC_LIMITER_BOOST_MAX_DB) {
        boost_db = OTC_LIMITER_BOOST_MAX_DB;
    }
    l->boost = powf(10.0f, (float)boost_db / 20.0f);
}

void otc_limiter_init(otc_limiter_t *l, int sample_rate, int boost_db)
{
    memset(l, 0, sizeof *l);
    for (int i = 0; i < L; i++) {
        l->need[i] = 1.0f;
        l->held[i] = 1.0f;
    }
    l->sum = (float)L;
    l->gain = 1.0f;
    /* The gain closes 1 - 1/e of its gap to unity in the release time. */
    l->release = 1.0f - expf(-1000.0f / ((float)OTC_LIMITER_RELEASE_MS * (float)sample_rate));
    otc_limiter_set_boost(l, boost_db);
}

/*
 * For the sample that came in L - 1 samples ago, at the moment it goes out:
 *   need[k]  the gain sample k needs to stay under the ceiling;
 *   held[k]  the smallest need of samples k - L + 1 .. k;
 *   avg      the mean of held over the last L samples.
 * Every held value in that mean covers the outgoing sample, so each is at most its need,
 * and so is their mean: the outgoing sample can never pass the ceiling. And because it is
 * a mean of L values, the gain moves down as a ramp over L samples, not as a step.
 */
void otc_limiter_run(otc_limiter_t *l, int16_t *pcm, int n)
{
    const float ceiling = (float)OTC_LIMITER_CEILING;
    uint32_t limited = 0;
    for (int i = 0; i < n; i++) {
        int p = l->pos;
        float x = (float)pcm[i] * l->boost;
        float a = fabsf(x);
        /* The oldest sample in the ring is the one that goes out now (L - 1 behind). */
        int out = (p + 1) % L;
        float y = l->x[out];
        l->x[p] = x;
        l->need[p] = a > ceiling ? ceiling / a : 1.0f;
        float h = 1.0f;
        for (int k = 0; k < L; k++) {
            h = l->need[k] < h ? l->need[k] : h;
        }
        l->sum += h - l->held[p];
        l->held[p] = h;
        float avg = l->sum / (float)L;
        /* Down as fast as the mean says; back up slowly. */
        float g = l->gain + (avg - l->gain) * l->release;
        g = avg < g ? avg : g;
        l->gain = g;
        limited += g < LIMITED_RATIO;
        y *= g;
        /* Rounding error in the running sum can never add up to a whole step, but keep
         * the promise anyway. */
        y = y > ceiling ? ceiling : y < -ceiling ? -ceiling : y;
        pcm[i] = (int16_t)lrintf(y);
        l->pos = (p + 1) % L;
    }
    l->limited += limited;
}

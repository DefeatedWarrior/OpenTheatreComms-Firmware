/* The mic boost and peak limiter (limiter.h). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "otc/limiter.h"
#include "otc_test.h"

#define RATE 16000
#define PI 3.14159265358979
#define DELAY (OTC_LIMITER_LOOKAHEAD - 1) /* samples the output lags the input */

static int16_t buf[RATE * 2];

static void sine(int16_t *out, int n, double amplitude, double hz, int phase0)
{
    for (int i = 0; i < n; i++) {
        out[i] = (int16_t)lrint(amplitude * sin(2 * PI * hz * (double)(i + phase0) / RATE));
    }
}

static int peak(const int16_t *x, int n)
{
    int p = 0;
    for (int i = 0; i < n; i++) {
        int a = abs(x[i]);
        p = a > p ? a : p;
    }
    return p;
}

/* How far `y` is from the best-scaled copy of `x`, as a fraction of y's energy. */
static double shape_error(const int16_t *x, const int16_t *y, int n)
{
    double xy = 0, xx = 0, yy = 0;
    for (int i = 0; i < n; i++) {
        xy += (double)x[i] * y[i];
        xx += (double)x[i] * x[i];
        yy += (double)y[i] * y[i];
    }
    double k = xy / xx, err = 0;
    for (int i = 0; i < n; i++) {
        double d = y[i] - k * x[i];
        err += d * d;
    }
    return err / yy;
}

/* With no boost and nothing loud, every sample comes out exactly as it went in, late by the
 * look-ahead, with silence before it. */
static void test_transparent(void)
{
    otc_limiter_t l;
    otc_limiter_init(&l, RATE, 0);
    static int16_t ref[RATE];
    sine(ref, RATE, 8000, 440, 0);
    sine(buf, RATE, 8000, 440, 0);
    otc_limiter_run(&l, buf, RATE);
    int diff = 0;
    for (int i = 0; i < RATE; i++) {
        diff += buf[i] != (i < DELAY ? 0 : ref[i - DELAY]);
    }
    CHECK_EQ(diff, 0);
    CHECK_EQ(l.limited, 0);
}

/* 12 dB of boost on quiet speech-level audio: four times louder, still undistorted. */
static void test_boost(void)
{
    otc_limiter_t l;
    otc_limiter_init(&l, RATE, 12);
    sine(buf, RATE, 1000, 300, 0);
    otc_limiter_run(&l, buf, RATE);
    int p = peak(buf, RATE);
    printf("12 dB boost: peak 1000 -> %d\n", p);
    CHECK(p >= 3970 && p <= 3995);
    CHECK_EQ(l.limited, 0);
}

/* A full-scale shout with 12 dB of boost: nothing over the ceiling, ever, and the
 * waveform keeps its shape once the gain has settled. */
static void test_shout(void)
{
    otc_limiter_t l;
    otc_limiter_init(&l, RATE, 12);
    static int16_t ref[RATE];
    sine(ref, RATE, 32767, 300, 0);
    sine(buf, RATE, 32767, 300, 0);
    otc_limiter_run(&l, buf, RATE);
    int p = peak(buf, RATE);
    double err = shape_error(&ref[RATE / 10 - DELAY], &buf[RATE / 10], RATE - RATE / 10);
    printf("full-scale input, 12 dB boost: output peak %d (ceiling %d), shape error %.4f %%\n", p,
           OTC_LIMITER_CEILING, 100 * err);
    CHECK(p <= OTC_LIMITER_CEILING);
    CHECK(p >= OTC_LIMITER_CEILING - 200); /* held at the ceiling, not crushed */
    CHECK(err < 0.001);                     /* under 0.1 %: no audible distortion */
    CHECK(l.limited > RATE / 2);
}

/* Goertzel: the level of one frequency in `x`. */
static double tone_level(const int16_t *x, int n, double hz)
{
    double w = 2 * PI * hz / RATE, c = 2 * cos(w), s1 = 0, s2 = 0;
    for (int i = 0; i < n; i++) {
        double s0 = x[i] + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / n;
}

/* Speech-like: syllables that swell from nothing to full scale in 40 ms and fade, 5 a
 * second, with 12 dB of boost. Every onset drives the limiter; it must turn the gain down
 * without flattening the waves. A limiter that clips shows as runs of samples stuck at the
 * ceiling and as odd harmonics. */
static void test_syllables(void)
{
    otc_limiter_t l;
    otc_limiter_init(&l, RATE, 12);
    const double hz = 250;
    for (int i = 0; i < RATE; i++) {
        double t = (double)(i % 3200) / RATE; /* 200 ms syllables */
        double env = t < 0.04 ? t / 0.04 : t < 0.12 ? 1.0 : t < 0.16 ? (0.16 - t) / 0.04 : 0.0;
        buf[i] = (int16_t)lrint(30000 * env * sin(2 * PI * hz * i / RATE));
    }
    otc_limiter_run(&l, buf, RATE);
    int run = 0, longest = 0;
    for (int i = 0; i < RATE; i++) {
        run = abs(buf[i]) >= OTC_LIMITER_CEILING - 40 ? run + 1 : 0;
        longest = run > longest ? run : longest;
    }
    double third = tone_level(buf, RATE, 3 * hz) / tone_level(buf, RATE, hz);
    printf("syllables, 12 dB boost: peak %d, longest run at the ceiling %d samples, 3rd harmonic %.2f %%\n",
           peak(buf, RATE), longest, 100 * third);
    CHECK(peak(buf, RATE) <= OTC_LIMITER_CEILING);
    CHECK(longest <= 3);   /* a 250 Hz wave spends about 3 samples within 0.2 % of its crest */
    CHECK(third < 0.001);  /* under 0.1 % (the instant-attack version made 0.5 %) */
}

/* Even the worst input (alternating full-scale samples, 24 dB boost) stays under the
 * ceiling. */
static void test_worst(void)
{
    otc_limiter_t l;
    otc_limiter_init(&l, RATE, 99); /* clamped to the maximum */
    for (int i = 0; i < RATE; i++) {
        buf[i] = (int16_t)(i & 1 ? 32767 : -32768);
    }
    otc_limiter_run(&l, buf, RATE);
    CHECK(peak(buf, RATE) <= OTC_LIMITER_CEILING);
    otc_limiter_init(&l, RATE, -5); /* clamped to 0 dB */
    CHECK(l.boost == 1.0f);
}

/* After a shout, quiet speech gets its full boost back within half a second. */
static void test_recovery(void)
{
    otc_limiter_t l;
    otc_limiter_init(&l, RATE, 12);
    sine(buf, RATE / 4, 32767, 300, 0);
    otc_limiter_run(&l, buf, RATE / 4);
    sine(buf, RATE, 1000, 300, 0);
    otc_limiter_run(&l, buf, RATE);
    int soon = peak(&buf[DELAY], RATE / 20);         /* the first 50 ms after the shout is out */
    int later = peak(&buf[RATE / 2], RATE / 20);      /* 500 ms on */
    int settled = peak(&buf[RATE - RATE / 20], RATE / 20);
    printf("after a shout: quiet audio at %d right away, %d after 0.5 s, %d after 1 s (full boost 3981)\n",
           soon, later, settled);
    CHECK(soon < 2000);    /* still turned down: no pumping straight back up */
    CHECK(later > 3700);
    CHECK(settled > 3950);
}

int main(void)
{
    test_transparent();
    test_boost();
    test_shout();
    test_syllables();
    test_worst();
    test_recovery();
    return TEST_RESULT();
}

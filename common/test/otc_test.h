/* Minimal test helpers for the host unit tests: no framework to install. */
#ifndef OTC_TEST_H
#define OTC_TEST_H

#include <stdio.h>

static int otc_checks;
static int otc_failures;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        otc_checks++;                                                               \
        if (!(cond)) {                                                              \
            otc_failures++;                                                         \
            fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                           \
    } while (0)

#define CHECK_EQ(got, want)                                                         \
    do {                                                                            \
        long long otc_got = (long long)(got);                                       \
        long long otc_want = (long long)(want);                                     \
        otc_checks++;                                                               \
        if (otc_got != otc_want) {                                                  \
            otc_failures++;                                                         \
            fprintf(stderr, "%s:%d: FAILED: %s is %lld, expected %lld (%s)\n",      \
                    __FILE__, __LINE__, #got, otc_got, otc_want, #want);            \
        }                                                                           \
    } while (0)

#define TEST_RESULT()                                                               \
    (printf("%s: %d checks, %d failed\n", __FILE__, otc_checks, otc_failures),      \
     otc_failures ? 1 : 0)

/* Small deterministic random numbers for the tests. */
static inline unsigned otc_test_rand(unsigned *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state >> 8;
}

#endif /* OTC_TEST_H */

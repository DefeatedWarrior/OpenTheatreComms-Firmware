#include "otc/hop.h"

#include <stddef.h>

uint32_t otc_band_freq_hz(const otc_band_t *band, uint8_t channel)
{
    if (band == NULL || channel >= band->count) {
        return 0;
    }
    return band->first_hz + (uint32_t)channel * band->step_hz;
}

/* A well-mixed 32-bit hash (Chris Wellons' "lowbias32"). The Go server uses the same one. */
static uint32_t mix32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

uint32_t otc_hop_seed(uint16_t net_id, uint8_t cell_id)
{
    return mix32(((uint32_t)net_id << 8 | cell_id) ^ 0x6f746321u); /* "otc!" */
}

/* The shuffled channel order for one run of n frames (a Fisher-Yates shuffle). */
static void shuffle(uint8_t *perm, uint8_t n, uint32_t seed, uint32_t run)
{
    for (uint8_t i = 0; i < n; i++) {
        perm[i] = i;
    }
    uint32_t state = mix32(seed ^ mix32(run + 0x9e3779b9u));
    for (uint8_t i = (uint8_t)(n - 1u); i > 0u; i--) {
        state = mix32(state + i);
        uint8_t j = (uint8_t)(state % (uint32_t)(i + 1u));
        uint8_t tmp = perm[i];
        perm[i] = perm[j];
        perm[j] = tmp;
    }
}

uint8_t otc_hop_channel(uint32_t seed, uint32_t frame, uint8_t n)
{
    if (n <= 1u) {
        return 0;
    }
    if (n > OTC_HOP_MAX_CHANNELS) {
        n = OTC_HOP_MAX_CHANNELS;
    }
    if (n == 2u) {
        return (uint8_t)(frame & 1u);
    }
    uint32_t run = frame / n;
    uint8_t pos = (uint8_t)(frame % n);
    uint8_t perm[OTC_HOP_MAX_CHANNELS];
    shuffle(perm, n, seed, run);
    if (run > 0u) {
        /* If this run would start on the channel the last run ended on, swap its first two
         * entries. The swap never touches a run's last entry (n >= 3), so the rule can be
         * applied to each run independently. */
        uint8_t prev[OTC_HOP_MAX_CHANNELS];
        shuffle(prev, n, seed, run - 1u);
        if (perm[0] == prev[n - 1u]) {
            uint8_t tmp = perm[0];
            perm[0] = perm[1];
            perm[1] = tmp;
        }
    }
    return perm[pos];
}

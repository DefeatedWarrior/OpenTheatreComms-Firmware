#include "otc/mac.h"

/* SipHash-2-4 (Aumasson and Bernstein), written from the published algorithm. */

static uint64_t rotl(uint64_t x, int b)
{
    return (x << b) | (x >> (64 - b));
}

static uint64_t load64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) {
        v = (v << 8) | p[i];
    }
    return v;
}

#define SIPROUND                                                                                   \
    do {                                                                                           \
        v0 += v1;                                                                                  \
        v1 = rotl(v1, 13);                                                                         \
        v1 ^= v0;                                                                                  \
        v0 = rotl(v0, 32);                                                                         \
        v2 += v3;                                                                                  \
        v3 = rotl(v3, 16);                                                                         \
        v3 ^= v2;                                                                                  \
        v0 += v3;                                                                                  \
        v3 = rotl(v3, 21);                                                                         \
        v3 ^= v0;                                                                                  \
        v2 += v1;                                                                                  \
        v1 = rotl(v1, 17);                                                                         \
        v1 ^= v2;                                                                                  \
        v2 = rotl(v2, 32);                                                                         \
    } while (0)

uint64_t otc_siphash24(const uint8_t key[16], const uint8_t *data, size_t len)
{
    uint64_t k0 = load64(key);
    uint64_t k1 = load64(key + 8);
    uint64_t v0 = 0x736f6d6570736575ull ^ k0;
    uint64_t v1 = 0x646f72616e646f6dull ^ k1;
    uint64_t v2 = 0x6c7967656e657261ull ^ k0;
    uint64_t v3 = 0x7465646279746573ull ^ k1;

    size_t blocks = len / 8u;
    for (size_t i = 0; i < blocks; i++) {
        uint64_t m = load64(data + 8u * i);
        v3 ^= m;
        SIPROUND;
        SIPROUND;
        v0 ^= m;
    }

    /* Last block: the remaining 0..7 bytes, with the message length in the top byte. */
    uint64_t b = (uint64_t)(len & 0xffu) << 56;
    const uint8_t *tail = data + 8u * blocks;
    for (size_t i = 0; i < (len & 7u); i++) {
        b |= (uint64_t)tail[i] << (8u * i);
    }
    v3 ^= b;
    SIPROUND;
    SIPROUND;
    v0 ^= b;

    v2 ^= 0xffu;
    SIPROUND;
    SIPROUND;
    SIPROUND;
    SIPROUND;
    return v0 ^ v1 ^ v2 ^ v3;
}

uint32_t otc_mac32(const uint8_t key[16], const uint8_t *data, size_t len)
{
    return (uint32_t)otc_siphash24(key, data, len);
}

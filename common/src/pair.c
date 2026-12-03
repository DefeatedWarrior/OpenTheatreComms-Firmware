#include "otc/pair.h"

#include <string.h>

#include "otc/crypto.h"

/* ================= SHA-256 (FIPS 180-4) ================= */

static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static uint32_t ror(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32u - n));
}

static void sha_block(otc_sha256_t *s, const uint8_t *p)
{
    uint32_t w[64];
    for (unsigned i = 0; i < 16; i++) {
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    }
    for (unsigned i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (unsigned i = 0; i < 64; i++) {
        uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

void otc_sha256_init(otc_sha256_t *s)
{
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(s->h, iv, sizeof iv);
    s->bytes = 0;
    s->used = 0;
}

void otc_sha256_update(otc_sha256_t *s, const void *data, size_t len)
{
    const uint8_t *p = data;
    s->bytes += len;
    while (len > 0u) {
        size_t n = 64u - s->used;
        n = n < len ? n : len;
        memcpy(s->buf + s->used, p, n);
        s->used = (uint8_t)(s->used + n);
        p += n;
        len -= n;
        if (s->used == 64u) {
            sha_block(s, s->buf);
            s->used = 0;
        }
    }
}

void otc_sha256_final(otc_sha256_t *s, uint8_t out[32])
{
    uint64_t bits = s->bytes * 8u;
    uint8_t pad = 0x80;
    otc_sha256_update(s, &pad, 1);
    pad = 0;
    while (s->used != 56u) {
        otc_sha256_update(s, &pad, 1);
    }
    uint8_t len[8];
    for (unsigned i = 0; i < 8; i++) {
        len[i] = (uint8_t)(bits >> (56u - 8u * i));
    }
    otc_sha256_update(s, len, 8);
    for (unsigned i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)s->h[i];
    }
}

void otc_sha256(const void *data, size_t len, uint8_t out[32])
{
    otc_sha256_t s;
    otc_sha256_init(&s);
    otc_sha256_update(&s, data, len);
    otc_sha256_final(&s, out);
}

/* ================= X25519 (RFC 7748) =================
 * Field elements mod 2^255 - 19 as 16 limbs of 16 bits in int64_t, as in TweetNaCl: plain,
 * small and constant-time (no branches or table look-ups on secret data). */

typedef int64_t gf[16];

static void carry(gf o)
{
    for (int i = 0; i < 16; i++) {
        o[i] += 65536;
        int64_t c = o[i] >> 16; /* arithmetic shift: every supported compiler */
        if (i < 15) {
            o[i + 1] += c - 1;
        } else {
            o[0] += 38 * (c - 1);
        }
        o[i] -= c * 65536;
    }
}

/* Swap p and q if b is 1, without a branch. */
static void cswap(gf p, gf q, int64_t b)
{
    int64_t mask = -b;
    for (int i = 0; i < 16; i++) {
        int64_t t = mask & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

static void pack(uint8_t o[32], const gf n)
{
    gf m, t;
    memcpy(t, n, sizeof t);
    carry(t);
    carry(t);
    carry(t);
    for (int j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        int64_t b = (m[15] >> 16) & 1;
        m[14] &= 0xffff;
        cswap(t, m, 1 - b);
    }
    for (int i = 0; i < 16; i++) {
        o[2 * i] = (uint8_t)(t[i] & 0xff);
        o[2 * i + 1] = (uint8_t)((t[i] >> 8) & 0xff);
    }
}

static void unpack(gf o, const uint8_t n[32])
{
    for (int i = 0; i < 16; i++) {
        o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    }
    o[15] &= 0x7fff;
}

static void add(gf o, const gf a, const gf b)
{
    for (int i = 0; i < 16; i++) {
        o[i] = a[i] + b[i];
    }
}

static void sub(gf o, const gf a, const gf b)
{
    for (int i = 0; i < 16; i++) {
        o[i] = a[i] - b[i];
    }
}

static void mul(gf o, const gf a, const gf b)
{
    int64_t t[31] = {0};
    for (int i = 0; i < 16; i++) {
        for (int j = 0; j < 16; j++) {
            t[i + j] += a[i] * b[j];
        }
    }
    for (int i = 0; i < 15; i++) {
        t[i] += 38 * t[i + 16];
    }
    memcpy(o, t, 16 * sizeof t[0]);
    carry(o);
    carry(o);
}

static void sq(gf o, const gf a)
{
    mul(o, a, a);
}

/* 1/i = i^(p-2). */
static void inverse(gf o, const gf in)
{
    gf c;
    memcpy(c, in, sizeof c);
    for (int a = 253; a >= 0; a--) {
        sq(c, c);
        if (a != 2 && a != 4) {
            mul(c, c, in);
        }
    }
    memcpy(o, c, sizeof c);
}

void otc_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32])
{
    static const gf a24 = {0xdb41, 1}; /* 121665 */
    uint8_t z[32];
    memcpy(z, scalar, 32);
    z[31] = (uint8_t)((z[31] & 127) | 64);
    z[0] &= 248;
    gf x, a = {1}, b, c = {0}, d = {1}, e, f;
    unpack(x, point);
    memcpy(b, x, sizeof b);
    for (int i = 254; i >= 0; i--) {
        int64_t r = (z[i >> 3] >> (i & 7)) & 1;
        cswap(a, b, r);
        cswap(c, d, r);
        add(e, a, c);
        sub(a, a, c);
        add(c, b, d);
        sub(b, b, d);
        sq(d, e);
        sq(f, a);
        mul(a, c, a);
        mul(c, b, e);
        add(e, a, c);
        sub(a, a, c);
        sq(b, a);
        sub(c, d, f);
        mul(a, c, a24);
        add(a, a, d);
        mul(c, c, a);
        mul(a, d, f);
        mul(d, b, x);
        sq(b, e);
        cswap(a, b, r);
        cswap(c, d, r);
    }
    inverse(c, c);
    mul(a, a, c);
    pack(out, a);
}

void otc_x25519_public(uint8_t pub[32], const uint8_t priv[32])
{
    static const uint8_t nine[32] = {9};
    otc_x25519(pub, priv, nine);
}

/* ================= Pairing ================= */

bool otc_pair_derive(const uint8_t shared[32], const uint8_t base_pub[32], const uint8_t pack_pub[32],
                     uint8_t key[OTC_KEY_BYTES], uint16_t *code)
{
    uint8_t any = 0;
    for (unsigned i = 0; i < 32; i++) {
        any |= shared[i];
    }
    if (any == 0u) {
        return false; /* a low-order public key: refuse rather than use a known secret */
    }
    static const char label[] = "OTC pair 0";
    uint8_t h[32];
    otc_sha256_t s;
    otc_sha256_init(&s);
    otc_sha256_update(&s, label, sizeof label - 1);
    otc_sha256_update(&s, shared, 32);
    otc_sha256_update(&s, base_pub, 32);
    otc_sha256_update(&s, pack_pub, 32);
    otc_sha256_final(&s, h);
    memcpy(key, h, OTC_KEY_BYTES);
    uint32_t v = (uint32_t)h[16] << 24 | (uint32_t)h[17] << 16 | (uint32_t)h[18] << 8 | h[19];
    *code = (uint16_t)(v % (OTC_PAIR_CODE_MAX + 1u));
    return true;
}

static void answer_nonce(uint8_t nonce[OTC_CCM_NONCE_BYTES], uint8_t aad[8], uint16_t net_id,
                         const uint8_t uid[OTC_UID_BYTES])
{
    memset(nonce, 0, OTC_CCM_NONCE_BYTES);
    nonce[0] = 'P';
    memcpy(nonce + 1, uid, OTC_UID_BYTES);
    nonce[7] = (uint8_t)net_id;
    nonce[8] = (uint8_t)(net_id >> 8);
    aad[0] = (uint8_t)net_id;
    aad[1] = (uint8_t)(net_id >> 8);
    memcpy(aad + 2, uid, OTC_UID_BYTES);
}

void otc_pair_answer_make(uint8_t answer[OTC_PAIR_ANSWER_BYTES], const uint8_t base_pub[32],
                          const uint8_t pair_key[OTC_KEY_BYTES], const uint8_t net_key[OTC_KEY_BYTES],
                          uint16_t net_id, const uint8_t uid[OTC_UID_BYTES])
{
    uint8_t nonce[OTC_CCM_NONCE_BYTES], aad[8];
    answer_nonce(nonce, aad, net_id, uid);
    otc_aes_t a;
    otc_aes_init(&a, pair_key);
    memcpy(answer, base_pub, OTC_X25519_BYTES);
    uint8_t *sealed = answer + OTC_X25519_BYTES;
    memcpy(sealed, net_key, OTC_KEY_BYTES);
    otc_ccm_seal(&a, nonce, aad, sizeof aad, sealed, OTC_KEY_BYTES, sealed + OTC_KEY_BYTES, OTC_PAIR_TAG_BYTES);
}

bool otc_pair_answer_open(const uint8_t answer[OTC_PAIR_ANSWER_BYTES], const uint8_t pair_key[OTC_KEY_BYTES],
                          uint16_t net_id, const uint8_t uid[OTC_UID_BYTES], uint8_t net_key[OTC_KEY_BYTES])
{
    uint8_t nonce[OTC_CCM_NONCE_BYTES], aad[8], buf[OTC_KEY_BYTES];
    answer_nonce(nonce, aad, net_id, uid);
    otc_aes_t a;
    otc_aes_init(&a, pair_key);
    const uint8_t *sealed = answer + OTC_X25519_BYTES;
    memcpy(buf, sealed, OTC_KEY_BYTES);
    if (!otc_ccm_open(&a, nonce, aad, sizeof aad, buf, OTC_KEY_BYTES, sealed + OTC_KEY_BYTES, OTC_PAIR_TAG_BYTES)) {
        return false;
    }
    memcpy(net_key, buf, OTC_KEY_BYTES);
    return true;
}

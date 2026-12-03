#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "otc/pair.h"
#include "otc_test.h"

static void hex(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

static bool same_hex(const uint8_t *got, const char *want, size_t n)
{
    uint8_t w[64];
    hex(want, w, n);
    return memcmp(got, w, n) == 0;
}

static void test_sha256(void)
{
    uint8_t h[32];
    otc_sha256("abc", 3, h);
    CHECK(same_hex(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", 32));
    otc_sha256("", 0, h);
    CHECK(same_hex(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", 32));
    const char *m = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    otc_sha256(m, strlen(m), h);
    CHECK(same_hex(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", 32));
    /* A million 'a's, fed in uneven pieces. */
    otc_sha256_t s;
    otc_sha256_init(&s);
    uint8_t a[997];
    memset(a, 'a', sizeof a);
    size_t left = 1000000;
    while (left > 0) {
        size_t n = left < sizeof a ? left : sizeof a;
        otc_sha256_update(&s, a, n);
        left -= n;
    }
    otc_sha256_final(&s, h);
    CHECK(same_hex(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", 32));
}

static void test_x25519(void)
{
    uint8_t k[32], u[32], out[32];
    /* RFC 7748 section 5.2. */
    hex("a546e36bf0527c9d3b16154b82465edd62144c0ac1fc5a18506a2244ba449ac4", k, 32);
    hex("e6db6867583030db3594c1a424b15f7c726624ec26b3353b10a903a6d0ab1c4c", u, 32);
    otc_x25519(out, k, u);
    CHECK(same_hex(out, "c3da55379de9c6908e94ea4df28d084f32eccf03491c71f754b4075577a28552", 32));
    hex("4b66e9d4d1b4673c5ad22691957d6af5c11b6421e0ea01d42ca4169e7918ba0d", k, 32);
    hex("e5210f12786811d3f4b7959d0538ae2c31dbe7106fc03c3efc4cd549c715a493", u, 32);
    otc_x25519(out, k, u);
    CHECK(same_hex(out, "95cbde9476e8907d7aade45cb4b873f88b595a68799fa152e6f8f7647aac7957", 32));
    /* Section 5.2's iteration: once always, 1000 times with OTC_SLOW=1 (12 s with the sanitizers). */
    uint8_t kk[32] = {9}, uu[32] = {9};
    int rounds = getenv("OTC_SLOW") ? 1000 : 1;
    for (int i = 0; i < rounds; i++) {
        otc_x25519(out, kk, uu);
        memcpy(uu, kk, 32);
        memcpy(kk, out, 32);
    }
    CHECK(same_hex(kk, rounds == 1 ? "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079"
                                   : "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51",
                   32));
    /* Section 6.1: Alice and Bob. */
    uint8_t a_priv[32], b_priv[32], a_pub[32], b_pub[32], s1[32], s2[32];
    hex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", a_priv, 32);
    hex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", b_priv, 32);
    otc_x25519_public(a_pub, a_priv);
    otc_x25519_public(b_pub, b_priv);
    CHECK(same_hex(a_pub, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", 32));
    CHECK(same_hex(b_pub, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f", 32));
    otc_x25519(s1, a_priv, b_pub);
    otc_x25519(s2, b_priv, a_pub);
    CHECK(same_hex(s1, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", 32));
    CHECK(memcmp(s1, s2, 32) == 0);
}

static void test_pairing(void)
{
    uint8_t base_priv[32], pack_priv[32], base_pub[32], pack_pub[32], s_base[32], s_pack[32];
    for (int i = 0; i < 32; i++) {
        base_priv[i] = (uint8_t)(i * 7 + 1);
        pack_priv[i] = (uint8_t)(i * 13 + 5);
    }
    otc_x25519_public(base_pub, base_priv);
    otc_x25519_public(pack_pub, pack_priv);
    otc_x25519(s_base, base_priv, pack_pub);
    otc_x25519(s_pack, pack_priv, base_pub);
    uint8_t k_base[16], k_pack[16];
    uint16_t c_base, c_pack;
    CHECK(otc_pair_derive(s_base, base_pub, pack_pub, k_base, &c_base));
    CHECK(otc_pair_derive(s_pack, base_pub, pack_pub, k_pack, &c_pack));
    CHECK(memcmp(k_base, k_pack, 16) == 0);
    CHECK_EQ(c_base, c_pack);
    CHECK(c_base <= 9999);

    const uint8_t uid[6] = {0x84, 0xc7, 0xbb, 0x60, 0x07, 0x4c};
    const uint8_t net[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t answer[OTC_PAIR_ANSWER_BYTES], got[16];
    otc_pair_answer_make(answer, base_pub, k_base, net, 0x1234, uid);
    CHECK(memcmp(answer, base_pub, 32) == 0);
    CHECK(memcmp(answer + 32, net, 16) != 0); /* the key does not go out in the clear */
    CHECK(otc_pair_answer_open(answer, k_pack, 0x1234, uid, got));
    CHECK(memcmp(got, net, 16) == 0);
    /* Another network ID, another pack, a changed byte, or another pairing key: refused. */
    CHECK(!otc_pair_answer_open(answer, k_pack, 0x1235, uid, got));
    const uint8_t uid2[6] = {0x84, 0xc7, 0xbb, 0x60, 0x07, 0x4d};
    CHECK(!otc_pair_answer_open(answer, k_pack, 0x1234, uid2, got));
    answer[40] ^= 1;
    CHECK(!otc_pair_answer_open(answer, k_pack, 0x1234, uid, got));
    answer[40] ^= 1;
    k_pack[0] ^= 1;
    CHECK(!otc_pair_answer_open(answer, k_pack, 0x1234, uid, got));

    /* A zero public key (low order) gives an all-zero secret: refused. */
    uint8_t zero[32] = {0}, s0[32], k0[16];
    uint16_t c0;
    otc_x25519(s0, base_priv, zero);
    CHECK(!otc_pair_derive(s0, base_pub, zero, k0, &c0));
}

int main(void)
{
    test_sha256();
    test_x25519();
    test_pairing();
    return TEST_RESULT();
}

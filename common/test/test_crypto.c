/* Packet protection (crypto.h): AES and CCM against published and independent vectors, then
 * the protocol's use of them. */
#include <string.h>

#include "otc/crypto.h"
#include "otc/protocol.h"
#include "otc_test.h"

static void hex(const char *s, uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        sscanf(s + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}

/* FIPS-197 appendix C.1. */
static void test_aes(void)
{
    uint8_t key[16], pt[16], want[16], got[16];
    hex("000102030405060708090a0b0c0d0e0f", key, 16);
    hex("00112233445566778899aabbccddeeff", pt, 16);
    hex("69c4e0d86a7b0430d8cdb78070b4c55a", want, 16);
    otc_aes_t a;
    otc_aes_init(&a, key);
    otc_aes_encrypt(&a, pt, got);
    CHECK(memcmp(got, want, 16) == 0);
}

/* RFC 3610 packet vector 1: 8 bytes of associated data, 23 of message, an 8-byte tag. */
static void test_ccm_rfc3610(void)
{
    uint8_t key[16], nonce[13], aad[8], msg[23], want[31], tag[8];
    hex("c0c1c2c3c4c5c6c7c8c9cacbcccdcecf", key, 16);
    hex("00000003020100a0a1a2a3a4a5", nonce, 13);
    for (int i = 0; i < 8; i++) {
        aad[i] = (uint8_t)i;
    }
    for (int i = 0; i < 23; i++) {
        msg[i] = (uint8_t)(8 + i);
    }
    hex("588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0", want, 31);
    otc_aes_t a;
    otc_aes_init(&a, key);
    otc_ccm_seal(&a, nonce, aad, 8, msg, 23, tag, 8);
    CHECK(memcmp(msg, want, 23) == 0);
    CHECK(memcmp(tag, want + 23, 8) == 0);
    CHECK(otc_ccm_open(&a, nonce, aad, 8, msg, 23, tag, 8));
    CHECK_EQ(msg[0], 8);
    CHECK_EQ(msg[22], 30);
}

/* The protocol's shape: a sealed 68-byte uplink (8-byte header, 60 of audio), 4-byte tag.
 * Reference from Python's cryptography library (AESCCM, tag_length=4). */
static void test_packet(void)
{
    uint8_t key[16], want[64], pkt[OTC_PKT_MAX_BYTES];
    for (int i = 0; i < 16; i++) {
        key[i] = (uint8_t)(0x40 + i);
    }
    hex("2999a4bfb66374d38635fbbb6cabbbe00b9684ea81ddcbd3570697ccad667a11fac4c6c089046caf144129c88cecf9da77a375ff"
        "3833d2542d5c514f9a2412a6",
        want, 64);
    const uint8_t hdr[8] = {0x41, 7, 0x78, 0x56, 0x13, 0x80 + 42, 2, 0x33};
    memcpy(pkt, hdr, 8);
    for (int i = 0; i < 60; i++) {
        pkt[8 + i] = (uint8_t)(i * 7 + 3);
    }
    otc_aes_t a;
    otc_aes_init(&a, key);
    const otc_pkt_ctx_t ctx = {.dir = OTC_DIR_DOWN, .pack_id = 7, .frame = 0x12345678, .net_id = 0x1234, .cell_id = 3};
    size_t n = otc_pkt_seal(pkt, 68, sizeof pkt, &a, &ctx);
    CHECK_EQ(n, OTC_PKT_MAX_BYTES);
    CHECK(memcmp(pkt, hdr, 8) == 0);          /* header readable */
    CHECK(memcmp(pkt + 8, want, 64) == 0);    /* body and tag as the reference */
    uint8_t copy[OTC_PKT_MAX_BYTES];
    memcpy(copy, pkt, n);
    CHECK_EQ(otc_pkt_open(copy, n, &a, &ctx), 68);
    CHECK_EQ(copy[8], 3);

    /* Any change, anywhere, and it is refused (and left as it was). */
    int refused = 0;
    for (size_t i = 0; i < n; i++) {
        memcpy(copy, pkt, n);
        copy[i] ^= 0x01;
        refused += otc_pkt_open(copy, n, &a, &ctx) == 0;
    }
    CHECK_EQ(refused, (int)n);
    memcpy(copy, pkt, n);
    otc_pkt_ctx_t other = ctx;
    other.frame++; /* replayed in another frame */
    CHECK_EQ(otc_pkt_open(copy, n, &a, &other), 0);
    other = ctx;
    other.dir = OTC_DIR_UP; /* reflected back the other way */
    CHECK_EQ(otc_pkt_open(copy, n, &a, &other), 0);
    CHECK(memcmp(copy, pkt, n) == 0);
    CHECK_EQ(otc_pkt_seal(pkt, 69, OTC_PKT_MAX_BYTES, &a, &ctx), 0); /* would not fit */
    CHECK_EQ(otc_pkt_open(pkt, 11, &a, &ctx), 0);                     /* too short */
}

/* Session keys differ for anything that differs. */
static void test_session_key(void)
{
    uint8_t net[16] = {1, 2, 3}, uid[6] = {9, 8, 7, 6, 5, 4}, k1[16], k2[16];
    otc_session_key(net, uid, 1234, 99, 5, k1);
    otc_session_key(net, uid, 1234, 99, 5, k2);
    CHECK(memcmp(k1, k2, 16) == 0);
    otc_session_key(net, uid, 1235, 99, 5, k2);
    CHECK(memcmp(k1, k2, 16) != 0);
    otc_session_key(net, uid, 1234, 100, 5, k2);
    CHECK(memcmp(k1, k2, 16) != 0);
    net[15] = 1;
    otc_session_key(net, uid, 1234, 99, 5, k2);
    CHECK(memcmp(k1, k2, 16) != 0);
}

static void test_beacon(void)
{
    uint8_t net[16] = {7}, other[16] = {8}, b[40] = {0x10, 0, 0x34, 0x12};
    size_t n = otc_beacon_seal(b, 30, sizeof b, net);
    CHECK_EQ(n, 34);
    CHECK_EQ(otc_beacon_open(b, n, net), 30);
    CHECK_EQ(otc_beacon_open(b, n, other), 0);
    b[3] ^= 1;
    CHECK_EQ(otc_beacon_open(b, n, net), 0);
    CHECK_EQ(otc_beacon_seal(b, 37, sizeof b, net), 0);
}

int main(void)
{
    test_aes();
    test_ccm_rfc3610();
    test_packet();
    test_session_key();
    test_beacon();
    return TEST_RESULT();
}

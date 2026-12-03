/*
 * Pairing over the air (docs/PROTOCOL.md, "Pairing"): how a new pack gets the network key
 * from a base that has been put into pairing mode, with nothing typed.
 *
 * The pack and the base each make an X25519 key pair and swap the public halves. Both work
 * out the same shared secret; SHA-256 over it and both public keys gives a pairing key and a
 * 4-digit code. The base sends the network key sealed with the pairing key (AES-CCM, 8-byte
 * tag). Both screens show the code: if they match, nobody sat in the middle, and the person
 * confirms on the pack.
 *
 * Portable C11 (SHA-256 from FIPS 180-4, X25519 from RFC 7748), no heap. X25519 takes some
 * milliseconds, so it is never run in the radio task. Mirrored in Go (server/protocol).
 */
#ifndef OTC_PAIR_H
#define OTC_PAIR_H

#include <stddef.h>
#include <stdint.h>

#include "otc/protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- SHA-256 ---- */

typedef struct {
    uint32_t h[8];
    uint64_t bytes;
    uint8_t buf[64];
    uint8_t used;
} otc_sha256_t;

void otc_sha256_init(otc_sha256_t *s);
void otc_sha256_update(otc_sha256_t *s, const void *data, size_t len);
void otc_sha256_final(otc_sha256_t *s, uint8_t out[32]);
void otc_sha256(const void *data, size_t len, uint8_t out[32]);

/* ---- X25519 ---- */

#define OTC_X25519_BYTES 32u

/* out = scalar * point (RFC 7748). The scalar is clamped as the RFC says. */
void otc_x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
/* The public key for a private one (scalar * 9). */
void otc_x25519_public(uint8_t pub[32], const uint8_t priv[32]);

/* ---- Pairing ---- */

#define OTC_PAIR_CODE_MAX 9999u
#define OTC_PAIR_TAG_BYTES 8u
#define OTC_PAIR_ANSWER_BYTES (OTC_X25519_BYTES + OTC_KEY_BYTES + OTC_PAIR_TAG_BYTES) /* 56 */
_Static_assert(OTC_PAIR_ANSWER_BYTES == OTC_PAIR_ANSWER_LEN, "protocol.h's answer size");

/* The pairing key and the code both screens show, from the shared secret and both public keys:
 * SHA-256("OTC pair 0" | shared | base public | pack public); key = bytes 0..15, code = bytes
 * 16..19 big-endian, mod 10000. False if the shared secret is all zero (a bad public key). */
bool otc_pair_derive(const uint8_t shared[32], const uint8_t base_pub[32], const uint8_t pack_pub[32],
                     uint8_t key[OTC_KEY_BYTES], uint16_t *code);

/* The base's answer: its public key, then the network key sealed for this pack (AES-CCM under
 * the pairing key, nonce 'P' | uid | net ID, the net ID and uid authenticated). */
void otc_pair_answer_make(uint8_t answer[OTC_PAIR_ANSWER_BYTES], const uint8_t base_pub[32],
                          const uint8_t pair_key[OTC_KEY_BYTES], const uint8_t net_key[OTC_KEY_BYTES],
                          uint16_t net_id, const uint8_t uid[OTC_UID_BYTES]);
/* The pack's side: the network key out of an answer. False if its tag is wrong. */
bool otc_pair_answer_open(const uint8_t answer[OTC_PAIR_ANSWER_BYTES], const uint8_t pair_key[OTC_KEY_BYTES],
                          uint16_t net_id, const uint8_t uid[OTC_UID_BYTES], uint8_t net_key[OTC_KEY_BYTES]);

#ifdef __cplusplus
}
#endif

#endif /* OTC_PAIR_H */

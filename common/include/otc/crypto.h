/*
 * Packet protection (docs/PROTOCOL.md, "Security").
 *
 *   Beacons      a 4-byte tag with the network key (SipHash, mac.h) appended, so only the
 *                network's own base can steer packs' timing and slots.
 *   Up/downlinks AES-128-CCM with a 4-byte tag: the 8-byte header is authenticated but left
 *                readable, the control block and audio after it are encrypted. The key is a
 *                session key made fresh at every join, the nonce is built from the direction,
 *                pack ID and the full 32-bit frame counter, so no key and nonce pair repeats.
 *
 * Portable C11 (AES written from FIPS-197, CCM from NIST SP 800-38C), no heap. Mirrored in Go
 * (server/protocol) and checked against the same vectors.
 */
#ifndef OTC_CRYPTO_H
#define OTC_CRYPTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "otc/protocol.h" /* OTC_TAG_BYTES */

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_CCM_NONCE_BYTES 13u

typedef struct {
    uint8_t rk[176]; /* AES-128 round keys */
} otc_aes_t;

void otc_aes_init(otc_aes_t *a, const uint8_t key[16]);
void otc_aes_encrypt(const otc_aes_t *a, const uint8_t in[16], uint8_t out[16]);

/* General CCM (tag of `m` bytes, 4..16 even; 2-byte length field), for the tests and the
 * key derivation. Encrypts `data` in place and writes the tag. */
void otc_ccm_seal(const otc_aes_t *a, const uint8_t nonce[OTC_CCM_NONCE_BYTES], const uint8_t *aad,
                  size_t aad_len, uint8_t *data, size_t len, uint8_t *tag, unsigned m);
/* Decrypts in place if the tag is right; false (and `data` left encrypted) if not. */
bool otc_ccm_open(const otc_aes_t *a, const uint8_t nonce[OTC_CCM_NONCE_BYTES], const uint8_t *aad,
                  size_t aad_len, uint8_t *data, size_t len, const uint8_t *tag, unsigned m);

/* The session key for one join: AES with the network key over
 * 'S' | uid (6) | request nonce (4, little-endian) | request frame (4) | pack ID. */
void otc_session_key(const uint8_t net_key[16], const uint8_t uid[6], uint32_t nonce, uint32_t frame,
                     uint8_t pack_id, uint8_t out[16]);

typedef enum { OTC_DIR_UP = 0, OTC_DIR_DOWN = 1 } otc_dir_t;

/* Where a packet sits, for its nonce: direction | pack ID | frame (4) | net ID (2) | cell ID,
 * then zeros. */
typedef struct {
    otc_dir_t dir;
    uint8_t pack_id;
    uint32_t frame;
    uint16_t net_id;
    uint8_t cell_id;
} otc_pkt_ctx_t;

/* Protect an encoded uplink or downlink of `len` bytes in place; returns the new length
 * (len + OTC_TAG_BYTES), or 0 if it would not fit `cap` or is shorter than a header. */
size_t otc_pkt_seal(uint8_t *pkt, size_t len, size_t cap, const otc_aes_t *session, const otc_pkt_ctx_t *ctx);
/* Check and decrypt in place; returns the plain length, or 0 if it is not genuine. */
size_t otc_pkt_open(uint8_t *pkt, size_t len, const otc_aes_t *session, const otc_pkt_ctx_t *ctx);

/* Beacons: append or check the network-key tag. Same return conventions. */
size_t otc_beacon_seal(uint8_t *pkt, size_t len, size_t cap, const uint8_t net_key[16]);
size_t otc_beacon_open(const uint8_t *pkt, size_t len, const uint8_t net_key[16]);

#ifdef __cplusplus
}
#endif

#endif /* OTC_CRYPTO_H */

/*
 * Message authentication with the shared network key: SipHash-2-4, a keyed 64-bit hash.
 * Used to prove a pack (or base) knows the network key when joining.
 */
#ifndef OTC_MAC_H
#define OTC_MAC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t otc_siphash24(const uint8_t key[16], const uint8_t *data, size_t len);

/* The 32-bit tag carried in packets: the low half of the hash. */
uint32_t otc_mac32(const uint8_t key[16], const uint8_t *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* OTC_MAC_H */

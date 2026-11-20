/*
 * Channel plan and hop sequence. Every device in a cell computes the same channel for a
 * frame from the cell's hop seed and the beacon's frame counter.
 */
#ifndef OTC_HOP_H
#define OTC_HOP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_HOP_MAX_CHANNELS 16u

/* Evenly spaced channels. */
typedef struct {
    uint32_t first_hz;
    uint32_t step_hz;
    uint8_t count; /* 1..OTC_HOP_MAX_CHANNELS */
} otc_band_t;

/* Default: seven channels, 918.0 to 927.0 MHz, inside the 917 to 928 MHz default band.
 * Changing this changes the radio band: ask Will first. */
#define OTC_BAND_DEFAULT_FIRST_HZ 918000000u
#define OTC_BAND_DEFAULT_STEP_HZ 1500000u
#define OTC_BAND_DEFAULT_COUNT 7u

/* Centre frequency of a channel, or 0 if the channel is out of range. */
uint32_t otc_band_freq_hz(const otc_band_t *band, uint8_t channel);

/* A cell's hop seed, from what every beacon carries: a pack that hears one beacon can follow
 * the cell from then on. Not a secret (anyone can listen to the hopping anyway). */
uint32_t otc_hop_seed(uint16_t net_id, uint8_t cell_id);

/* The longest a receiver parked on one channel can wait for that channel to come round:
 * the last frame of one run to the first of the run after next, plus one frame. */
#define OTC_HOP_SCAN_FRAMES(n) (2u * (uint32_t)(n) + 1u)

/* Channel index (0..n-1) for a frame. Each run of n frames visits every channel once in a
 * shuffled order, the order changes from run to run, and the same channel is never used in
 * two frames running (for n >= 3). */
uint8_t otc_hop_channel(uint32_t seed, uint32_t frame, uint8_t n);

#ifdef __cplusplus
}
#endif

#endif /* OTC_HOP_H */

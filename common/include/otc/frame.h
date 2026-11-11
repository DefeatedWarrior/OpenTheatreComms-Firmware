/*
 * TDMA frame timing: where each slot starts inside the 20 ms frame.
 *
 *   beacon | join | uplink 0..n-1 | mix gap | downlink 0..n-1 | (idle to 20 ms)
 */
#ifndef OTC_FRAME_H
#define OTC_FRAME_H

#include "otc/protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_LAYOUT_UNIT_US 20u
#define OTC_LAYOUT_FIELD_MAX_US (255u * OTC_LAYOUT_UNIT_US)

/* True if every field is a non-zero multiple of 20 us within range and the whole layout fits
 * in one frame. */
bool otc_layout_valid(const otc_layout_t *l);

/* Time used by all slots, in microseconds. */
uint32_t otc_layout_total_us(const otc_layout_t *l);

/* Slot start times in microseconds from the start of the frame (the start of the beacon). */
uint32_t otc_layout_join_start_us(const otc_layout_t *l);
uint32_t otc_layout_up_start_us(const otc_layout_t *l, uint8_t slot);
uint32_t otc_layout_gap_start_us(const otc_layout_t *l);
uint32_t otc_layout_down_start_us(const otc_layout_t *l, uint8_t slot);

/* The most slot pairs that fit in a frame with these slot times (capped at OTC_MAX_SLOTS).
 * n_slots in the argument is ignored. */
uint8_t otc_layout_max_slots(const otc_layout_t *l);

#ifdef __cplusplus
}
#endif

#endif /* OTC_FRAME_H */

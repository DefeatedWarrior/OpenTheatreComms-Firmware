/*
 * Reliable control messages over the audio packets.
 *
 * Audio is never retransmitted, but control messages (configuration, key profiles, levels)
 * must arrive. Every uplink and downlink header carries two 4-bit numbers:
 *
 *   ctrl_seq  the number of the control block in this packet (only meaningful if one is present)
 *   ctrl_ack  the number of the last control block received from the other end (0: none yet)
 *
 * A sender repeats its block in every packet until the other end acknowledges that number,
 * then moves on. Numbers run 1..15 and wrap to 1. Both ends reset when a pack joins.
 * One otc_ctrl_t handles both directions for one end of one link.
 */
#ifndef OTC_CTRL_H
#define OTC_CTRL_H

#include "otc/protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /* sending */
    bool pending;
    uint8_t tx_seq; /* number of the block being sent, or of the last one sent */
    uint8_t tx_type;
    uint8_t tx_len;
    uint8_t tx_buf[OTC_CTRL_PAYLOAD_MAX];
    uint32_t tx_repeats; /* packets the current block has gone out in */
    /* receiving */
    uint8_t rx_seq; /* number of the last block accepted, 0 if none */
} otc_ctrl_t;

void otc_ctrl_init(otc_ctrl_t *c);

/* Queue one message. Returns false if the previous one is still unacknowledged or the
 * payload is too long. The payload is copied. */
bool otc_ctrl_send(otc_ctrl_t *c, uint8_t type, const uint8_t *payload, uint8_t len);

/* True while a message is waiting for its acknowledgement. */
bool otc_ctrl_busy(const otc_ctrl_t *c);

/* Call when building a packet. Fills the header numbers, and *block if a block must go in
 * this packet. Returns true if *block was filled. */
bool otc_ctrl_on_tx(otc_ctrl_t *c, uint8_t *seq, uint8_t *ack, otc_ctrl_block_t *block);

/* Call for every packet received. block is NULL if the packet carried none. Returns true if
 * the block is new and should be acted on (a repeat returns false). */
bool otc_ctrl_on_rx(otc_ctrl_t *c, uint8_t peer_seq, uint8_t peer_ack,
                    const otc_ctrl_block_t *block);

#ifdef __cplusplus
}
#endif

#endif /* OTC_CTRL_H */

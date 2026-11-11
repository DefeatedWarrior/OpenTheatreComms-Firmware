#include "otc/ctrl.h"

#include <string.h>

void otc_ctrl_init(otc_ctrl_t *c)
{
    memset(c, 0, sizeof *c);
}

bool otc_ctrl_send(otc_ctrl_t *c, uint8_t type, const uint8_t *payload, uint8_t len)
{
    if (c->pending || len > OTC_CTRL_PAYLOAD_MAX || (len > 0u && payload == NULL)) {
        return false;
    }
    c->tx_seq = (uint8_t)(c->tx_seq % 15u + 1u); /* 1..15, then back to 1; 0 means "none" */
    c->tx_type = type;
    c->tx_len = len;
    if (len > 0u) {
        memcpy(c->tx_buf, payload, len);
    }
    c->tx_repeats = 0;
    c->pending = true;
    return true;
}

bool otc_ctrl_busy(const otc_ctrl_t *c)
{
    return c->pending;
}

bool otc_ctrl_on_tx(otc_ctrl_t *c, uint8_t *seq, uint8_t *ack, otc_ctrl_block_t *block)
{
    *seq = c->tx_seq;
    *ack = c->rx_seq;
    if (!c->pending) {
        return false;
    }
    block->type = c->tx_type;
    block->len = c->tx_len;
    block->data = c->tx_len > 0u ? c->tx_buf : NULL;
    c->tx_repeats++;
    return true;
}

bool otc_ctrl_on_rx(otc_ctrl_t *c, uint8_t peer_seq, uint8_t peer_ack,
                    const otc_ctrl_block_t *block)
{
    if (c->pending && peer_ack == c->tx_seq) {
        c->pending = false;
    }
    if (block == NULL || peer_seq == 0u || peer_seq > 15u || peer_seq == c->rx_seq) {
        return false;
    }
    c->rx_seq = peer_seq;
    return true;
}

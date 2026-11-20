/*
 * The contract between the link logic (pack_link.h, cell.h) and a radio driver.
 *
 * The link logic never touches a radio. It hands out one operation at a time: "send these
 * bytes at this moment on this channel" or "listen from this moment until that one". The
 * driver carries it out and reports back, then asks for the next one. On a beltpack or base
 * the driver is the radio task with the LR2021 and the frame timer; on the Mac it is a
 * simulated air (common/test/sim_air.h), so the whole protocol is tested without hardware.
 *
 * Times are microseconds on the device's own free-running 32-bit clock.
 */
#ifndef OTC_RADIO_OP_H
#define OTC_RADIO_OP_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OTC_OP_TX = 1, /* send data[0..len) starting at at_us */
    OTC_OP_RX = 2, /* receiver on at at_us; give up if no sync word has arrived by until_us */
} otc_op_kind_t;

typedef struct {
    otc_op_kind_t kind;
    uint8_t channel; /* index into the band (hop.h) */
    uint8_t antenna; /* 0 = A, 1 = B */
    uint32_t at_us;
    uint32_t until_us;   /* RX only */
    const uint8_t *data; /* TX only: valid until the result is reported */
    uint8_t len;
} otc_radio_op_t;

typedef enum {
    OTC_RES_DONE = 0,    /* TX sent, or RX timed out with nothing heard */
    OTC_RES_RX_OK = 1,   /* a packet arrived with a good CRC */
    OTC_RES_RX_BAD = 2,  /* a packet arrived, CRC failed */
    OTC_RES_SKIPPED = 3, /* the driver got there too late and did not do it */
} otc_res_kind_t;

typedef struct {
    otc_res_kind_t kind;
    uint32_t sync_us;    /* RX: local time of the sync-word interrupt */
    int16_t rssi_dbm;    /* RX */
    const uint8_t *data; /* RX_OK: valid only during the call that reports it */
    uint8_t len;
} otc_radio_result_t;

#ifdef __cplusplus
}
#endif

#endif /* OTC_RADIO_OP_H */

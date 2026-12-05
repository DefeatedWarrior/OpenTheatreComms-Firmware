/*
 * OpenTheatreComms radio layer: the LR2021 set up for FLRC on the 915 to 928 MHz band, on
 * top of Semtech's LR20xx driver. Portable C: the hardware is reached only through the
 * driver's `context` (see lr20xx_hal.h).
 *
 * Every setting here that could change after milestone 2's measurements is in one place:
 * otc_radio_default_config().
 */
#ifndef OTC_RADIO_H
#define OTC_RADIO_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OTC_RADIO_OK 0
#define OTC_RADIO_ERR (-1)       /* the radio did not accept or answer a command */
#define OTC_RADIO_ERR_ARG (-3)

#define OTC_RADIO_POWER_MIN_DBM (-9)
#define OTC_RADIO_POWER_MAX_DBM 22
#define OTC_RADIO_PAYLOAD_MIN 6 /* the chip's FLRC minimum */
#define OTC_RADIO_PAYLOAD_MAX 255

/* Interrupt flags (the chip's own bit positions). */
#define OTC_RADIO_IRQ_SYNC (1u << 6)     /* sync word and header received */
#define OTC_RADIO_IRQ_ERROR (1u << 16)
#define OTC_RADIO_IRQ_CMD_ERROR (1u << 17)
#define OTC_RADIO_IRQ_RX_DONE (1u << 18)
#define OTC_RADIO_IRQ_TX_DONE (1u << 19)
#define OTC_RADIO_IRQ_TIMEOUT (1u << 21)
#define OTC_RADIO_IRQ_CRC_ERROR (1u << 22)
#define OTC_RADIO_IRQ_LEN_ERROR (1u << 23)

typedef struct {
    uint32_t freq_hz;
    int8_t power_dbm;       /* OTC_RADIO_POWER_MIN_DBM..OTC_RADIO_POWER_MAX_DBM */
    uint8_t sync_word[4];
    uint8_t max_payload;    /* longest packet to accept */
    bool dcdc;              /* true: the chip's DC-DC converter; false: its LDO (quieter, hungrier) */
} otc_radio_config_t;

/* What start-up found, for the bring-up report. */
typedef struct {
    const char *step;        /* the step in progress when start-up stopped, or "done" */
    uint8_t version_major;   /* an LR2021 reports 0x01 */
    uint8_t version_minor;   /* 0x18 */
    bool patch_loaded;
    uint8_t patch_version;
    uint16_t errors;         /* the chip's error flags after start-up: 0 when healthy */
} otc_radio_info_t;

typedef struct {
    void *context; /* passed to Semtech's driver */
    otc_radio_config_t cfg;
    uint16_t pkt_len; /* the packet length the chip was last given; 0 when not known */
} otc_radio_t;

/* A received packet's measurements. */
typedef struct {
    int16_t rssi_dbm;        /* average over the packet */
    int32_t freq_offset_hz;  /* the sender's frequency relative to ours */
} otc_radio_rx_info_t;

/* 921.5 MHz, +10 dBm, DC-DC, the bring-up sync word. */
otc_radio_config_t otc_radio_default_config(void);

/* Reset the chip and bring it to standby, configured for FLRC. `info` may be NULL. */
int otc_radio_start(otc_radio_t *radio, void *context, const otc_radio_config_t *cfg,
                    otc_radio_info_t *info);

int otc_radio_set_frequency(otc_radio_t *radio, uint32_t freq_hz);
int otc_radio_set_power(otc_radio_t *radio, int power_dbm);

/* Start sending a packet. Returns at once; OTC_RADIO_IRQ_TX_DONE follows. */
int otc_radio_send(otc_radio_t *radio, const uint8_t *data, uint16_t len);

/* Start receiving. Ends with RX_DONE, or TIMEOUT after timeout_ms. timeout_ms 0: listen
 * until one packet arrives (or otc_radio_standby() stops it). */
int otc_radio_listen(otc_radio_t *radio, uint32_t timeout_ms);

/* The same two operations in two halves, for exact timing: the slow half (packet format,
 * FIFO, data over SPI) ahead of time, then one short command at the moment. */
int otc_radio_prepare_send(otc_radio_t *radio, const uint8_t *data, uint16_t len);
int otc_radio_start_send(otc_radio_t *radio);
int otc_radio_prepare_listen(otc_radio_t *radio);
int otc_radio_start_listen(otc_radio_t *radio, uint32_t timeout_ms);

/* The slow halves again, for a tight schedule of operations (the TDMA frame): only what
 * changes from one operation to the next. The packet length is sent only when it differs from
 * the last one the chip was given, and the FIFOs are not cleared first. The caller keeps them
 * empty: otc_radio_reset_fifos after anything that can leave bytes behind (a send that was
 * loaded but never finished, a listen stopped part-way through a packet, a packet that failed
 * its CRC or length check). */
int otc_radio_stage_send(otc_radio_t *radio, const uint8_t *data, uint16_t len);
int otc_radio_stage_listen(otc_radio_t *radio);

/* Empty both FIFOs, and forget the packet length so that the next stage_ call sends it. */
int otc_radio_reset_fifos(otc_radio_t *radio);

/* Read and clear the pending interrupt flags. */
int otc_radio_irq(otc_radio_t *radio, uint32_t *flags);

/* After RX_DONE: fetch the packet. Fails if it is longer than `cap`. */
int otc_radio_read(otc_radio_t *radio, uint8_t *data, uint16_t cap, uint16_t *len,
                   otc_radio_rx_info_t *info);

/* Signal strength on the channel right now. Only meaningful while receiving. */
int otc_radio_rssi(otc_radio_t *radio, int *rssi_dbm);

/* An unmodulated carrier, for range and antenna checks. End it with otc_radio_standby(). */
int otc_radio_carrier(otc_radio_t *radio);
int otc_radio_standby(otc_radio_t *radio);

/* The chip's supply voltage as it measures it, in millivolts. */
int otc_radio_supply_mv(otc_radio_t *radio, uint16_t *mv);

/* The chip's version, read fresh (a cheap command to test the SPI link with). */
int otc_radio_version(otc_radio_t *radio, uint8_t *major, uint8_t *minor);

/* Time on air of a packet of `len` bytes with the current settings, in microseconds. */
uint32_t otc_radio_airtime_us(uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* OTC_RADIO_H */

/* Radio bring-up tests, shared by the beltpack and base station test apps. */
#ifndef OTC_BRINGUP_RADIO_H
#define OTC_BRINGUP_RADIO_H

#include "otc/esp_radio_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    otc_lr20xx_hal_t *hal;          /* already initialised, or NULL if that failed */
    int gpio_irq;                   /* the processor pin wired to the radio's DIO6 */
    const char *irq_name;           /* for messages, e.g. "IO21" */
    void (*set_antenna)(int index); /* 0 = antenna A, 1 = antenna B */
} bu_radio_board_t;

void bu_radio_setup(const bu_radio_board_t *board);

void bu_test_radio(void);   /* start-up, ID, patch, errors, supply, interrupt line, SPI speeds */
void bu_test_carrier(void); /* unmodulated carrier: carrier [seconds] [dBm] [kHz] */
void bu_test_pong(void);    /* answer pings from another board: pong [seconds] */
void bu_test_ping(void);    /* ping a board running pong: ping [dBm] [count] */
void bu_test_antenna(void); /* pings on antenna A, then B: ant [dBm] */

#ifdef __cplusplus
}
#endif

#endif /* OTC_BRINGUP_RADIO_H */

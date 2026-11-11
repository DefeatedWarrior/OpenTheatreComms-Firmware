/*
 * Base station pin map: carrier PCB rev 0.1 with a Waveshare ESP32-P4-NANO. Source of
 * truth: the base_pcb net list and the NANO schematic (docs/DECISIONS.md section 2).
 */
#ifndef OTC_BOARD_BASE_H
#define OTC_BOARD_BASE_H

/* ESP32-P4 GPIOs on the carrier */
#define BS_GPIO_LR3_DIO6 2 /* radio 3 (unfitted in v1) */
#define BS_GPIO_LR_NRESET 3
#define BS_GPIO_LR_DIO6 4 /* radio 1 interrupt */
#define BS_GPIO_LR_BUSY 5
#define BS_GPIO_I2C_SDA 7
#define BS_GPIO_I2C_SCL 8
#define BS_GPIO_LR_NSS 20
#define BS_GPIO_LR_SCK 21 /* shared by all radios */
#define BS_GPIO_LR_MOSI 22
#define BS_GPIO_LR_MISO 23
#define BS_GPIO_ENC_A 24 /* the P4's default USB-JTAG pins: configured as plain inputs */
#define BS_GPIO_ENC_B 25
#define BS_GPIO_EXP_INT 26 /* low = an expander input changed */
#define BS_GPIO_LR3_BUSY 27
#define BS_GPIO_LEDS 32 /* WS2812 chain, through the 5 V level shifter */
#define BS_GPIO_LR3_NSS 33
#define BS_GPIO_LR2_NSS 46 /* radio 2 (unfitted in v1) */
#define BS_GPIO_LR2_BUSY 47
#define BS_GPIO_LR2_DIO6 48

/* On the NANO itself */
#define BS_GPIO_ETH_PHY_RESET 51
/* Ethernet RMII, MDC/MDIO and the 50 MHz clock are ESP-IDF's ESP32-P4 defaults. */
/* The console is UART0 (GPIO37/38) through the NANO's USB-C. USB host is the USB-A port. */

/* I2C addresses */
#define BS_I2C_ES8311 0x18 /* the NANO's audio codec, unused */
#define BS_I2C_EXP 0x21
#define BS_I2C_OLED 0x3C

/* Expander (0x21) pins, numbered 0..15 (P00..P07, P10..P17) */
#define BS_EXP_KEY1 0 /* low = pressed */
#define BS_EXP_KEY2 1
#define BS_EXP_KEY3 2
#define BS_EXP_KEY4 3
#define BS_EXP_MENU 4
#define BS_EXP_BACK 5
#define BS_EXP_DIAL_PUSH 6
#define BS_EXP_ANT_SWITCH 7 /* output: high = antenna A (also the power-up state) */
#define BS_EXP_LR_DIO5 8    /* leave as an input */
#define BS_EXP_LR_TXRX_EN 9 /* not connected inside the radio module: leave as an input */

/* Lights: 12 WS2812 in one chain */
#define BS_LED_COUNT 12
#define BS_LED_KEY1 0   /* talk key lights are 0..3 */
#define BS_LED_PACK1 4  /* pack lights are 4..11 */

#endif /* OTC_BOARD_BASE_H */

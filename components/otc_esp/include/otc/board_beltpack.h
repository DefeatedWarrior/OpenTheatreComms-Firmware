/*
 * Beltpack pin map, rev 0.1 boards. Source of truth: the net lists of main_pcb and top_pcb
 * (see docs/DECISIONS.md section 2). Used by the bring-up app and the beltpack firmware.
 */
#ifndef OTC_BOARD_BELTPACK_H
#define OTC_BOARD_BELTPACK_H

/* ESP32-S3 GPIOs */
#define BP_GPIO_JACK_SENSE 1 /* analogue: the 3.5 mm mic line through 100k, ADC1 channel 0 */
#define BP_GPIO_I2S_BCLK 4
#define BP_GPIO_I2S_FS 5
#define BP_GPIO_I2S_DOUT 6 /* to the codec's DAC input */
#define BP_GPIO_I2S_DIN 7  /* from the codec's ADC output */
#define BP_GPIO_I2C_SDA 8
#define BP_GPIO_I2C_SCL 9
#define BP_GPIO_LR_NSS 10
#define BP_GPIO_LR_MOSI 11
#define BP_GPIO_LR_SCK 12
#define BP_GPIO_LR_MISO 13
#define BP_GPIO_LR_BUSY 14
#define BP_GPIO_I2S_MCLK 15
#define BP_GPIO_EXP_INT 16  /* both expanders' interrupt, low = something changed */
#define BP_GPIO_PWR_HOLD 17 /* high keeps the 3.3 V regulator on */
#define BP_GPIO_VIBRATION 18
#define BP_GPIO_LR_DIO6 21 /* radio interrupt */
#define BP_GPIO_ENC_L_A 38
#define BP_GPIO_ENC_L_B 39
#define BP_GPIO_ENC_R_A 40
#define BP_GPIO_ENC_R_B 41
#define BP_GPIO_FLASHLIGHT 42
#define BP_GPIO_LR_NRESET 47
#define BP_GPIO_ANT_SWITCH 48 /* high = antenna A */

/* I2C addresses */
#define BP_I2C_LIS3DH 0x18
#define BP_I2C_CODEC 0x1A
#define BP_I2C_EXP_TOP 0x20
#define BP_I2C_EXP_MAIN 0x21
#define BP_I2C_LP5024 0x28
#define BP_I2C_GAUGE 0x36
#define BP_I2C_LP5024_BROADCAST 0x3C
#define BP_I2C_OLED 0x3D

/* Main board expander (0x21) pins, numbered 0..15 (P00..P07, P10..P17) */
#define BP_MAIN_BTN_ENTER 0  /* low = pressed (the Enter button; called Back before 2026-12-12) */
#define BP_MAIN_BTN_FUNC 1   /* low = pressed */
#define BP_MAIN_BTN_MENU 2   /* low = pressed */
#define BP_MAIN_BTN_POWER 3  /* low = pressed */
#define BP_MAIN_CHARGING 4   /* low = charging */
#define BP_MAIN_CHARGE_DONE 5 /* low = charge complete */
#define BP_MAIN_USB_PRESENT 6 /* high = USB or dock power present */
#define BP_MAIN_ACC_INT1 7
#define BP_MAIN_GAUGE_ALERT 8 /* low = alert */
#define BP_MAIN_LR_DIO5 9     /* leave as an input */
#define BP_MAIN_LR_TXRX_EN 10 /* not connected inside the radio module: leave as an input */
#define BP_MAIN_ACC_INT2 11

/* Top board expander (0x20) pins */
/* Mirrored: the key the case marks 1 is on P03 and key 4 on P00 (found on the first top board,
 * DECISIONS.md, 2026-12-05). Low = pressed. */
#define BP_TOP_KEY1 3
#define BP_TOP_KEY2 2
#define BP_TOP_KEY3 1
#define BP_TOP_KEY4 0
#define BP_TOP_OLED_RESET 4 /* low = reset */
#define BP_TOP_LED_EN 5     /* high = LED driver enabled (pulled up at power-on) */

/* LP5024 LED numbers. The key lights are mirrored like the keys: the light under the key the case
 * marks 1 is LED4, under key 4 LED0 (DECISIONS.md, 2026-12-05). */
#define BP_LED_KEY1 4
#define BP_LED_KEY2 3
#define BP_LED_STATUS_LEFT 2
#define BP_LED_KEY3 1
#define BP_LED_KEY4 0
#define BP_LED_STATUS_RIGHT 5
#define BP_LED_COUNT 6

#endif /* OTC_BOARD_BELTPACK_H */

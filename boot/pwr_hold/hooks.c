/*
 * Drive PWR_HOLD (IO17) high as early as possible: in the second-stage bootloader, before
 * the app is even loaded. The side button only has to be held until this point, a fraction
 * of a second after power-on, instead of until the app has started.
 */
#include "esp_rom_gpio.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_sig_map.h"
#include "soc/soc.h"

#define PWR_HOLD_GPIO 17

/* Referenced from CMakeLists.txt so the linker keeps this file. */
void bootloader_hooks_include(void)
{
}

void bootloader_before_init(void)
{
    /* Only register writes and ROM calls are safe this early. */
    REG_WRITE(GPIO_OUT_W1TS_REG, BIT(PWR_HOLD_GPIO));
    esp_rom_gpio_pad_select_gpio(PWR_HOLD_GPIO);
    esp_rom_gpio_connect_out_signal(PWR_HOLD_GPIO, SIG_GPIO_OUT_IDX, false, false);
    REG_WRITE(GPIO_ENABLE_W1TS_REG, BIT(PWR_HOLD_GPIO));
}

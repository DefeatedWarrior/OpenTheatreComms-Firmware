/* Setup mode (setup_mode.c): Wi-Fi hotspot, captive portal and set-up page instead of the show. */
#ifndef SETUP_MODE_H
#define SETUP_MODE_H

#include "otc/drv/tca9555.h"
#include "otc/esp_i2c.h"

/* Start the screen, hotspot, DNS and web server, and return; the caller keeps the power button
 * and the console going. */
void setup_mode_start(otc_i2c_t *bus, otc_tca9555_t *main_expander);

#endif /* SETUP_MODE_H */

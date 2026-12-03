/* The beltpack's UI task (ui_task.c): keys, buttons, dials, screen, lights and motor. */
#ifndef BELTPACK_UI_TASK_H
#define BELTPACK_UI_TASK_H

#include "otc/drv/tca9555.h"
#include "otc/esp_i2c.h"

/* Start it. The main expander is shared with main.c's power button. */
void ui_start(otc_i2c_t *bus, otc_tca9555_t *main_expander);

/* Adds the `battery` console command. */
void ui_register(void);

#endif

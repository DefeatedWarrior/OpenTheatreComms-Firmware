/* The beltpack's UI task (ui_task.c): keys, buttons, dials, screen, lights and motor. */
#ifndef BELTPACK_UI_TASK_H
#define BELTPACK_UI_TASK_H

#include "otc/drv/tca9555.h"
#include "otc/esp_i2c.h"

/* Start it. The main expander is shared with main.c's power button. */
void ui_start(otc_i2c_t *bus, otc_tca9555_t *main_expander);

/* Setup mode instead: show `screen` (refreshed, with `line` filled in each time) until Back is
 * held 2 s, which restarts into the show. No talk keys, dials or menu. */
#include "otc/ui_setup.h"
void ui_start_setup(otc_i2c_t *bus, otc_tca9555_t *main_expander, const otc_ui_setup_t *screen,
                    void (*line)(char *buf, size_t size));

/* The fuel gauge's charge, 0..100, or -1 not known yet. */
int ui_battery_pct(void);

/* Adds the `battery` console command. */
/* Goes up every UI tick (20 ms) while the show's UI runs; 0 if it never started. */
uint32_t ui_heartbeat(void);

void ui_register(void);

#endif

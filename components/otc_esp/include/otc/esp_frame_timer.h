/*
 * The radio's clock: a hardware timer counting microseconds, and a way for the radio task to
 * wait for an exact moment.
 *
 * otc_esp_ftimer_wait_until() sleeps on a timer interrupt until shortly before the moment
 * (so the core is free for other work meanwhile), then spins on the counter for the last few
 * microseconds, so the task starts its event on the microsecond rather than whenever the
 * scheduler gets round to it. Only one task may wait at a time: the radio task.
 *
 * The interrupt and these functions are in internal RAM, so they keep working while the
 * flash cache is off (but see docs/ARCHITECTURE.md on flash writes: a task cannot run then).
 */
#ifndef OTC_ESP_FRAME_TIMER_H
#define OTC_ESP_FRAME_TIMER_H

#include <stdint.h>

#include "esp_err.h"

/* Start the timer. Call once, from the task that will wait on it or before it starts. */
esp_err_t otc_esp_ftimer_start(void);

/* Local time in microseconds (wraps after 71 minutes). */
uint32_t otc_esp_ftimer_now(void);

/* Block until local time `at_us`. Returns how late the task woke, in microseconds (0 when on
 * time; positive when the moment had already passed or the task was held up). */
int32_t otc_esp_ftimer_wait_until(uint32_t at_us);

/* How long before the moment the task is woken, to spin the rest. */
#define OTC_ESP_FTIMER_LEAD_US 30

#endif /* OTC_ESP_FRAME_TIMER_H */

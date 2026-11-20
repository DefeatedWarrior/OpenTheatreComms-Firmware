#ifndef BENCH_H
#define BENCH_H

#include <stdbool.h>

#include "esp_console.h"

/* Adds the `bench` console command (Opus timing and stack depth on this chip). */
void bench_register(void);

/* Start or stop continuous Opus work on core 1 (uses the bench's memory: not during `bench`). */
bool bench_load(bool on);

#endif

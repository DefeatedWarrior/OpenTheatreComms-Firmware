#ifndef BENCH_H
#define BENCH_H

#include "esp_console.h"

/* Adds the `bench` console command (Opus timing and stack depth on this chip). */
void bench_register(void);

#endif

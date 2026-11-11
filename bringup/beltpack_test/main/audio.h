/* Beltpack bring-up: audio tests (audio.c). */
#ifndef BELTPACK_TEST_AUDIO_H
#define BELTPACK_TEST_AUDIO_H

#include "otc/drv/i2c.h"

void audio_set_bus(const otc_i2c_t *i2c);

void test_codec(void);
void test_tone(void);
void test_loop_xlr(void);
void test_loop_jack(void);
void test_jack(void);

#endif /* BELTPACK_TEST_AUDIO_H */

/*
 * Board bring-up test runner: a serial console with one command per test, an "all" mode, and
 * a consistent report format. Every check prints what was expected next to what was read, so
 * a log on its own is enough to find an assembly fault.
 *
 *   [  12345] == 3 i2c: I2C scan
 *   [  12351]    ok    0x21 main expander: answers
 *   [  12352]    FAIL  0x36 fuel gauge: no answer (expected a MAX17048; is a battery fitted?)
 *   [  12360] RESULT i2c: FAIL (1 of 8 checks failed)
 */
#ifndef OTC_BRINGUP_H
#define OTC_BRINGUP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;  /* command name, one word */
    const char *title; /* what it tests */
    void (*run)(void); /* reports through the bu_* calls below */
    bool hands_on;     /* needs someone to press, turn, look or listen */
    bool manual_only;  /* never run by "all" (for example: power off) */
} bu_test_t;

/* Start the console and never return. The banner is printed above the menu. */
void bu_run_console(const char *banner, const bu_test_t *tests, size_t count);

/* Record one check. `what` names the thing checked; the format describes what was read and
 * what was expected. Returns `ok`, so checks can gate what follows. */
bool bu_check(bool ok, const char *what, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/* A line of information that is neither pass nor fail. */
void bu_info(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* The nth word typed after the test's name, as a number (n = 1 is the first), or `fallback`
 * if it was not given. Lets a test take settings: "ping 10 500". */
int bu_arg(int n, int fallback);

/* Mark the running test as skipped (it will not count as a pass), with the reason. */
void bu_skip(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* Milliseconds since boot, and a delay, for the tests' own timing. */
uint32_t bu_ms(void);
void bu_delay_ms(uint32_t ms);

#ifdef __cplusplus
}
#endif

#endif /* OTC_BRINGUP_H */

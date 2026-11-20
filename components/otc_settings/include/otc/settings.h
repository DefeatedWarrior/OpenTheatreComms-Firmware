/*
 * Stored settings: a table says what each setting is called, what values it may take and
 * its default; a store keeps the values between power cycles (NVS on the ESP32s, an array
 * in the tests).
 *
 * A value that is missing, unreadable or no longer allowed (after a firmware update narrowed
 * a range, say) is replaced by the default when loading, so a bad stored value can never stop
 * a pack from starting. Saving checks the value first and refuses anything not allowed.
 *
 * Portable C, nothing allocated. Not thread-safe: one task owns the settings.
 */
#ifndef OTC_SETTINGS_H
#define OTC_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The same codes as otc/drv/i2c.h (identical definitions may be repeated in C). */
#define OTC_OK 0
#define OTC_ERR_ARG (-3)   /* value or table entry not allowed */
#define OTC_ERR_STORE (-4) /* the store could not read or write */

#define OTC_SETTING_KEY_MAX 15 /* NVS's limit on key length */

typedef struct {
    const char *key;        /* also the console name; at most OTC_SETTING_KEY_MAX characters */
    int32_t min, max, def;  /* allowed range and default */
    const int32_t *choices; /* if not NULL, the value must also be one of these */
    uint8_t n_choices;
    const char *help;       /* one line for the console */
} otc_setting_def_t;

/* Where values are kept. Every function returns OTC_OK (0) or a negative error. */
typedef struct {
    void *ctx;
    int (*get)(void *ctx, const char *key, int32_t *value); /* error if the key is not stored */
    int (*set)(void *ctx, const char *key, int32_t value);  /* durable once it returns OTC_OK */
    int (*erase_all)(void *ctx);
} otc_store_t;

typedef struct {
    const otc_setting_def_t *defs;
    size_t count;
    int32_t *values; /* count entries, owned by the caller */
    const otc_store_t *store;
} otc_settings_t;

/* Whether `value` is allowed for this setting. */
bool otc_setting_allowed(const otc_setting_def_t *def, int32_t value);

/* Fill in every value from the store, using the default for anything missing or not allowed.
 * Returns how many stored values were rejected (0 normally), or a negative error if the
 * table itself is bad (a key too long or a default not allowed): a programming mistake. */
int otc_settings_load(otc_settings_t *s);

/* The index of a setting by key, or -1. */
int otc_settings_find(const otc_settings_t *s, const char *key);

/* Check, store and take a new value. OTC_ERR_ARG if not allowed (nothing changes), a store
 * error if it could not be written (the value is still taken, but will not survive a power
 * cycle). */
int otc_settings_set(otc_settings_t *s, int index, int32_t value);

/* Forget every stored value and go back to the defaults. */
int otc_settings_reset(otc_settings_t *s);

/* Describe what a setting allows, e.g. "-12..55" or "4000, 6000 or 8000". */
void otc_setting_describe(const otc_setting_def_t *def, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* OTC_SETTINGS_H */

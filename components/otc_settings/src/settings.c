#include "otc/settings.h"

#include <stdio.h>
#include <string.h>

bool otc_setting_allowed(const otc_setting_def_t *def, int32_t value)
{
    if (value < def->min || value > def->max) {
        return false;
    }
    if (def->choices == NULL) {
        return true;
    }
    for (uint8_t i = 0; i < def->n_choices; i++) {
        if (def->choices[i] == value) {
            return true;
        }
    }
    return false;
}

static bool def_ok(const otc_setting_def_t *def)
{
    return def->key != NULL && def->key[0] != '\0' && strlen(def->key) <= OTC_SETTING_KEY_MAX &&
           def->min <= def->max && otc_setting_allowed(def, def->def);
}

int otc_settings_load(otc_settings_t *s)
{
    for (size_t i = 0; i < s->count; i++) {
        if (!def_ok(&s->defs[i])) {
            return OTC_ERR_ARG;
        }
    }
    int rejected = 0;
    for (size_t i = 0; i < s->count; i++) {
        const otc_setting_def_t *d = &s->defs[i];
        int32_t v;
        int err = s->store != NULL ? s->store->get(s->store->ctx, d->key, &v) : OTC_ERR_STORE;
        if (err != OTC_OK) {
            s->values[i] = d->def; /* never stored: the normal case on a new pack */
        } else if (otc_setting_allowed(d, v)) {
            s->values[i] = v;
        } else {
            s->values[i] = d->def;
            rejected++;
        }
    }
    return rejected;
}

int otc_settings_find(const otc_settings_t *s, const char *key)
{
    for (size_t i = 0; i < s->count; i++) {
        if (strcmp(s->defs[i].key, key) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int otc_settings_set(otc_settings_t *s, int index, int32_t value)
{
    if (index < 0 || (size_t)index >= s->count || !otc_setting_allowed(&s->defs[index], value)) {
        return OTC_ERR_ARG;
    }
    s->values[index] = value;
    if (s->store == NULL || s->store->set(s->store->ctx, s->defs[index].key, value) != OTC_OK) {
        return OTC_ERR_STORE;
    }
    return OTC_OK;
}

int otc_settings_reset(otc_settings_t *s)
{
    for (size_t i = 0; i < s->count; i++) {
        s->values[i] = s->defs[i].def;
    }
    if (s->store == NULL || s->store->erase_all(s->store->ctx) != OTC_OK) {
        return OTC_ERR_STORE;
    }
    return OTC_OK;
}

void otc_setting_describe(const otc_setting_def_t *def, char *out, size_t out_size)
{
    if (out_size == 0) {
        return;
    }
    out[0] = '\0';
    if (def->choices == NULL) {
        snprintf(out, out_size, "%ld..%ld", (long)def->min, (long)def->max);
        return;
    }
    size_t used = 0;
    for (uint8_t i = 0; i < def->n_choices && used < out_size; i++) {
        const char *sep = i == 0 ? "" : i + 1 == def->n_choices ? " or " : ", ";
        int n = snprintf(out + used, out_size - used, "%s%ld", sep, (long)def->choices[i]);
        if (n < 0) {
            break;
        }
        used += (size_t)n;
    }
}

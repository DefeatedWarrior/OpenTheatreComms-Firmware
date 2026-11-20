#include <string.h>

#include "otc/settings.h"
#include "otc_test.h"

/* A store in an array, with switches to make it fail. */
typedef struct {
    struct {
        char key[OTC_SETTING_KEY_MAX + 1];
        int32_t value;
        bool used;
    } item[16];
    bool fail_get, fail_set, fail_erase;
    int writes;
} fake_store_t;

static int fake_get(void *ctx, const char *key, int32_t *value)
{
    fake_store_t *f = ctx;
    if (f->fail_get) {
        return OTC_ERR_STORE;
    }
    for (int i = 0; i < 16; i++) {
        if (f->item[i].used && strcmp(f->item[i].key, key) == 0) {
            *value = f->item[i].value;
            return OTC_OK;
        }
    }
    return OTC_ERR_STORE;
}

static int fake_set(void *ctx, const char *key, int32_t value)
{
    fake_store_t *f = ctx;
    if (f->fail_set) {
        return OTC_ERR_STORE;
    }
    int free_slot = -1;
    for (int i = 0; i < 16; i++) {
        if (f->item[i].used && strcmp(f->item[i].key, key) == 0) {
            f->item[i].value = value;
            f->writes++;
            return OTC_OK;
        }
        if (!f->item[i].used && free_slot < 0) {
            free_slot = i;
        }
    }
    if (free_slot < 0) {
        return OTC_ERR_STORE;
    }
    strcpy(f->item[free_slot].key, key);
    f->item[free_slot].value = value;
    f->item[free_slot].used = true;
    f->writes++;
    return OTC_OK;
}

static int fake_erase(void *ctx)
{
    fake_store_t *f = ctx;
    if (f->fail_erase) {
        return OTC_ERR_STORE;
    }
    memset(f->item, 0, sizeof f->item);
    return OTC_OK;
}

static const int32_t BANDS[] = {4000, 6000, 8000};
static const otc_setting_def_t DEFS[] = {
    {"vol", -57, 6, -10, NULL, 0, "earpiece volume, dB"},
    {"band", 4000, 8000, 6000, BANDS, 3, "audio band, Hz"},
    {"fec", 0, 1, 1, NULL, 0, "loss recovery"},
};
#define COUNT (sizeof DEFS / sizeof DEFS[0])

static fake_store_t fake;
static const otc_store_t store = {&fake, fake_get, fake_set, fake_erase};
static int32_t values[COUNT];

static otc_settings_t fresh(void)
{
    otc_settings_t s = {DEFS, COUNT, values, &store};
    memset(values, 0x55, sizeof values);
    return s;
}

static void test_new_pack_gets_defaults(void)
{
    memset(&fake, 0, sizeof fake);
    otc_settings_t s = fresh();
    CHECK_EQ(otc_settings_load(&s), 0);
    CHECK_EQ(values[0], -10);
    CHECK_EQ(values[1], 6000);
    CHECK_EQ(values[2], 1);
    CHECK_EQ(fake.writes, 0); /* loading never writes */
}

static void test_set_survives_reload(void)
{
    memset(&fake, 0, sizeof fake);
    otc_settings_t s = fresh();
    otc_settings_load(&s);
    CHECK_EQ(otc_settings_set(&s, otc_settings_find(&s, "vol"), -20), OTC_OK);
    CHECK_EQ(otc_settings_set(&s, otc_settings_find(&s, "band"), 8000), OTC_OK);
    s = fresh(); /* as after a power cycle */
    CHECK_EQ(otc_settings_load(&s), 0);
    CHECK_EQ(values[0], -20);
    CHECK_EQ(values[1], 8000);
    CHECK_EQ(values[2], 1);
}

static void test_refuses_values_not_allowed(void)
{
    memset(&fake, 0, sizeof fake);
    otc_settings_t s = fresh();
    otc_settings_load(&s);
    int band = otc_settings_find(&s, "band");
    CHECK_EQ(otc_settings_set(&s, band, 5000), OTC_ERR_ARG); /* in range, but not a choice */
    CHECK_EQ(otc_settings_set(&s, band, 9000), OTC_ERR_ARG);
    CHECK_EQ(otc_settings_set(&s, 0, 7), OTC_ERR_ARG);
    CHECK_EQ(otc_settings_set(&s, -1, 0), OTC_ERR_ARG);
    CHECK_EQ(otc_settings_set(&s, (int)COUNT, 0), OTC_ERR_ARG);
    CHECK_EQ(values[band], 6000);
    CHECK_EQ(values[0], -10);
    CHECK_EQ(fake.writes, 0);
    CHECK_EQ(otc_settings_find(&s, "nope"), -1);
}

/* A value stored by an older firmware that the table no longer allows: back to the default,
 * and counted, but the others still load. */
static void test_bad_stored_values_fall_back(void)
{
    memset(&fake, 0, sizeof fake);
    fake_set(&fake, "band", 12000);
    fake_set(&fake, "vol", 99);
    fake_set(&fake, "fec", 0);
    otc_settings_t s = fresh();
    CHECK_EQ(otc_settings_load(&s), 2);
    CHECK_EQ(values[0], -10);
    CHECK_EQ(values[1], 6000);
    CHECK_EQ(values[2], 0);
}

/* A broken store must not stop the pack: defaults, and the value is still used this session. */
static void test_store_failures(void)
{
    memset(&fake, 0, sizeof fake);
    fake_set(&fake, "vol", -30);
    fake.fail_get = true;
    otc_settings_t s = fresh();
    CHECK_EQ(otc_settings_load(&s), 0);
    CHECK_EQ(values[0], -10);
    fake.fail_get = false;
    fake.fail_set = true;
    CHECK_EQ(otc_settings_set(&s, 0, -5), OTC_ERR_STORE);
    CHECK_EQ(values[0], -5);
    fake.fail_set = false;

    otc_settings_t none = {DEFS, COUNT, values, NULL};
    CHECK_EQ(otc_settings_load(&none), 0);
    CHECK_EQ(values[1], 6000);
    CHECK_EQ(otc_settings_set(&none, 1, 4000), OTC_ERR_STORE);
    CHECK_EQ(values[1], 4000);
}

static void test_reset(void)
{
    memset(&fake, 0, sizeof fake);
    otc_settings_t s = fresh();
    otc_settings_load(&s);
    otc_settings_set(&s, 0, 0);
    otc_settings_set(&s, 2, 0);
    CHECK_EQ(otc_settings_reset(&s), OTC_OK);
    CHECK_EQ(values[0], -10);
    CHECK_EQ(values[2], 1);
    s = fresh();
    otc_settings_load(&s);
    CHECK_EQ(values[0], -10);
    CHECK_EQ(values[2], 1);
    fake.fail_erase = true;
    CHECK_EQ(otc_settings_reset(&s), OTC_ERR_STORE);
}

static void test_bad_tables(void)
{
    int32_t v[1];
    const otc_setting_def_t long_key[] = {{"a_key_far_too_long", 0, 1, 0, NULL, 0, ""}};
    otc_settings_t s = {long_key, 1, v, &store};
    CHECK_EQ(otc_settings_load(&s), OTC_ERR_ARG);
    const otc_setting_def_t bad_default[] = {{"x", 0, 1, 2, NULL, 0, ""}};
    s.defs = bad_default;
    CHECK_EQ(otc_settings_load(&s), OTC_ERR_ARG);
    const otc_setting_def_t default_not_a_choice[] = {{"band", 4000, 8000, 5000, BANDS, 3, ""}};
    s.defs = default_not_a_choice;
    CHECK_EQ(otc_settings_load(&s), OTC_ERR_ARG);
}

static void test_describe(void)
{
    char buf[40];
    otc_setting_describe(&DEFS[0], buf, sizeof buf);
    CHECK(strcmp(buf, "-57..6") == 0);
    otc_setting_describe(&DEFS[1], buf, sizeof buf);
    CHECK(strcmp(buf, "4000, 6000 or 8000") == 0);
    otc_setting_describe(&DEFS[1], buf, 8); /* truncated, still terminated */
    CHECK(strlen(buf) == 7);
}

int main(void)
{
    test_new_pack_gets_defaults();
    test_set_survives_reload();
    test_refuses_values_not_allowed();
    test_bad_stored_values_fall_back();
    test_store_failures();
    test_reset();
    test_bad_tables();
    test_describe();
    return TEST_RESULT();
}

/* SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <string.h>

#include "kv_mem.h"
#include "settings_store.h"
#include "test.h"

/* ---- application layout, version 2 ---- */
typedef struct {
    char name[12];
    char serial[16];
    uint8_t alerts_enabled;
    uint16_t idle_timeout_s;
} app_settings_t;

enum { ID_NAME = 1, ID_SERIAL = 2, ID_ALERTS = 3, ID_IDLE = 4, ID_LEGACY_TIMEOUT_MIN = 9 };

static bool valid_cstring(const void *v, size_t n)
{
    const char *s = v;
    const char *nul = memchr(s, '\0', n);
    return nul != NULL && nul != s; /* NUL-terminated and non-empty */
}

static bool valid_bool(const void *v, size_t n)
{
    (void)n;
    return *(const uint8_t *)v <= 1;
}

static bool valid_timeout(const void *v, size_t n)
{
    uint16_t t;
    (void)n;
    memcpy(&t, v, sizeof(t));
    return t >= 10 && t <= 3600;
}

static const settings_field_t k_fields[] = {
    { ID_NAME, offsetof(app_settings_t, name), 12, valid_cstring },
    { ID_SERIAL, offsetof(app_settings_t, serial), 16, valid_cstring },
    { ID_ALERTS, offsetof(app_settings_t, alerts_enabled), 1, valid_bool },
    { ID_IDLE, offsetof(app_settings_t, idle_timeout_s), 2, valid_timeout },
};

static const app_settings_t k_defaults = {
    .name = "hub",
    .serial = "UNSET",
    .alerts_enabled = 1,
    .idle_timeout_s = 600,
};

/* v1 stored the timeout in minutes as one byte under another id */
static int migrate(settings_store_t *s, uint8_t from)
{
    app_settings_t *ram = s->ram;
    if (from != 1) {
        return -EINVAL;
    }
    (void)settings_read_record(s, ID_NAME, ram->name, sizeof(ram->name));
    (void)settings_read_record(s, ID_SERIAL, ram->serial, sizeof(ram->serial));
    uint8_t minutes;
    if (settings_read_record(s, ID_LEGACY_TIMEOUT_MIN, &minutes, 1) == 1) {
        ram->idle_timeout_s = (uint16_t)(minutes * 60u);
    }
    return 0;
}

typedef struct {
    kv_mem_t mem;
    kv_backend_t kv;
    app_settings_t ram;
    settings_store_t store;
} fixture_t;

static void fixture_init(fixture_t *f, uint8_t version)
{
    kv_mem_init(&f->mem, &f->kv);
    f->store = (settings_store_t){
        .kv = &f->kv,
        .version = version,
        .fields = k_fields,
        .field_count = 4,
        .ram = &f->ram,
        .defaults = &k_defaults,
        .ram_size = sizeof(app_settings_t),
        .migrate = migrate,
    };
}

/* simulate a reboot: same flash, fresh RAM */
static void reboot(fixture_t *f, uint8_t version)
{
    memset(&f->ram, 0xA5, sizeof(f->ram));
    f->store.version = version;
}

static void test_fresh_then_loaded(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_FRESH);
    CHECK(strcmp(f.ram.name, "hub") == 0);

    const char sn[16] = "SN-0001";
    CHECK_EQ(settings_set(&f.store, ID_SERIAL, sn, sizeof(sn)), 0);

    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_LOADED);
    CHECK(strcmp(f.ram.serial, "SN-0001") == 0);
    CHECK_EQ(f.ram.idle_timeout_s, 600);
}

static void test_each_write_stores_two_versions(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    settings_init(&f.store);
    unsigned before = f.mem.write_count;
    uint8_t off = 0;
    settings_set(&f.store, ID_ALERTS, &off, 1);
    CHECK_EQ(f.mem.write_count - before, 2);
}

static void test_corrupt_newest_falls_back_to_twin(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    settings_init(&f.store);
    const char sn[16] = "SN-4242";
    settings_set(&f.store, ID_SERIAL, sn, sizeof(sn));

    CHECK(kv_mem_flip_bit(&f.mem, ID_SERIAL, 0, 10, 3)); /* payload bit of newest copy */
    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_LOADED);
    CHECK(strcmp(f.ram.serial, "SN-4242") == 0);
}

static void test_both_copies_corrupt_heals_with_default(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    settings_init(&f.store);
    /* corrupt every version of the record */
    for (unsigned age = 0; age < KV_MEM_HISTORY; age++) {
        kv_mem_flip_bit(&f.mem, ID_NAME, age, 9, 0);
    }
    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_REPAIRED);
    CHECK(strcmp(f.ram.name, "hub") == 0);
    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_LOADED); /* the fix was persisted */
}

static void test_corrupt_version_record_keeps_fields(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    settings_init(&f.store);
    const char sn[16] = "SN-7777";
    settings_set(&f.store, ID_SERIAL, sn, sizeof(sn));

    /* damage every stored copy of the version record (payload byte) */
    for (unsigned age = 0; age < KV_MEM_HISTORY; age++) {
        kv_mem_flip_bit(&f.mem, SETTINGS_VERSION_ID, age, 8, 0);
    }
    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_REPAIRED);
    CHECK(strcmp(f.ram.serial, "SN-7777") == 0); /* user data survived */

    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_LOADED); /* version record rewritten */
    CHECK(strcmp(f.ram.serial, "SN-7777") == 0);
}

static void test_validator_rejects_bad_value(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    settings_init(&f.store);
    uint16_t bad = 2;
    CHECK_EQ(settings_set(&f.store, ID_IDLE, &bad, sizeof(bad)), -EINVAL);
    CHECK_EQ(settings_set(&f.store, 77, &bad, sizeof(bad)), -EINVAL);
    CHECK_EQ(f.ram.idle_timeout_s, 600);
}

static void test_migration_from_v1(void)
{
    static fixture_t f;
    fixture_init(&f, 1);
    /* "old firmware": write v1 records through the same framing */
    uint8_t v1 = 1;
    settings_write_record(&f.store, SETTINGS_VERSION_ID, &v1, 1);
    char name[12] = "garage-hub";
    char serial[16] = "SN-OLD";
    uint8_t minutes = 15;
    settings_write_record(&f.store, ID_NAME, name, sizeof(name));
    settings_write_record(&f.store, ID_SERIAL, serial, sizeof(serial));
    settings_write_record(&f.store, ID_LEGACY_TIMEOUT_MIN, &minutes, 1);

    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_MIGRATED);
    CHECK(strcmp(f.ram.name, "garage-hub") == 0);
    CHECK_EQ(f.ram.idle_timeout_s, 900);
    CHECK_EQ(f.ram.alerts_enabled, 1); /* new field -> default */

    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_LOADED);
    CHECK_EQ(f.ram.idle_timeout_s, 900);
}

static void test_foreign_length_is_never_misread(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    settings_init(&f.store);
    /* an unframed blob of a different size from some older firmware */
    const uint8_t junk[5] = { 1, 2, 3, 4, 5 };
    kv_mem_put_raw(&f.mem, ID_SERIAL, junk, sizeof(junk));
    reboot(&f, 2);
    CHECK_EQ(settings_init(&f.store), SETTINGS_LOADED); /* older valid copies used */
    CHECK(strcmp(f.ram.serial, "UNSET") == 0);
}

static void test_write_failure_propagates(void)
{
    static fixture_t f;
    fixture_init(&f, 2);
    f.mem.fail_writes = true;
    CHECK_EQ(settings_init(&f.store), -EIO);
}

void suite_settings(void)
{
    printf("settings_store\n");
    RUN_TEST(test_fresh_then_loaded);
    RUN_TEST(test_each_write_stores_two_versions);
    RUN_TEST(test_corrupt_newest_falls_back_to_twin);
    RUN_TEST(test_both_copies_corrupt_heals_with_default);
    RUN_TEST(test_corrupt_version_record_keeps_fields);
    RUN_TEST(test_validator_rejects_bad_value);
    RUN_TEST(test_migration_from_v1);
    RUN_TEST(test_foreign_length_is_never_misread);
    RUN_TEST(test_write_failure_propagates);
}

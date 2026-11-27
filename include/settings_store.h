/*
 * SPDX-License-Identifier: MIT
 *
 * Versioned, power-fail tolerant settings on top of kv_backend_t.
 *
 * Each field is its own record so one bad write cannot take the whole
 * configuration down. Records are framed as
 *
 *      +-------+-------+-----------+-------------------+
 *      | magic | seq   | crc32     | payload (field)   |
 *      | u16   | u16   | u32       | size bytes        |
 *      +-------+-------+-----------+-------------------+
 *
 *  - Every write stores TWO consecutive versions. The sequence number makes
 *    them differ, so dedup-ing backends still store both, and a power loss
 *    during the second write leaves the first one intact.
 *  - Reads walk the history newest -> oldest and return the first version
 *    whose length, magic and CRC (over seq + payload) all check out.
 *  - A record of a different length is treated as foreign (older layout) and
 *    is never misinterpreted as the current one.
 *  - A version record drives schema migration: on mismatch the application
 *    migrate() hook can read old-layout records before everything is
 *    rewritten in the current layout.
 *  - Per-field validators replace invalid values by defaults and persist the fix.
 */
#ifndef SETTINGS_STORE_H
#define SETTINGS_STORE_H

#include "kv_backend.h"
#include "ph_common.h"

#define SETTINGS_VERSION_ID     0u   /**< reserved record id */
#define SETTINGS_MAX_FIELD_SIZE 64u
#define SETTINGS_SCAN_DEPTH     4u   /**< history versions inspected per read */

typedef struct {
    uint16_t id;      /**< never reuse an id across firmware versions */
    uint16_t offset;  /**< offsetof() in the RAM struct */
    uint16_t size;
    bool (*valid)(const void *value, size_t size); /**< optional */
} settings_field_t;

typedef struct settings_store settings_store_t;

/** Fill s->ram from records written by firmware using `from_version`. */
typedef int (*settings_migrate_fn)(settings_store_t *s, uint8_t from_version);

struct settings_store {
    const kv_backend_t *kv;
    uint8_t version;
    const settings_field_t *fields;
    size_t field_count;
    void *ram;              /**< live copy, owned by the application */
    const void *defaults;   /**< same layout as ram */
    size_t ram_size;
    settings_migrate_fn migrate; /**< optional */
    uint16_t seq;
};

typedef enum {
    SETTINGS_LOADED = 0,     /**< same version, loaded as-is */
    SETTINGS_REPAIRED,       /**< same version, some fields reset to defaults */
    SETTINGS_FRESH,          /**< nothing stored, defaults written */
    SETTINGS_MIGRATED,       /**< older version converted */
} settings_result_t;

/** @return a settings_result_t (>= 0) or a negative errno. */
int settings_init(settings_store_t *s);

/** Update one field in RAM and flash. @return 0 or negative errno. */
int settings_set(settings_store_t *s, uint16_t id, const void *value, size_t size);

/** Low level, for migrations: read one framed record of exactly `size` bytes. */
int settings_read_record(settings_store_t *s, uint16_t id, void *out, size_t size);

/** Low level: write one framed record (two versions). */
int settings_write_record(settings_store_t *s, uint16_t id, const void *value, size_t size);

#endif /* SETTINGS_STORE_H */

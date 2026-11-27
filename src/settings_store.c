/* SPDX-License-Identifier: MIT */
#include "settings_store.h"

#include <string.h>

#include "crc32.h"

#define FRAME_MAGIC  0x5354u /* "ST" */
#define FRAME_HDR    8u

/* Explicit little-endian serialisation: no packed structs, no alignment traps. */
static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t frame_crc(const uint8_t *frame, size_t size)
{
    uint32_t crc = crc32_update(0, frame + 2, 2); /* seq */
    return crc32_update(crc, frame + FRAME_HDR, size);
}

static const settings_field_t *field_by_id(const settings_store_t *s, uint16_t id)
{
    for (size_t i = 0; i < s->field_count; i++) {
        if (s->fields[i].id == id) {
            return &s->fields[i];
        }
    }
    return NULL;
}

static uint8_t *ram_ptr(settings_store_t *s, const settings_field_t *f)
{
    return (uint8_t *)s->ram + f->offset;
}

static const uint8_t *default_ptr(const settings_store_t *s, const settings_field_t *f)
{
    return (const uint8_t *)s->defaults + f->offset;
}

int settings_write_record(settings_store_t *s, uint16_t id, const void *value, size_t size)
{
    uint8_t frame[FRAME_HDR + SETTINGS_MAX_FIELD_SIZE];

    if (size == 0 || size > SETTINGS_MAX_FIELD_SIZE) {
        return -EINVAL;
    }
    memcpy(frame + FRAME_HDR, value, size);
    put_u16(frame, FRAME_MAGIC);

    for (int copy = 0; copy < 2; copy++) {
        put_u16(frame + 2, ++s->seq);
        put_u32(frame + 4, frame_crc(frame, size));
        int rc = s->kv->write(s->kv->ctx, id, frame, FRAME_HDR + size);
        if (rc < 0) {
            return rc;
        }
    }
    return 0;
}

int settings_read_record(settings_store_t *s, uint16_t id, void *out, size_t size)
{
    uint8_t frame[FRAME_HDR + SETTINGS_MAX_FIELD_SIZE];
    int result = -ENOENT;

    if (size == 0 || size > SETTINGS_MAX_FIELD_SIZE) {
        return -EINVAL;
    }
    for (unsigned age = 0; age < SETTINGS_SCAN_DEPTH; age++) {
        int rc = s->kv->read_hist(s->kv->ctx, id, frame, FRAME_HDR + size, age);
        if (rc == -ENOENT) {
            break; /* no older versions */
        }
        if (rc != (int)(FRAME_HDR + size) || get_u16(frame) != FRAME_MAGIC ||
            get_u32(frame + 4) != frame_crc(frame, size)) {
            result = -EINVAL; /* present but foreign or corrupt: try older */
            continue;
        }
        /* keep the sequence monotonic across reboots */
        uint16_t seq = get_u16(frame + 2);
        if ((int16_t)(seq - s->seq) > 0) {
            s->seq = seq;
        }
        memcpy(out, frame + FRAME_HDR, size);
        return (int)size;
    }
    return result;
}

static int write_all(settings_store_t *s)
{
    int rc = settings_write_record(s, SETTINGS_VERSION_ID, &s->version, sizeof(s->version));
    for (size_t i = 0; rc == 0 && i < s->field_count; i++) {
        const settings_field_t *f = &s->fields[i];
        rc = settings_write_record(s, f->id, ram_ptr(s, f), f->size);
    }
    return rc;
}

/* Reset invalid fields to defaults. @return number of fields fixed. */
static size_t validate_all(settings_store_t *s, bool persist, int *rc)
{
    size_t fixed = 0;
    *rc = 0;
    for (size_t i = 0; i < s->field_count; i++) {
        const settings_field_t *f = &s->fields[i];
        if (f->valid && !f->valid(ram_ptr(s, f), f->size)) {
            memcpy(ram_ptr(s, f), default_ptr(s, f), f->size);
            fixed++;
            if (persist) {
                int w = settings_write_record(s, f->id, ram_ptr(s, f), f->size);
                if (w < 0) {
                    *rc = w;
                }
            }
        }
    }
    return fixed;
}

int settings_init(settings_store_t *s)
{
    uint8_t stored_version = 0;
    int rc;

    s->seq = 0;
    memcpy(s->ram, s->defaults, s->ram_size);

    bool version_repaired = false;
    rc = settings_read_record(s, SETTINGS_VERSION_ID, &stored_version, sizeof(stored_version));
    if (rc == -EINVAL) {
        /*
         * The version record exists but every copy is damaged. Do not wipe
         * the whole configuration for one bad record: each field has its own
         * CRC and length check, so assume the current layout, load what is
         * valid, and rewrite the version record.
         */
        rc = settings_write_record(s, SETTINGS_VERSION_ID, &s->version, sizeof(s->version));
        if (rc < 0) {
            return rc;
        }
        stored_version = s->version;
        version_repaired = true;
    } else if (rc < 0) {
        /* nothing stored: first boot -> defaults */
        rc = write_all(s);
        return rc < 0 ? rc : SETTINGS_FRESH;
    }

    if (stored_version != s->version) {
        if (s->migrate) {
            rc = s->migrate(s, stored_version);
            if (rc < 0) {
                memcpy(s->ram, s->defaults, s->ram_size);
            }
        }
        (void)validate_all(s, false, &rc);
        rc = write_all(s);
        return rc < 0 ? rc : SETTINGS_MIGRATED;
    }

    size_t fixed = 0;
    for (size_t i = 0; i < s->field_count; i++) {
        const settings_field_t *f = &s->fields[i];
        if (settings_read_record(s, f->id, ram_ptr(s, f), f->size) < 0) {
            /* missing or corrupt in every copy: heal with the default */
            memcpy(ram_ptr(s, f), default_ptr(s, f), f->size);
            rc = settings_write_record(s, f->id, ram_ptr(s, f), f->size);
            if (rc < 0) {
                return rc;
            }
            fixed++;
        }
    }
    fixed += validate_all(s, true, &rc);
    if (rc < 0) {
        return rc;
    }
    return (fixed || version_repaired) ? SETTINGS_REPAIRED : SETTINGS_LOADED;
}

int settings_set(settings_store_t *s, uint16_t id, const void *value, size_t size)
{
    const settings_field_t *f = field_by_id(s, id);

    if (!f || size != f->size) {
        return -EINVAL;
    }
    if (f->valid && !f->valid(value, size)) {
        return -EINVAL;
    }
    int rc = settings_write_record(s, id, value, size);
    if (rc == 0) {
        memcpy(ram_ptr(s, f), value, size);
    }
    return rc;
}

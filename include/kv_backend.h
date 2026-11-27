/*
 * SPDX-License-Identifier: MIT
 *
 * Minimal key/value flash backend interface with history access.
 *
 * The semantics deliberately match log-structured flash stores such as
 * Zephyr NVS: every write appends a new version of the record, and older
 * versions stay readable until garbage collection reclaims them.
 * See port/zephyr/kv_nvs.c for the NVS adapter and src/kv_mem.c for the
 * RAM implementation used by the tests.
 */
#ifndef KV_BACKEND_H
#define KV_BACKEND_H

#include "ph_common.h"

typedef struct {
    /** Append a new version of record `id`. @return bytes written or <0. */
    int (*write)(void *ctx, uint16_t id, const void *data, size_t len);
    /**
     * Read version `age` of record `id` (0 = newest), copying at most `len`
     * bytes. @return the STORED length of that version (may differ from
     * `len`), or -ENOENT.
     */
    int (*read_hist)(void *ctx, uint16_t id, void *buf, size_t len, unsigned age);
    void *ctx;
} kv_backend_t;

#endif /* KV_BACKEND_H */

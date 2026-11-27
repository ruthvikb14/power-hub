/*
 * SPDX-License-Identifier: MIT
 *
 * Fixed-capacity, overwrite-oldest ring buffer for fixed-size records
 * (event logs, wake-up history...). The storage is supplied by the caller so
 * the module never allocates.
 */
#ifndef RING_LOG_H
#define RING_LOG_H

#include "ph_common.h"

typedef struct {
    uint8_t *storage;
    size_t elem_size;
    size_t capacity;
    size_t head;  /**< next write slot */
    size_t count;
    uint32_t overwritten;
} ring_log_t;

void ring_log_init(ring_log_t *rl, void *storage, size_t elem_size, size_t capacity);
void ring_log_push(ring_log_t *rl, const void *elem);
size_t ring_log_count(const ring_log_t *rl);

/** Copy entry `i` (0 == oldest). @return false if out of range. */
bool ring_log_get(const ring_log_t *rl, size_t i, void *out);

void ring_log_clear(ring_log_t *rl);

#endif /* RING_LOG_H */

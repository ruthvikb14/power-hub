/* SPDX-License-Identifier: MIT */
#include "ring_log.h"

#include <string.h>

void ring_log_init(ring_log_t *rl, void *storage, size_t elem_size, size_t capacity)
{
    rl->storage = storage;
    rl->elem_size = elem_size;
    rl->capacity = capacity;
    ring_log_clear(rl);
}

void ring_log_clear(ring_log_t *rl)
{
    rl->head = 0;
    rl->count = 0;
    rl->overwritten = 0;
}

void ring_log_push(ring_log_t *rl, const void *elem)
{
    if (rl->capacity == 0 || rl->elem_size == 0) {
        rl->overwritten++; /* nowhere to store it */
        return;
    }
    memcpy(rl->storage + rl->head * rl->elem_size, elem, rl->elem_size);
    rl->head = (rl->head + 1u) % rl->capacity;
    if (rl->count < rl->capacity) {
        rl->count++;
    } else {
        rl->overwritten++;
    }
}

size_t ring_log_count(const ring_log_t *rl)
{
    return rl->count;
}

bool ring_log_get(const ring_log_t *rl, size_t i, void *out)
{
    if (i >= rl->count) {
        return false;
    }
    const size_t oldest = (rl->head + rl->capacity - rl->count) % rl->capacity;
    const size_t slot = (oldest + i) % rl->capacity;
    memcpy(out, rl->storage + slot * rl->elem_size, rl->elem_size);
    return true;
}

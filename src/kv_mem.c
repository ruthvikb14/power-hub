/* SPDX-License-Identifier: MIT */
#include "kv_mem.h"

#include <string.h>

static kv_mem_slot_t *find_slot(kv_mem_t *mem, uint16_t id, bool create)
{
    kv_mem_slot_t *free_slot = NULL;

    for (size_t i = 0; i < KV_MEM_MAX_IDS; i++) {
        kv_mem_slot_t *s = &mem->slots[i];
        if (s->used && s->id == id) {
            return s;
        }
        if (!s->used && !free_slot) {
            free_slot = s;
        }
    }
    if (create && free_slot) {
        memset(free_slot, 0, sizeof(*free_slot));
        free_slot->used = true;
        free_slot->id = id;
        return free_slot;
    }
    return NULL;
}

static const kv_mem_version_t *version_at(const kv_mem_slot_t *s, unsigned age)
{
    if (age >= s->versions) {
        return NULL;
    }
    unsigned idx = (s->newest + KV_MEM_HISTORY - age) % KV_MEM_HISTORY;
    return &s->hist[idx];
}

int kv_mem_put_raw(kv_mem_t *mem, uint16_t id, const void *data, size_t len)
{
    if (mem->fail_writes) {
        return -EIO;
    }
    if (len > KV_MEM_MAX_LEN) {
        return -ENOSPC;
    }
    kv_mem_slot_t *s = find_slot(mem, id, true);
    if (!s) {
        return -ENOSPC;
    }
    s->newest = (uint8_t)((s->versions == 0) ? 0u : (s->newest + 1u) % KV_MEM_HISTORY);
    memcpy(s->hist[s->newest].data, data, len);
    s->hist[s->newest].len = len;
    if (s->versions < KV_MEM_HISTORY) {
        s->versions++;
    }
    mem->write_count++;
    return (int)len;
}

static int mem_write(void *ctx, uint16_t id, const void *data, size_t len)
{
    return kv_mem_put_raw(ctx, id, data, len);
}

static int mem_read_hist(void *ctx, uint16_t id, void *buf, size_t len, unsigned age)
{
    kv_mem_slot_t *s = find_slot(ctx, id, false);
    const kv_mem_version_t *v = s ? version_at(s, age) : NULL;

    if (!v) {
        return -ENOENT;
    }
    memcpy(buf, v->data, PH_MIN(len, v->len));
    return (int)v->len;
}

void kv_mem_init(kv_mem_t *mem, kv_backend_t *out_backend)
{
    memset(mem, 0, sizeof(*mem));
    out_backend->write = mem_write;
    out_backend->read_hist = mem_read_hist;
    out_backend->ctx = mem;
}

bool kv_mem_flip_bit(kv_mem_t *mem, uint16_t id, unsigned age, size_t byte, uint8_t bit)
{
    kv_mem_slot_t *s = find_slot(mem, id, false);
    kv_mem_version_t *v = s ? (kv_mem_version_t *)version_at(s, age) : NULL;

    if (!v || byte >= v->len) {
        return false;
    }
    v->data[byte] ^= (uint8_t)(1u << (bit & 7u));
    return true;
}

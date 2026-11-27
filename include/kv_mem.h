/*
 * SPDX-License-Identifier: MIT
 *
 * RAM implementation of kv_backend_t, with fault-injection helpers for tests
 * (bit flips, write failures).
 */
#ifndef KV_MEM_H
#define KV_MEM_H

#include "kv_backend.h"

#define KV_MEM_MAX_IDS   16
#define KV_MEM_HISTORY   4
#define KV_MEM_MAX_LEN   96

typedef struct {
    uint8_t data[KV_MEM_MAX_LEN];
    size_t len;
} kv_mem_version_t;

typedef struct {
    bool used;
    uint16_t id;
    uint8_t versions;  /**< valid entries in hist */
    uint8_t newest;    /**< index of the newest entry */
    kv_mem_version_t hist[KV_MEM_HISTORY];
} kv_mem_slot_t;

typedef struct {
    kv_mem_slot_t slots[KV_MEM_MAX_IDS];
    unsigned write_count;
    bool fail_writes;
} kv_mem_t;

void kv_mem_init(kv_mem_t *mem, kv_backend_t *out_backend);

/** Flip one bit of a stored version. @return false if it does not exist. */
bool kv_mem_flip_bit(kv_mem_t *mem, uint16_t id, unsigned age, size_t byte, uint8_t bit);

/** Store raw bytes as a new version, bypassing any framing (simulates an old firmware). */
int kv_mem_put_raw(kv_mem_t *mem, uint16_t id, const void *data, size_t len);

#endif /* KV_MEM_H */

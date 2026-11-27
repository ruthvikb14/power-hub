/* SPDX-License-Identifier: MIT */
#ifndef CRC32_H
#define CRC32_H

#include "ph_common.h"

/** CRC-32/IEEE 802.3 (reflected, poly 0xEDB88320). Pass 0 as `crc` to start. */
uint32_t crc32_update(uint32_t crc, const void *data, size_t len);

static inline uint32_t crc32_compute(const void *data, size_t len)
{
    return crc32_update(0, data, len);
}

#endif /* CRC32_H */

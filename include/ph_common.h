/*
 * SPDX-License-Identifier: MIT
 *
 * Common helpers shared by every power-hub module.
 * Everything in src/ is plain C99 with no OS dependency, so it can be
 * unit-tested on a PC and linked unchanged into an RTOS image.
 */
#ifndef PH_COMMON_H
#define PH_COMMON_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef ETIMEDOUT
#define ETIMEDOUT 110
#endif

#define PH_ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define PH_MIN(a, b)     ((a) < (b) ? (a) : (b))
#define PH_MAX(a, b)     ((a) > (b) ? (a) : (b))

/** Wrap-safe check of a 32-bit millisecond deadline. */
static inline bool ph_time_reached(uint32_t now_ms, uint32_t deadline_ms)
{
    return (int32_t)(now_ms - deadline_ms) >= 0;
}

/** Saturating increment for 16-bit second counters. */
static inline uint16_t ph_sat_inc_u16(uint16_t v)
{
    return (v == UINT16_MAX) ? v : (uint16_t)(v + 1u);
}

#endif /* PH_COMMON_H */

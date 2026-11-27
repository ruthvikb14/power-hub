/*
 * SPDX-License-Identifier: MIT
 *
 * Latched, descending threshold alerts (e.g. "battery 20 % / 15 % / 10 % / 5 %").
 *
 *  - each threshold fires once when the level falls to or below it
 *  - a fast drop that skips thresholds fires only the deepest one and marks
 *    the shallower ones as done (no burst of stale alerts)
 *  - a threshold re-arms only when the level rises above it by `hysteresis`,
 *    so a value oscillating around a threshold does not spam alerts
 */
#ifndef LEVEL_ALERTS_H
#define LEVEL_ALERTS_H

#include "ph_common.h"

#define LEVEL_ALERTS_MAX 16

typedef struct {
    const uint8_t *thresholds; /**< strictly descending */
    size_t count;
    uint8_t hysteresis;
    uint16_t fired_mask;
    bool enabled;
} level_alerts_t;

/** @return 0, or -EINVAL if the table is too long or not strictly descending. */
int level_alerts_init(level_alerts_t *la, const uint8_t *thresholds, size_t count,
                      uint8_t hysteresis);

void level_alerts_enable(level_alerts_t *la, bool enable);

/** @return index of the threshold that just fired (0 = shallowest), or -1. */
int level_alerts_update(level_alerts_t *la, uint8_t level);

#endif /* LEVEL_ALERTS_H */

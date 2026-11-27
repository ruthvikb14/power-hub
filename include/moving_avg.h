/*
 * SPDX-License-Identifier: MIT
 *
 * Integer moving average with "stuck sensor" detection.
 *
 * Some ADC channels silently stop updating (a sense block that was powered
 * down, a one-shot conversion that never re-triggered...). A full window of
 * identical samples is a cheap, reliable signal to re-arm the measurement.
 */
#ifndef MOVING_AVG_H
#define MOVING_AVG_H

#include "ph_common.h"

#define MAVG_MAX_WINDOW 16

typedef struct {
    int16_t samples[MAVG_MAX_WINDOW];
    uint8_t window;
    uint8_t next;
    uint8_t count;
} moving_avg_t;

/** @return 0, or -EINVAL if window is 0 or > MAVG_MAX_WINDOW. */
int mavg_init(moving_avg_t *m, uint8_t window);
void mavg_push(moving_avg_t *m, int16_t sample);

/** Mean rounded to nearest (halves away from zero). 0 when empty. */
int16_t mavg_mean(const moving_avg_t *m);

/** True when the window is full and every sample is identical. */
bool mavg_is_stuck(const moving_avg_t *m);

#endif /* MOVING_AVG_H */

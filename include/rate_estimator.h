/*
 * SPDX-License-Identifier: MIT
 *
 * Rotation rate from a hardware pulse count, plus a spike filter.
 *
 * On target the pulses are counted by a timer in counter mode fed by a GPIO
 * event through the event-routing fabric (no CPU wake-up per pulse, see
 * port/zephyr/pulse_counter_nrfx.c). This module only turns counts into rpm
 * and rejects implausible jumps caused by EMI on long cables.
 */
#ifndef RATE_ESTIMATOR_H
#define RATE_ESTIMATOR_H

#include "ph_common.h"

/** Integer rpm, rounded to nearest. Returns 0 for a zero period or ppr. */
uint16_t rate_rpm_from_pulses(uint32_t pulses, uint32_t period_ms, uint16_t pulses_per_rev);

typedef struct {
    uint16_t max_step;      /**< largest believable change per sample */
    uint8_t accept_after;   /**< consecutive consistent outliers that become the new truth */
    uint16_t value;
    uint16_t candidate;
    uint8_t streak;
} rate_filter_t;

void rate_filter_init(rate_filter_t *f, uint16_t max_step, uint8_t accept_after);

/**
 * @return filtered value. Decreases are accepted immediately (noise only adds
 *         pulses); large increases are held off until they repeat.
 */
uint16_t rate_filter_apply(rate_filter_t *f, uint16_t raw);

#endif /* RATE_ESTIMATOR_H */

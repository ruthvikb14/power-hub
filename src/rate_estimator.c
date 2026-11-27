/* SPDX-License-Identifier: MIT */
#include "rate_estimator.h"

static uint16_t abs_diff(uint16_t a, uint16_t b)
{
    return (uint16_t)(a > b ? a - b : b - a);
}

uint16_t rate_rpm_from_pulses(uint32_t pulses, uint32_t period_ms, uint16_t pulses_per_rev)
{
    if (period_ms == 0 || pulses_per_rev == 0) {
        return 0;
    }
    /* rpm = pulses / ppr * 60000 / period_ms ; 64-bit to avoid overflow */
    const uint64_t num = (uint64_t)pulses * 60000u;
    const uint64_t den = (uint64_t)pulses_per_rev * period_ms;
    const uint64_t rpm = (num + den / 2u) / den;
    return (uint16_t)(rpm > UINT16_MAX ? UINT16_MAX : rpm);
}

void rate_filter_init(rate_filter_t *f, uint16_t max_step, uint8_t accept_after)
{
    *f = (rate_filter_t){ 0 };
    f->max_step = max_step;
    f->accept_after = accept_after ? accept_after : 1u;
}

uint16_t rate_filter_apply(rate_filter_t *f, uint16_t raw)
{
    /*
     * Asymmetric: noise on a pulse line can only ADD edges, so any decrease is
     * trusted at once. Holding a stale high value after a stop would make the
     * rest of the system believe the generator still delivers power.
     */
    if (raw <= f->value || abs_diff(raw, f->value) <= f->max_step) {
        f->value = raw;
        f->streak = 0;
        return f->value;
    }
    /* outlier: believe it only if it repeats consistently */
    if (f->streak > 0 && abs_diff(raw, f->candidate) <= f->max_step) {
        f->streak++;
    } else {
        f->streak = 1;
    }
    f->candidate = raw;
    if (f->streak >= f->accept_after) {
        f->value = raw;
        f->streak = 0;
    }
    return f->value;
}

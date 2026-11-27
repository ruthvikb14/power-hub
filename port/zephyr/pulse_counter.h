/* SPDX-License-Identifier: MIT */
#ifndef PULSE_COUNTER_H
#define PULSE_COUNTER_H

#include <stdbool.h>
#include <stdint.h>

#ifndef PULSE_COUNTER_TIMER_IDX
#define PULSE_COUNTER_TIMER_IDX 1
#endif

typedef void (*pulse_wake_cb_t)(void);

/** Route edges on `pin` into a hardware counter. `wake_cb` runs (ISR) on an edge while suspended. */
int pulse_counter_init(uint32_t pin, pulse_wake_cb_t wake_cb);

/** Pulses since the previous call. */
uint32_t pulse_counter_take(void);

/** Stop counting, arm the low-power SENSE wake-up. */
int pulse_counter_suspend(void);

/** Back to hardware counting. */
int pulse_counter_resume(void);

#endif /* PULSE_COUNTER_H */

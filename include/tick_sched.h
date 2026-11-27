/*
 * SPDX-License-Identifier: MIT
 *
 * Multi-rate tick fan-out from a single base period.
 *
 * One low-priority thread sleeps for the base period and calls
 * tick_sched_advance(); each job fires when its own period elapses. On
 * target the job callbacks only post RTOS event flags, so worker threads
 * stay blocked (and the CPU asleep) until there is real work.
 */
#ifndef TICK_SCHED_H
#define TICK_SCHED_H

#include "ph_common.h"

typedef struct {
    uint32_t period_ms;
    void (*fn)(void *arg);
    void *arg;
    uint32_t elapsed_ms;
} tick_job_t;

/** Advance all jobs by `dt_ms`. A job late by several periods fires once per period. */
void tick_sched_advance(tick_job_t *jobs, size_t count, uint32_t dt_ms);

#endif /* TICK_SCHED_H */

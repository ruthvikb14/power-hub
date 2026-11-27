/* SPDX-License-Identifier: MIT */
#include "tick_sched.h"

void tick_sched_advance(tick_job_t *jobs, size_t count, uint32_t dt_ms)
{
    for (size_t i = 0; i < count; i++) {
        tick_job_t *j = &jobs[i];
        if (j->period_ms == 0) {
            continue;
        }
        j->elapsed_ms += dt_ms;
        while (j->elapsed_ms >= j->period_ms) {
            j->elapsed_ms -= j->period_ms;
            j->fn(j->arg);
        }
    }
}

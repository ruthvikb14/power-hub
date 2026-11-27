/* SPDX-License-Identifier: MIT */
#include "fault_reporter.h"

void fault_reporter_init(fault_reporter_t *fr, void (*on_queued)(void *user), void *user)
{
    *fr = (fault_reporter_t){ 0 };
    fr->on_queued = on_queued;
    fr->user = user;
}

static void enqueue(fault_reporter_t *fr, uint8_t msg)
{
    if (fr->count == FAULT_QUEUE_LEN) {
        /* drop oldest: the newest state is the most useful one */
        fr->head = (uint8_t)((fr->head + 1u) % FAULT_QUEUE_LEN);
        fr->count--;
        fr->dropped++;
    }
    uint8_t tail = (uint8_t)((fr->head + fr->count) % FAULT_QUEUE_LEN);
    fr->queue[tail] = msg;
    fr->count++;
}

bool fault_report(fault_reporter_t *fr, uint8_t code, bool active)
{
    if (code == 0 || code > FAULT_CODE_MAX) {
        return false;
    }
    const uint32_t bit = 1ul << code;
    const bool was_active = (fr->active_mask & bit) != 0;

    if (active == was_active) {
        return false;
    }
    if (active) {
        fr->active_mask |= bit;
        enqueue(fr, code);
    } else {
        fr->active_mask &= ~bit;
        enqueue(fr, (uint8_t)(code | FAULT_CLEARED_FLAG));
    }
    if (fr->on_queued) {
        fr->on_queued(fr->user);
    }
    return true;
}

bool fault_is_active(const fault_reporter_t *fr, uint8_t code)
{
    return code > 0 && code <= FAULT_CODE_MAX && (fr->active_mask & (1ul << code)) != 0;
}

bool fault_pop(fault_reporter_t *fr, uint8_t *msg)
{
    if (fr->count == 0) {
        return false;
    }
    *msg = fr->queue[fr->head];
    fr->head = (uint8_t)((fr->head + 1u) % FAULT_QUEUE_LEN);
    fr->count--;
    return true;
}

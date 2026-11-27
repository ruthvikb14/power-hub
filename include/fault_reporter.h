/*
 * SPDX-License-Identifier: MIT
 *
 * Edge-triggered fault reporting.
 *
 * Modules call fault_report(code, active) every time they evaluate a
 * condition (e.g. on every 1 s poll). Only edges are queued:
 *    inactive -> active   : queues `code`
 *    active   -> inactive : queues `code | FAULT_CLEARED_FLAG`
 * so a consumer (BLE, log, UART) sees one message per change instead of one
 * per poll. The queue drops the OLDEST message when full and counts drops.
 */
#ifndef FAULT_REPORTER_H
#define FAULT_REPORTER_H

#include "ph_common.h"

#define FAULT_CLEARED_FLAG 0x80u
#define FAULT_CODE_MAX     31u
#define FAULT_QUEUE_LEN    16u

typedef struct {
    uint32_t active_mask;
    uint8_t queue[FAULT_QUEUE_LEN];
    uint8_t head;  /**< index of the oldest message */
    uint8_t count;
    uint32_t dropped;
    void (*on_queued)(void *user); /**< optional: wake the consumer */
    void *user;
} fault_reporter_t;

void fault_reporter_init(fault_reporter_t *fr, void (*on_queued)(void *user), void *user);

/** @return true if this call produced a queued edge, false otherwise (or bad code). */
bool fault_report(fault_reporter_t *fr, uint8_t code, bool active);

bool fault_is_active(const fault_reporter_t *fr, uint8_t code);

/** Pop the oldest message. @return false if the queue is empty. */
bool fault_pop(fault_reporter_t *fr, uint8_t *msg);

#endif /* FAULT_REPORTER_H */

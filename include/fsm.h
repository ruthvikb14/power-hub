/*
 * SPDX-License-Identifier: MIT
 *
 * Table-driven finite state machine engine.
 *
 * A state machine is described as a const array of
 * {from, guard, action, to} rows. On each step the engine scans the table in
 * order and fires the FIRST row whose `from` matches the current state and
 * whose guard returns true. Row order is therefore the priority order, which
 * keeps the behaviour reviewable in a single place instead of being spread
 * over nested switch/if blocks.
 */
#ifndef FSM_H
#define FSM_H

#include "ph_common.h"

typedef bool (*fsm_guard_fn)(void *ctx);
typedef void (*fsm_action_fn)(void *ctx);

typedef struct {
    int from;
    fsm_guard_fn guard;   /**< required */
    fsm_action_fn action; /**< optional, runs before the state changes */
    int to;
} fsm_transition_t;

typedef struct {
    const fsm_transition_t *table;
    size_t count;
    int state;
} fsm_t;

void fsm_init(fsm_t *fsm, const fsm_transition_t *table, size_t count, int initial_state);

/**
 * Evaluate the table once. At most one transition is taken per call, so a
 * periodic caller gets exactly one state change per tick (no cascades).
 * @return true if a transition fired.
 */
bool fsm_step(fsm_t *fsm, void *ctx);

static inline int fsm_state(const fsm_t *fsm)
{
    return fsm->state;
}

#endif /* FSM_H */

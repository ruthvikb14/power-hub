/* SPDX-License-Identifier: MIT */
#include "fsm.h"

void fsm_init(fsm_t *fsm, const fsm_transition_t *table, size_t count, int initial_state)
{
    fsm->table = table;
    fsm->count = count;
    fsm->state = initial_state;
}

bool fsm_step(fsm_t *fsm, void *ctx)
{
    for (size_t i = 0; i < fsm->count; i++) {
        const fsm_transition_t *t = &fsm->table[i];

        if (t->from != fsm->state || !t->guard(ctx)) {
            continue;
        }
        if (t->action) {
            t->action(ctx);
        }
        fsm->state = t->to;
        return true;
    }
    return false;
}

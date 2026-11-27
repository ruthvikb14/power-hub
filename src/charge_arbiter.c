/* SPDX-License-Identifier: MIT */
#include "charge_arbiter.h"

static void emit(charge_arbiter_t *a, arb_event_t ev)
{
    if (a->ops.event) {
        a->ops.event(a->ops.user, ev);
    }
}

static void keep_error(int *acc, int rc)
{
    if (rc < 0) {
        *acc = rc;
    }
}

static bool backoff_blocks(const arb_backoff_t *b, uint32_t now_ms)
{
    return b->active && !ph_time_reached(now_ms, b->until_ms);
}

static void backoff_start(arb_backoff_t *b, uint32_t now_ms, uint32_t duration_ms)
{
    b->active = true;
    b->until_ms = now_ms + duration_ms;
}

/* A source that went away forgets its back-off: the next attach retries at once. */
static void backoff_clear_on_loss(charge_arbiter_t *a, arb_backoff_t *b, src_status_t s, arb_event_t cleared_ev)
{
    if (s == SRC_NOT_READY && b->active) {
        b->active = false;
        emit(a, cleared_ev);
    }
}

static int start(charge_arbiter_t *a, arb_state_t src)
{
    int rc = a->ops.select(a->ops.user, src);
    a->state = src;
    emit(a, src == ARB_WIRED ? ARB_EV_WIRED_STARTED : ARB_EV_GEN_STARTED);
    return rc;
}

static int stop(charge_arbiter_t *a)
{
    arb_event_t ev = (a->state == ARB_WIRED) ? ARB_EV_WIRED_STOPPED : ARB_EV_GEN_STOPPED;
    int rc = a->ops.select(a->ops.user, ARB_IDLE);
    a->state = ARB_IDLE;
    emit(a, ev);
    return rc;
}

static void taper_lock(charge_arbiter_t *a, uint8_t soc)
{
    if (!a->gen_taper_locked) {
        a->gen_taper_locked = true;
        emit(a, ARB_EV_GEN_TAPER_LOCK);
    }
    a->gen_lock_ref_soc = soc;
}

static void update_taper_lock(charge_arbiter_t *a, const arb_inputs_t *in)
{
    /* battery reached CV from another source: the generator must not start either */
    if (in->phase >= CHG_PHASE_TAPER && a->state != ARB_GENERATOR) {
        if (!a->gen_taper_locked) {
            taper_lock(a, in->soc_pct);
        }
    }
    if (!a->gen_taper_locked) {
        return;
    }
    /* reference is the highest SoC seen since the lock (charge may still complete) */
    if (in->soc_pct > a->gen_lock_ref_soc) {
        a->gen_lock_ref_soc = in->soc_pct;
    }
    /*
     * Unlock only below an absolute ceiling AND after a real drop. The relative
     * condition matters when taper started below the ceiling: without it the
     * generator would be restarted immediately and stopped again next tick.
     */
    if (in->soc_pct < a->cfg.gen_restart_below_pct &&
        (unsigned)in->soc_pct + a->cfg.gen_restart_drop_pct <= a->gen_lock_ref_soc) {
        a->gen_taper_locked = false;
        emit(a, ARB_EV_GEN_TAPER_UNLOCK);
    }
}

void arb_init(charge_arbiter_t *a, const arb_cfg_t *cfg, const arb_ops_t *ops)
{
    *a = (charge_arbiter_t){ 0 };
    a->cfg = *cfg;
    a->ops = *ops;
    a->state = ARB_IDLE;
}

int arb_tick(charge_arbiter_t *a, const arb_inputs_t *in)
{
    if (in->wired == SRC_BUS_ERROR || in->generator == SRC_BUS_ERROR ||
        in->phase == CHG_PHASE_UNKNOWN) {
        return -EIO;
    }

    const arb_state_t prev = a->state;
    int err = 0;

    backoff_clear_on_loss(a, &a->wired_backoff, in->wired, ARB_EV_WIRED_FAULT_CLEARED);
    backoff_clear_on_loss(a, &a->gen_backoff, in->generator, ARB_EV_GEN_FAULT_CLEARED);
    update_taper_lock(a, in);

    const bool wired_ok = in->wired == SRC_READY && !backoff_blocks(&a->wired_backoff, in->now_ms);
    const bool gen_ok = in->generator == SRC_READY &&
                        !backoff_blocks(&a->gen_backoff, in->now_ms) &&
                        in->phase <= CHG_PHASE_FAST && !a->gen_taper_locked &&
                        !in->generator_disabled;
    /*
     * A stall is the charger sitting idle for stall_detect_s CONSECUTIVE
     * seconds, not "idle now after a long time in this state": a source that
     * charged for an hour and then pauses for one tick is not faulty.
     */
    const bool idle_now = in->phase == CHG_PHASE_IDLE && !in->weak_source;
    const bool stalled = idle_now && a->idle_s >= a->cfg.stall_detect_s;

    switch (a->state) {
    case ARB_IDLE:
        if (wired_ok) {
            keep_error(&err, start(a, ARB_WIRED));
        } else if (gen_ok) {
            keep_error(&err, start(a, ARB_GENERATOR));
        }
        break;

    case ARB_GENERATOR:
        if (in->generator != SRC_READY || in->generator_disabled) {
            keep_error(&err, stop(a));
            if (wired_ok) {
                keep_error(&err, start(a, ARB_WIRED));
            }
        } else if (in->phase >= CHG_PHASE_TAPER) {
            keep_error(&err, stop(a));
            taper_lock(a, in->soc_pct);
        } else if (stalled) {
            backoff_start(&a->gen_backoff, in->now_ms, a->cfg.backoff_ms);
            emit(a, ARB_EV_GEN_FAULT);
            keep_error(&err, stop(a));
            if (wired_ok) {
                keep_error(&err, start(a, ARB_WIRED));
            }
        } else if (wired_ok && a->cfg.wired_preempts_generator) {
            keep_error(&err, stop(a));
            keep_error(&err, start(a, ARB_WIRED));
        }
        break;

    case ARB_WIRED:
        if (in->wired != SRC_READY) {
            keep_error(&err, stop(a));
            if (gen_ok) {
                keep_error(&err, start(a, ARB_GENERATOR));
            }
        } else if (stalled) {
            backoff_start(&a->wired_backoff, in->now_ms, a->cfg.backoff_ms);
            emit(a, ARB_EV_WIRED_FAULT);
            keep_error(&err, stop(a));
            if (gen_ok) {
                keep_error(&err, start(a, ARB_GENERATOR));
            }
        }
        break;
    }

    a->idle_s = (a->state != prev || !idle_now) ? 0u : ph_sat_inc_u16(a->idle_s);
    return err < 0 ? -EIO : 0;
}

/*
 * SPDX-License-Identifier: MIT
 *
 * Charge source arbiter for a battery with two inputs that share one charger:
 *   - WIRED     : a regulated supply (e.g. USB-C PD), preferred
 *   - GENERATOR : an unregulated, motion-dependent supply (small wind or
 *                 water turbine, hand crank...). It can deliver constant current but
 *                 cannot reliably hold the constant voltage of the CV/taper phase.
 *
 * Features
 *   - priority selection (wired first) with fallback to the other source
 *   - stall detection: a source that is "ready" but does not make the charger
 *     charge for N seconds is flagged as faulty and backed off for a while
 *   - back-off is cleared immediately when the source disappears
 *     (re-plug / new motion == immediate retry)
 *   - generator taper lock-out with a two-condition restart rule
 *     (absolute SoC ceiling AND relative SoC drop) to avoid stop/start cycling
 *   - bus errors never change state: a failed read is not a lost source
 */
#ifndef CHARGE_ARBITER_H
#define CHARGE_ARBITER_H

#include "ph_common.h"

typedef enum { SRC_NOT_READY = 0, SRC_READY, SRC_BUS_ERROR } src_status_t;

/** Charger phase, ordered so that comparisons are meaningful. */
typedef enum {
    CHG_PHASE_UNKNOWN = -1,
    CHG_PHASE_IDLE = 0,   /**< not charging */
    CHG_PHASE_TRICKLE,
    CHG_PHASE_PRECHARGE,
    CHG_PHASE_FAST,       /**< constant current */
    CHG_PHASE_TAPER,      /**< constant voltage */
    CHG_PHASE_TOPOFF,
    CHG_PHASE_DONE,
} chg_phase_t;

typedef enum { ARB_IDLE = 0, ARB_WIRED, ARB_GENERATOR } arb_state_t;

typedef enum {
    ARB_EV_WIRED_STARTED,
    ARB_EV_WIRED_STOPPED,
    ARB_EV_GEN_STARTED,
    ARB_EV_GEN_STOPPED,
    ARB_EV_WIRED_FAULT,
    ARB_EV_WIRED_FAULT_CLEARED,
    ARB_EV_GEN_FAULT,
    ARB_EV_GEN_FAULT_CLEARED,
    ARB_EV_GEN_TAPER_LOCK,
    ARB_EV_GEN_TAPER_UNLOCK,
} arb_event_t;

typedef struct {
    src_status_t wired;
    src_status_t generator;
    chg_phase_t phase;
    uint8_t soc_pct;
    bool generator_disabled; /**< user setting */
    bool weak_source;        /**< charger reports input current/voltage limiting */
    uint32_t now_ms;
} arb_inputs_t;

typedef struct {
    /** Route the charger to `src` (ARB_IDLE == all inputs off). Return <0 on bus error. */
    int (*select)(void *user, arb_state_t src);
    void (*event)(void *user, arb_event_t ev); /**< optional */
    void *user;
} arb_ops_t;

typedef struct {
    uint16_t stall_detect_s;      /**< ready but not charging for this long == fault */
    uint32_t backoff_ms;          /**< retry delay for a faulty source */
    uint8_t gen_restart_below_pct;
    uint8_t gen_restart_drop_pct;
    bool wired_preempts_generator;
} arb_cfg_t;

typedef struct {
    bool active;
    uint32_t until_ms;
} arb_backoff_t;

typedef struct {
    arb_cfg_t cfg;
    arb_ops_t ops;
    arb_state_t state;
    uint16_t idle_s;              /**< consecutive seconds the charger sat idle in this state */
    arb_backoff_t wired_backoff;
    arb_backoff_t gen_backoff;
    bool gen_taper_locked;
    uint8_t gen_lock_ref_soc;
} charge_arbiter_t;

void arb_init(charge_arbiter_t *a, const arb_cfg_t *cfg, const arb_ops_t *ops);

/**
 * One 1 Hz tick.
 * @return 0, or -EIO if an input reported a bus error (state unchanged) or a
 *         select() call failed (state still updated, caller should retry).
 */
int arb_tick(charge_arbiter_t *a, const arb_inputs_t *in);

static inline arb_state_t arb_state(const charge_arbiter_t *a)
{
    return a->state;
}

#endif /* CHARGE_ARBITER_H */

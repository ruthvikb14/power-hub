/*
 * SPDX-License-Identifier: MIT
 *
 * Device power policy: decides when the device is active, asleep, parked on a
 * charger, held awake by the user, or protecting a critically low battery.
 *
 * The policy is pure logic. It reads an input snapshot once per tick (1 Hz)
 * and drives hardware only through the `pwr_effects_t` callbacks, which makes
 * it fully testable on a host PC with recording fakes.
 *
 *            +-----------+  idle timeout   +---------+
 *            |  ACTIVE   |---------------->|  SLEEP  |
 *            |           |<----------------|         |
 *            +-----------+  motion detected+---------+
 *              |   ^   |                     |    |
 *    keep-awake|   |   | wired charging      |    | soc <= critical
 *              v   |   v                     v    v
 *     +------------+ +----------+        +-----------+
 *     | KEEP_AWAKE | | CHARGING |<-------| CRITICAL  |
 *     +------------+ +----------+        +-----------+
 */
#ifndef POWER_POLICY_H
#define POWER_POLICY_H

#include "fsm.h"
#include "ph_common.h"

typedef enum {
    PWR_ACTIVE = 0,
    PWR_SLEEP,
    PWR_CHARGING,
    PWR_KEEP_AWAKE,
    PWR_CRITICAL,
    PWR_STATE_COUNT
} pwr_state_t;

typedef enum {
    PWR_EV_SLEEP_ENTER,
    PWR_EV_SLEEP_EXIT,
    PWR_EV_KEEP_AWAKE_ON,
    PWR_EV_KEEP_AWAKE_OFF,
    PWR_EV_CRITICAL_ON,
    PWR_EV_CRITICAL_OFF,
    PWR_EV_CHARGING_ON,
    PWR_EV_CHARGING_OFF,
} pwr_event_t;

/** Snapshot of everything the policy needs, refreshed by the caller each tick. */
typedef struct {
    uint8_t soc_pct;         /**< battery state of charge, 0..100 */
    bool wired_present;      /**< a cable is attached (charger or consumer) */
    bool wired_charging;     /**< the battery is being charged from the cable */
    uint16_t rpm;            /**< generator rotation rate, used as motion signal */
    bool keep_awake_req;     /**< one-shot user request: stay awake */
    bool sleep_allowed_req;  /**< one-shot user request: allow sleep again */
} pwr_inputs_t;

/** Hardware side effects. Any callback may be NULL. */
typedef struct {
    void (*radio_low_power)(void *user, bool low);
    void (*aux_loads)(void *user, bool on);
    void (*peripherals_sleep)(void *user, bool sleep);
    void (*notify)(void *user, pwr_event_t ev);
    void *user;
} pwr_effects_t;

typedef struct {
    uint8_t critical_enter_pct;   /**< enter CRITICAL at or below */
    uint8_t critical_exit_pct;    /**< leave CRITICAL at or above (hysteresis) */
    uint8_t keep_awake_min_pct;   /**< keep-awake refused / dropped at or below */
    uint16_t idle_timeout_s;      /**< seconds without motion before sleeping */
    uint16_t motion_rpm;          /**< rpm considered as "in motion" */
} pwr_policy_cfg_t;

typedef struct {
    fsm_t fsm;
    pwr_policy_cfg_t cfg;
    pwr_effects_t fx;
    pwr_inputs_t in;
    uint16_t idle_s;
    bool peripherals_asleep;
} pwr_policy_t;

void pwr_policy_init(pwr_policy_t *p, const pwr_policy_cfg_t *cfg, const pwr_effects_t *fx);

/** Run one 1 Hz tick. Returns the state after the tick. */
pwr_state_t pwr_policy_tick(pwr_policy_t *p, const pwr_inputs_t *in);

static inline pwr_state_t pwr_policy_state(const pwr_policy_t *p)
{
    return (pwr_state_t)fsm_state(&p->fsm);
}

const char *pwr_state_name(pwr_state_t s);

#endif /* POWER_POLICY_H */

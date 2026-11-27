/* SPDX-License-Identifier: MIT */
#include "power_policy.h"

/* ------------------------------------------------------------------------- */
/* Effect helpers (NULL-safe)                                                */
/* ------------------------------------------------------------------------- */

static void fx_radio_low(pwr_policy_t *p, bool low)
{
    if (p->fx.radio_low_power) {
        p->fx.radio_low_power(p->fx.user, low);
    }
}

static void fx_loads(pwr_policy_t *p, bool on)
{
    if (p->fx.aux_loads) {
        p->fx.aux_loads(p->fx.user, on);
    }
}

static void fx_notify(pwr_policy_t *p, pwr_event_t ev)
{
    if (p->fx.notify) {
        p->fx.notify(p->fx.user, ev);
    }
}

static void put_peripherals_to_sleep(pwr_policy_t *p)
{
    if (!p->peripherals_asleep && p->fx.peripherals_sleep) {
        p->fx.peripherals_sleep(p->fx.user, true);
    }
    p->peripherals_asleep = true;
}

static void wake_peripherals(pwr_policy_t *p)
{
    if (p->peripherals_asleep && p->fx.peripherals_sleep) {
        p->fx.peripherals_sleep(p->fx.user, false);
    }
    p->peripherals_asleep = false;
}

/* ------------------------------------------------------------------------- */
/* Guards                                                                    */
/* ------------------------------------------------------------------------- */

static bool g_critical(void *ctx)
{
    const pwr_policy_t *p = ctx;
    return p->in.soc_pct <= p->cfg.critical_enter_pct && !p->in.wired_charging;
}

static bool g_keep_awake(void *ctx)
{
    const pwr_policy_t *p = ctx;
    return p->in.keep_awake_req && p->in.soc_pct > p->cfg.keep_awake_min_pct;
}

static bool g_idle_timeout(void *ctx)
{
    const pwr_policy_t *p = ctx;
    return p->idle_s >= p->cfg.idle_timeout_s && !p->in.wired_present;
}

static bool g_wired_charging(void *ctx)
{
    const pwr_policy_t *p = ctx;
    return p->in.wired_charging;
}

static bool g_not_wired_charging(void *ctx)
{
    return !g_wired_charging(ctx);
}

static bool g_motion(void *ctx)
{
    const pwr_policy_t *p = ctx;
    return p->in.rpm >= p->cfg.motion_rpm;
}

static bool g_keep_awake_end(void *ctx)
{
    const pwr_policy_t *p = ctx;
    return p->in.sleep_allowed_req || p->in.soc_pct <= p->cfg.keep_awake_min_pct;
}

static bool g_critical_recovered(void *ctx)
{
    const pwr_policy_t *p = ctx;
    return p->in.soc_pct >= p->cfg.critical_exit_pct;
}

/* ------------------------------------------------------------------------- */
/* Actions                                                                   */
/* ------------------------------------------------------------------------- */

static void a_active_to_critical(void *ctx)
{
    pwr_policy_t *p = ctx;
    fx_radio_low(p, true);
    fx_loads(p, false);
    fx_notify(p, PWR_EV_CRITICAL_ON);
}

static void a_to_keep_awake(void *ctx)
{
    pwr_policy_t *p = ctx;
    if (p->peripherals_asleep) {
        wake_peripherals(p);
        fx_radio_low(p, false);
        fx_notify(p, PWR_EV_SLEEP_EXIT);
    }
    fx_loads(p, true);
    fx_notify(p, PWR_EV_KEEP_AWAKE_ON);
}

static void a_active_to_sleep(void *ctx)
{
    pwr_policy_t *p = ctx;
    fx_radio_low(p, true);
    fx_loads(p, false);
    put_peripherals_to_sleep(p);
    fx_notify(p, PWR_EV_SLEEP_ENTER);
}

static void a_active_to_charging(void *ctx)
{
    pwr_policy_t *p = ctx;
    fx_notify(p, PWR_EV_CHARGING_ON);
}

static void a_sleep_to_charging(void *ctx)
{
    pwr_policy_t *p = ctx;
    wake_peripherals(p);
    fx_radio_low(p, false);
    fx_notify(p, PWR_EV_SLEEP_EXIT);
    fx_notify(p, PWR_EV_CHARGING_ON);
}

static void a_sleep_to_critical(void *ctx)
{
    pwr_policy_t *p = ctx;
    /* radio is already slow and loads off; peripherals stay asleep */
    fx_notify(p, PWR_EV_CRITICAL_ON);
}

static void a_sleep_to_active(void *ctx)
{
    pwr_policy_t *p = ctx;
    wake_peripherals(p);
    fx_radio_low(p, false);
    fx_loads(p, true);
    fx_notify(p, PWR_EV_SLEEP_EXIT);
}

static void a_charging_to_active(void *ctx)
{
    pwr_policy_t *p = ctx;
    /* CHARGING may have been entered from SLEEP or CRITICAL with loads off */
    fx_loads(p, true);
    fx_notify(p, PWR_EV_CHARGING_OFF);
}

static void a_keep_awake_to_active(void *ctx)
{
    pwr_policy_t *p = ctx;
    fx_notify(p, PWR_EV_KEEP_AWAKE_OFF);
}

static void a_critical_to_charging(void *ctx)
{
    pwr_policy_t *p = ctx;
    wake_peripherals(p);
    fx_radio_low(p, false);
    fx_notify(p, PWR_EV_CRITICAL_OFF);
    fx_notify(p, PWR_EV_CHARGING_ON);
}

static void a_critical_to_active(void *ctx)
{
    pwr_policy_t *p = ctx;
    wake_peripherals(p);
    fx_radio_low(p, false);
    fx_loads(p, true);
    fx_notify(p, PWR_EV_CRITICAL_OFF);
}

/* ------------------------------------------------------------------------- */
/* Transition table: row order == priority                                   */
/* ------------------------------------------------------------------------- */

static const fsm_transition_t k_transitions[] = {
    /* ACTIVE: safety first, then explicit user intent, then charging, then timeout */
    { PWR_ACTIVE,     g_critical,           a_active_to_critical,   PWR_CRITICAL   },
    { PWR_ACTIVE,     g_keep_awake,         a_to_keep_awake,        PWR_KEEP_AWAKE },
    { PWR_ACTIVE,     g_wired_charging,     a_active_to_charging,   PWR_CHARGING   },
    { PWR_ACTIVE,     g_idle_timeout,       a_active_to_sleep,      PWR_SLEEP      },

    { PWR_SLEEP,      g_wired_charging,     a_sleep_to_charging,    PWR_CHARGING   },
    { PWR_SLEEP,      g_critical,           a_sleep_to_critical,    PWR_CRITICAL   },
    { PWR_SLEEP,      g_keep_awake,         a_to_keep_awake,        PWR_KEEP_AWAKE },
    { PWR_SLEEP,      g_motion,             a_sleep_to_active,      PWR_ACTIVE     },

    { PWR_CHARGING,   g_not_wired_charging, a_charging_to_active,   PWR_ACTIVE     },

    { PWR_KEEP_AWAKE, g_keep_awake_end,     a_keep_awake_to_active, PWR_ACTIVE     },

    { PWR_CRITICAL,   g_wired_charging,     a_critical_to_charging, PWR_CHARGING   },
    { PWR_CRITICAL,   g_critical_recovered, a_critical_to_active,   PWR_ACTIVE     },
};

/* ------------------------------------------------------------------------- */

void pwr_policy_init(pwr_policy_t *p, const pwr_policy_cfg_t *cfg, const pwr_effects_t *fx)
{
    p->cfg = *cfg;
    if (fx) {
        p->fx = *fx;
    } else {
        p->fx = (pwr_effects_t){ 0 };
    }
    p->in = (pwr_inputs_t){ 0 };
    p->idle_s = 0;
    p->peripherals_asleep = false;
    fsm_init(&p->fsm, k_transitions, PH_ARRAY_SIZE(k_transitions), PWR_ACTIVE);
}

pwr_state_t pwr_policy_tick(pwr_policy_t *p, const pwr_inputs_t *in)
{
    p->in = *in;

    /* state activity: only ACTIVE accumulates idle time */
    if (pwr_policy_state(p) == PWR_ACTIVE) {
        p->idle_s = (in->rpm >= p->cfg.motion_rpm) ? 0u : ph_sat_inc_u16(p->idle_s);
    }

    if (fsm_step(&p->fsm, p)) {
        p->idle_s = 0;
    }
    return pwr_policy_state(p);
}

const char *pwr_state_name(pwr_state_t s)
{
    static const char *const names[PWR_STATE_COUNT] = {
        [PWR_ACTIVE] = "ACTIVE",         [PWR_SLEEP] = "SLEEP",
        [PWR_CHARGING] = "CHARGING",     [PWR_KEEP_AWAKE] = "KEEP_AWAKE",
        [PWR_CRITICAL] = "CRITICAL",
    };
    return ((unsigned)s < PWR_STATE_COUNT) ? names[s] : "?";
}

/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "power_policy.h"
#include "test.h"

typedef struct {
    int radio_low;     /* -1 never called, else last value */
    int loads_on;
    int periph_sleep;
    pwr_event_t events[16];
    int n_events;
} fx_rec_t;

static void rec_radio(void *u, bool low) { ((fx_rec_t *)u)->radio_low = low; }
static void rec_loads(void *u, bool on) { ((fx_rec_t *)u)->loads_on = on; }
static void rec_periph(void *u, bool s) { ((fx_rec_t *)u)->periph_sleep = s; }
static void rec_notify(void *u, pwr_event_t ev)
{
    fx_rec_t *r = u;
    if (r->n_events < 16) {
        r->events[r->n_events++] = ev;
    }
}

static const pwr_policy_cfg_t k_cfg = {
    .critical_enter_pct = 5,
    .critical_exit_pct = 8,
    .keep_awake_min_pct = 25,
    .idle_timeout_s = 10,
    .motion_rpm = 30,
};

static void setup(pwr_policy_t *p, fx_rec_t *r)
{
    memset(r, 0, sizeof(*r));
    r->radio_low = r->loads_on = r->periph_sleep = -1;
    const pwr_effects_t fx = { rec_radio, rec_loads, rec_periph, rec_notify, r };
    pwr_policy_init(p, &k_cfg, &fx);
}

static pwr_inputs_t idle_inputs(uint8_t soc)
{
    return (pwr_inputs_t){ .soc_pct = soc };
}

static void run_ticks(pwr_policy_t *p, const pwr_inputs_t *in, int n)
{
    for (int i = 0; i < n; i++) {
        pwr_policy_tick(p, in);
    }
}

static void test_idle_timeout_enters_sleep(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t in = idle_inputs(60);

    run_ticks(&p, &in, 9);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_SLEEP);
    CHECK_EQ(r.radio_low, 1);
    CHECK_EQ(r.loads_on, 0);
    CHECK_EQ(r.periph_sleep, 1);
    CHECK_EQ(r.events[r.n_events - 1], PWR_EV_SLEEP_ENTER);
}

static void test_motion_resets_idle_and_wakes(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t idle = idle_inputs(60);
    pwr_inputs_t moving = idle;
    moving.rpm = 120;

    run_ticks(&p, &idle, 8);
    pwr_policy_tick(&p, &moving); /* resets the idle timer */
    run_ticks(&p, &idle, 9);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
    pwr_policy_tick(&p, &idle);
    CHECK_EQ(pwr_policy_state(&p), PWR_SLEEP);

    pwr_policy_tick(&p, &moving);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
    CHECK_EQ(r.periph_sleep, 0);
    CHECK_EQ(r.radio_low, 0);
    CHECK_EQ(r.loads_on, 1);
}

static void test_no_sleep_with_cable_attached(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t in = idle_inputs(60);
    in.wired_present = true; /* e.g. powering an accessory, not charging */

    run_ticks(&p, &in, 50);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
}

static void test_critical_has_priority_and_hysteresis(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t in = idle_inputs(5);
    in.keep_awake_req = true; /* lower priority than critical */

    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_CRITICAL);
    CHECK_EQ(r.loads_on, 0);

    in = idle_inputs(7); /* inside the hysteresis band */
    run_ticks(&p, &in, 3);
    CHECK_EQ(pwr_policy_state(&p), PWR_CRITICAL);

    in.soc_pct = 8;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
    CHECK_EQ(r.loads_on, 1);
}

static void test_charging_round_trip_from_sleep(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t in = idle_inputs(40);
    run_ticks(&p, &in, 10);
    CHECK_EQ(pwr_policy_state(&p), PWR_SLEEP);

    in.wired_present = in.wired_charging = true;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_CHARGING);
    CHECK_EQ(r.periph_sleep, 0);

    in.wired_present = in.wired_charging = false;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
    CHECK_EQ(r.events[r.n_events - 1], PWR_EV_CHARGING_OFF);
    CHECK_EQ(r.loads_on, 1); /* sleep turned them off; ACTIVE must restore them */
}

static void test_charging_round_trip_from_critical(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t in = idle_inputs(4);
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_CRITICAL);
    CHECK_EQ(r.loads_on, 0);

    in.wired_present = in.wired_charging = true;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_CHARGING);

    in.soc_pct = 30;
    in.wired_present = in.wired_charging = false;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
    CHECK_EQ(r.loads_on, 1);
}

static void test_keep_awake_needs_charge_and_drops_out(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t in = idle_inputs(25);
    in.keep_awake_req = true;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE); /* refused at the limit */

    in.soc_pct = 50;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_KEEP_AWAKE);

    in.keep_awake_req = false;
    run_ticks(&p, &in, 100); /* no idle timeout while kept awake */
    CHECK_EQ(pwr_policy_state(&p), PWR_KEEP_AWAKE);

    in.soc_pct = 25; /* battery protection ends keep-awake */
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_ACTIVE);
}

static void test_one_transition_per_tick(void)
{
    pwr_policy_t p;
    fx_rec_t r;
    setup(&p, &r);
    pwr_inputs_t in = idle_inputs(40);
    run_ticks(&p, &in, 10);
    CHECK_EQ(pwr_policy_state(&p), PWR_SLEEP);

    /* critical AND charging at once while asleep: charging row wins, single step */
    in.soc_pct = 3;
    in.wired_present = in.wired_charging = true;
    pwr_policy_tick(&p, &in);
    CHECK_EQ(pwr_policy_state(&p), PWR_CHARGING);
}

void suite_power_policy(void)
{
    printf("power_policy\n");
    RUN_TEST(test_idle_timeout_enters_sleep);
    RUN_TEST(test_motion_resets_idle_and_wakes);
    RUN_TEST(test_no_sleep_with_cable_attached);
    RUN_TEST(test_critical_has_priority_and_hysteresis);
    RUN_TEST(test_charging_round_trip_from_sleep);
    RUN_TEST(test_charging_round_trip_from_critical);
    RUN_TEST(test_keep_awake_needs_charge_and_drops_out);
    RUN_TEST(test_one_transition_per_tick);
}

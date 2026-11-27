/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "charge_arbiter.h"
#include "test.h"

typedef struct {
    arb_state_t selected;
    int select_calls;
    int fail_select;
    arb_event_t events[32];
    int n_events;
} arb_rec_t;

static int rec_select(void *u, arb_state_t src)
{
    arb_rec_t *r = u;
    r->selected = src;
    r->select_calls++;
    return r->fail_select ? -EIO : 0;
}

static void rec_event(void *u, arb_event_t ev)
{
    arb_rec_t *r = u;
    if (r->n_events < 32) {
        r->events[r->n_events++] = ev;
    }
}

static bool saw(const arb_rec_t *r, arb_event_t ev)
{
    for (int i = 0; i < r->n_events; i++) {
        if (r->events[i] == ev) {
            return true;
        }
    }
    return false;
}

static const arb_cfg_t k_cfg = {
    .stall_detect_s = 5,
    .backoff_ms = 30000,
    .gen_restart_below_pct = 85,
    .gen_restart_drop_pct = 5,
    .wired_preempts_generator = false,
};

static void setup(charge_arbiter_t *a, arb_rec_t *r)
{
    memset(r, 0, sizeof(*r));
    const arb_ops_t ops = { rec_select, rec_event, r };
    arb_init(a, &k_cfg, &ops);
}

static arb_inputs_t base(void)
{
    return (arb_inputs_t){
        .wired = SRC_NOT_READY,
        .generator = SRC_NOT_READY,
        .phase = CHG_PHASE_IDLE,
        .soc_pct = 50,
        .now_ms = 1000,
    };
}

static void tick(charge_arbiter_t *a, arb_inputs_t *in, int n)
{
    for (int i = 0; i < n; i++) {
        arb_tick(a, in);
        in->now_ms += 1000;
    }
}

static void test_wired_has_priority(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.wired = in.generator = SRC_READY;
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_WIRED);
    CHECK_EQ(r.selected, ARB_WIRED);
}

static void test_falls_back_when_wired_removed(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.wired = in.generator = SRC_READY;
    in.phase = CHG_PHASE_FAST;
    tick(&a, &in, 3);
    in.wired = SRC_NOT_READY;
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_GENERATOR);
    CHECK(saw(&r, ARB_EV_WIRED_STOPPED));
    CHECK(saw(&r, ARB_EV_GEN_STARTED));
}

static void test_bus_error_keeps_state(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.generator = SRC_READY;
    in.phase = CHG_PHASE_FAST;
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_GENERATOR);
    const int calls = r.select_calls;

    in.generator = SRC_BUS_ERROR;
    CHECK_EQ(arb_tick(&a, &in), -EIO);
    CHECK_EQ(arb_state(&a), ARB_GENERATOR);
    CHECK_EQ(r.select_calls, calls);
}

static void test_stall_backoff_and_clear_on_unplug(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.wired = SRC_READY; /* present, but the charger never starts */

    /* tick 1 selects the source; ticks 2..7 see 0..5 s of idle -> stall at 5 s */
    tick(&a, &in, 6);
    CHECK_EQ(arb_state(&a), ARB_WIRED);
    tick(&a, &in, 1);
    CHECK(saw(&r, ARB_EV_WIRED_FAULT));
    CHECK_EQ(arb_state(&a), ARB_IDLE);

    tick(&a, &in, 10); /* still backed off */
    CHECK_EQ(arb_state(&a), ARB_IDLE);

    in.wired = SRC_NOT_READY; /* unplug clears the back-off */
    tick(&a, &in, 1);
    CHECK(saw(&r, ARB_EV_WIRED_FAULT_CLEARED));
    in.wired = SRC_READY;
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_WIRED);
}

static void test_backoff_expires(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.wired = SRC_READY;
    tick(&a, &in, 7);
    CHECK_EQ(arb_state(&a), ARB_IDLE);
    tick(&a, &in, 29);
    CHECK_EQ(arb_state(&a), ARB_IDLE); /* 1 s before the back-off ends */
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_WIRED);
}

static void test_weak_source_is_not_a_stall(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.generator = SRC_READY;
    in.weak_source = true; /* slow motion: charger limits input, phase stays idle */
    tick(&a, &in, 20);
    CHECK_EQ(arb_state(&a), ARB_GENERATOR);
    CHECK(!saw(&r, ARB_EV_GEN_FAULT));
}

static void test_brief_idle_after_long_charge_is_not_a_stall(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.wired = SRC_READY;
    in.phase = CHG_PHASE_FAST;
    tick(&a, &in, 100); /* charging normally for a long time */

    in.phase = CHG_PHASE_IDLE; /* e.g. a temperature pause */
    tick(&a, &in, 5);
    CHECK_EQ(arb_state(&a), ARB_WIRED);
    CHECK(!saw(&r, ARB_EV_WIRED_FAULT));

    in.phase = CHG_PHASE_FAST; /* charging resumes: the idle count restarts */
    tick(&a, &in, 1);
    in.phase = CHG_PHASE_IDLE;
    tick(&a, &in, 5);
    CHECK(!saw(&r, ARB_EV_WIRED_FAULT));

    tick(&a, &in, 1); /* 5 consecutive idle seconds: now it is a stall */
    CHECK(saw(&r, ARB_EV_WIRED_FAULT));
    CHECK_EQ(arb_state(&a), ARB_IDLE);
}

static void test_generator_taper_lock_and_restart_rule(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.generator = SRC_READY;
    in.phase = CHG_PHASE_FAST;
    in.soc_pct = 70;
    tick(&a, &in, 2);
    CHECK_EQ(arb_state(&a), ARB_GENERATOR);

    in.phase = CHG_PHASE_TAPER; /* generator cannot hold CV */
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_IDLE);
    CHECK(saw(&r, ARB_EV_GEN_TAPER_LOCK));

    in.phase = CHG_PHASE_IDLE;
    in.soc_pct = 67; /* below the ceiling but not dropped enough */
    tick(&a, &in, 3);
    CHECK_EQ(arb_state(&a), ARB_IDLE);

    in.soc_pct = 65; /* 70 - 5 */
    tick(&a, &in, 1);
    CHECK(saw(&r, ARB_EV_GEN_TAPER_UNLOCK));
    CHECK_EQ(arb_state(&a), ARB_GENERATOR);
}

static void test_taper_from_wired_blocks_generator(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.wired = SRC_READY;
    in.generator = SRC_READY;
    in.phase = CHG_PHASE_TAPER;
    in.soc_pct = 95;
    tick(&a, &in, 2);
    CHECK_EQ(arb_state(&a), ARB_WIRED);

    in.wired = SRC_NOT_READY; /* unplugged near full: do not hand over to the generator */
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_IDLE);
}

static void test_user_disable_stops_generator(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    arb_inputs_t in = base();
    in.generator = SRC_READY;
    in.phase = CHG_PHASE_FAST;
    tick(&a, &in, 1);
    in.generator_disabled = true;
    tick(&a, &in, 1);
    CHECK_EQ(arb_state(&a), ARB_IDLE);
    CHECK_EQ(r.selected, ARB_IDLE);
}

static void test_select_failure_reported(void)
{
    charge_arbiter_t a;
    arb_rec_t r;
    setup(&a, &r);
    r.fail_select = 1;
    arb_inputs_t in = base();
    in.wired = SRC_READY;
    CHECK_EQ(arb_tick(&a, &in), -EIO);
}

void suite_charge_arbiter(void)
{
    printf("charge_arbiter\n");
    RUN_TEST(test_wired_has_priority);
    RUN_TEST(test_falls_back_when_wired_removed);
    RUN_TEST(test_bus_error_keeps_state);
    RUN_TEST(test_stall_backoff_and_clear_on_unplug);
    RUN_TEST(test_backoff_expires);
    RUN_TEST(test_weak_source_is_not_a_stall);
    RUN_TEST(test_brief_idle_after_long_charge_is_not_a_stall);
    RUN_TEST(test_generator_taper_lock_and_restart_rule);
    RUN_TEST(test_taper_from_wired_blocks_generator);
    RUN_TEST(test_user_disable_stops_generator);
    RUN_TEST(test_select_failure_reported);
}

/* SPDX-License-Identifier: MIT */
#include "brownout.h"
#include "fault_reporter.h"
#include "level_alerts.h"
#include "test.h"

/* ---------------------------------------------------------------- brownout */

static const bo_rpoint_t k_r_table[] = {
    { -10, 350 }, /* below -10 C */
    { 10, 180 },  /* -10 .. 10 C */
};

static const brownout_cfg_t k_bo_cfg = {
    .enter_ocv_mv = 3300,
    .exit_ocv_mv = 3450,
    .rebound_ocv_mv = 3500,
    .max_soc_pct = 2,
    .confirm_samples = 3,
    .r_table = k_r_table,
    .r_count = 2,
    .r_default_mohm = 100,
};

static void test_ocv_compensation_by_temperature(void)
{
    CHECK_EQ(brownout_resistance_mohm(&k_bo_cfg, -20), 350);
    CHECK_EQ(brownout_resistance_mohm(&k_bo_cfg, 0), 180);
    CHECK_EQ(brownout_resistance_mohm(&k_bo_cfg, 25), 100);
    /* discharging 1 A at 25 C: 100 mV sag is added back */
    CHECK_EQ(brownout_estimate_ocv(&k_bo_cfg, 3200, -1000, 25), 3300);
    /* charging 1 A in the cold: terminal is above OCV */
    CHECK_EQ(brownout_estimate_ocv(&k_bo_cfg, 3700, 1000, -20), 3350);
}

static void test_cold_load_spike_does_not_shut_down(void)
{
    brownout_t bo;
    brownout_init(&bo, &k_bo_cfg);
    /* 3.05 V at -2 A in the cold looks empty, but OCV = 3.05 + 0.7 = 3.75 V */
    for (int i = 0; i < 10; i++) {
        CHECK_EQ(brownout_update(&bo, 3050, -2000, -20, 1, false), BO_ACT_NONE);
    }
}

static void test_debounce_then_confirm(void)
{
    brownout_t bo;
    brownout_init(&bo, &k_bo_cfg);
    CHECK_EQ(brownout_update(&bo, 3200, -500, 25, 1, false), BO_ACT_NONE);
    CHECK_EQ(brownout_update(&bo, 3200, -500, 25, 1, false), BO_ACT_NONE);
    CHECK_EQ(brownout_update(&bo, 3400, -500, 25, 1, false), BO_ACT_NONE); /* resets */
    CHECK_EQ(brownout_update(&bo, 3200, -500, 25, 1, false), BO_ACT_NONE);
    CHECK_EQ(brownout_update(&bo, 3200, -500, 25, 1, false), BO_ACT_NONE);
    CHECK_EQ(brownout_update(&bo, 3200, -500, 25, 1, false), BO_ACT_UNLOAD_AND_CONFIRM);
    CHECK_EQ(bo.state, BO_PENDING_CONFIRM);
    CHECK_EQ(brownout_confirm(&bo, 3280, 0, 25), BO_ACT_ENTER_SHUTDOWN);
    CHECK_EQ(bo.state, BO_SHUTDOWN);
}

static void test_soc_and_charger_are_required_witnesses(void)
{
    brownout_t bo;
    brownout_init(&bo, &k_bo_cfg);
    for (int i = 0; i < 10; i++) {
        CHECK_EQ(brownout_update(&bo, 3100, -200, 25, 30, false), BO_ACT_NONE); /* SoC high */
        CHECK_EQ(brownout_update(&bo, 3100, -200, 25, 1, true), BO_ACT_NONE);   /* charging */
    }
}

static void test_rebound_aborts(void)
{
    brownout_t bo;
    brownout_init(&bo, &k_bo_cfg);
    for (int i = 0; i < 3; i++) {
        brownout_update(&bo, 3200, -500, 25, 1, false);
    }
    CHECK_EQ(bo.state, BO_PENDING_CONFIRM);
    CHECK_EQ(brownout_confirm(&bo, 3600, 0, 25), BO_ACT_ABORTED);
    CHECK_EQ(bo.state, BO_RUNNING);
}

static void test_recovery_needs_charger_and_margin(void)
{
    brownout_t bo;
    brownout_init(&bo, &k_bo_cfg);
    for (int i = 0; i < 3; i++) {
        brownout_update(&bo, 3200, -500, 25, 1, false);
    }
    brownout_confirm(&bo, 3250, 0, 25);
    CHECK_EQ(bo.state, BO_SHUTDOWN);

    for (int i = 0; i < 5; i++) {
        CHECK_EQ(brownout_update(&bo, 3600, 0, 25, 1, false), BO_ACT_NONE); /* no charger */
    }
    /* charging at 0.5 A: terminal 3.6 V -> OCV 3.55 V, above exit */
    CHECK_EQ(brownout_update(&bo, 3600, 500, 25, 1, true), BO_ACT_NONE);
    CHECK_EQ(brownout_update(&bo, 3600, 500, 25, 1, true), BO_ACT_NONE);
    CHECK_EQ(brownout_update(&bo, 3600, 500, 25, 1, true), BO_ACT_RECOVER);
    CHECK_EQ(bo.state, BO_RUNNING);
}

/* ------------------------------------------------------------ level alerts */

static const uint8_t k_levels[] = { 20, 15, 10, 5 };

static void test_alerts_fire_once_each(void)
{
    level_alerts_t la;
    CHECK_EQ(level_alerts_init(&la, k_levels, 4, 2), 0);
    CHECK_EQ(level_alerts_update(&la, 30), -1);
    CHECK_EQ(level_alerts_update(&la, 20), 0);
    CHECK_EQ(level_alerts_update(&la, 19), -1);
    CHECK_EQ(level_alerts_update(&la, 15), 1);
    CHECK_EQ(level_alerts_update(&la, 12), -1);
    CHECK_EQ(level_alerts_update(&la, 9), 2);
    CHECK_EQ(level_alerts_update(&la, 4), 3);
    CHECK_EQ(level_alerts_update(&la, 0), -1);
}

static void test_alerts_fast_drop_fires_deepest_only(void)
{
    level_alerts_t la;
    level_alerts_init(&la, k_levels, 4, 2);
    CHECK_EQ(level_alerts_update(&la, 8), 2);
    CHECK_EQ(level_alerts_update(&la, 12), -1); /* 15 and 20 were marked done */
}

static void test_alerts_hysteresis_rearm(void)
{
    level_alerts_t la;
    level_alerts_init(&la, k_levels, 4, 2);
    CHECK_EQ(level_alerts_update(&la, 15), 1);
    CHECK_EQ(level_alerts_update(&la, 16), -1);
    CHECK_EQ(level_alerts_update(&la, 17), -1); /* 15 + 2: not above yet */
    CHECK_EQ(level_alerts_update(&la, 15), -1);
    CHECK_EQ(level_alerts_update(&la, 18), -1); /* re-armed 15 (and deeper) */
    CHECK_EQ(level_alerts_update(&la, 15), 1);
}

static void test_alerts_reject_bad_table_and_disable(void)
{
    static const uint8_t bad[] = { 10, 10 };
    level_alerts_t la;
    CHECK_EQ(level_alerts_init(&la, bad, 2, 0), -EINVAL);
    level_alerts_init(&la, k_levels, 4, 0);
    level_alerts_enable(&la, false);
    CHECK_EQ(level_alerts_update(&la, 1), -1);
}

/* ---------------------------------------------------------- fault reporter */

static int g_wakeups;
static void on_queued(void *u)
{
    (void)u;
    g_wakeups++;
}

static void test_faults_edge_triggered(void)
{
    fault_reporter_t fr;
    uint8_t msg;
    g_wakeups = 0;
    fault_reporter_init(&fr, on_queued, NULL);

    CHECK(fault_report(&fr, 3, true));
    CHECK(!fault_report(&fr, 3, true)); /* repeated poll: no message */
    CHECK(!fault_report(&fr, 4, false));
    CHECK(fault_is_active(&fr, 3));
    CHECK(fault_report(&fr, 3, false));
    CHECK_EQ(g_wakeups, 2);

    CHECK(fault_pop(&fr, &msg));
    CHECK_EQ(msg, 3);
    CHECK(fault_pop(&fr, &msg));
    CHECK_EQ(msg, 3 | FAULT_CLEARED_FLAG);
    CHECK(!fault_pop(&fr, &msg));
    CHECK(!fault_report(&fr, 0, true));
    CHECK(!fault_report(&fr, 32, true));
}

static void test_faults_queue_drops_oldest(void)
{
    fault_reporter_t fr;
    uint8_t msg;
    fault_reporter_init(&fr, NULL, NULL);
    for (int i = 0; i < 10; i++) { /* 20 edges into a 16-slot queue */
        fault_report(&fr, 1, true);
        fault_report(&fr, 1, false);
    }
    CHECK_EQ(fr.dropped, 4);
    int n = 0;
    uint8_t last = 0;
    while (fault_pop(&fr, &msg)) {
        last = msg;
        n++;
    }
    CHECK_EQ(n, FAULT_QUEUE_LEN);
    CHECK_EQ(last, 1 | FAULT_CLEARED_FLAG); /* newest survived */
}

void suite_brownout(void)
{
    printf("brownout\n");
    RUN_TEST(test_ocv_compensation_by_temperature);
    RUN_TEST(test_cold_load_spike_does_not_shut_down);
    RUN_TEST(test_debounce_then_confirm);
    RUN_TEST(test_soc_and_charger_are_required_witnesses);
    RUN_TEST(test_rebound_aborts);
    RUN_TEST(test_recovery_needs_charger_and_margin);
}

void suite_level_alerts(void)
{
    printf("level_alerts\n");
    RUN_TEST(test_alerts_fire_once_each);
    RUN_TEST(test_alerts_fast_drop_fires_deepest_only);
    RUN_TEST(test_alerts_hysteresis_rearm);
    RUN_TEST(test_alerts_reject_bad_table_and_disable);
}

void suite_fault_reporter(void)
{
    printf("fault_reporter\n");
    RUN_TEST(test_faults_edge_triggered);
    RUN_TEST(test_faults_queue_drops_oldest);
}

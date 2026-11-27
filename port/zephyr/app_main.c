/*
 * SPDX-License-Identifier: MIT
 *
 * Zephyr application skeleton: how the portable modules are scheduled.
 *
 *  tick thread  --(k_event: TICK_1S / TICK_5S)-->  power thread
 *                                                  - battery + charger reads
 *                                                  - charge arbiter
 *                                                  - brown-out guard
 *                                                  - power policy
 *  any module   --fault_report()-->  fault queue  --(k_event: FAULTS)--> comms thread
 *
 *  supervisor thread: feeds the hardware watchdog ONLY when every worker
 *  thread checked in since the last feed. A thread that deadlocks (e.g. on a
 *  stuck I2C bus) therefore resets the system, even though the tick thread
 *  itself is still running.
 */
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include "board.h"
#include "brownout.h"
#include "charge_arbiter.h"
#include "fault_reporter.h"
#include "power_policy.h"
#include "pulse_counter.h"
#include "rate_estimator.h"
#include "tick_sched.h"

LOG_MODULE_REGISTER(app, LOG_LEVEL_INF);

#define EV_TICK_1S  BIT(0)
#define EV_TICK_5S  BIT(1)
#define EV_FAULTS   BIT(2)
#define EV_WAKE     BIT(3)

#define BASE_TICK_MS      1000
#define WDT_TIMEOUT_MS    4000
#define GEN_PULSES_PER_REV 28

enum { WORKER_POWER = 0, WORKER_COMMS, WORKER_COUNT };
#define ALL_WORKERS ((1u << WORKER_COUNT) - 1u)

enum { FAULT_CHARGER_BUS = 1, FAULT_WIRED_CHARGE, FAULT_GEN_CHARGE, FAULT_BATTERY_READ };

#define EV_STARTED  BIT(0)

K_EVENT_DEFINE(g_start_ev);
K_EVENT_DEFINE(g_power_ev);
K_EVENT_DEFINE(g_comms_ev);
static atomic_t g_checkins;
static fault_reporter_t g_faults;
K_MUTEX_DEFINE(g_fault_lock); /* thread context only; the callback may post events */

/* Threads park here until main() has run board_init() and set up shared state. */
static void wait_for_start(void)
{
    (void)k_event_wait(&g_start_ev, EV_STARTED, false, K_FOREVER);
}

static void checkin(int worker)
{
    atomic_or(&g_checkins, BIT(worker));
}

static void report_fault(uint8_t code, bool active)
{
    k_mutex_lock(&g_fault_lock, K_FOREVER);
    (void)fault_report(&g_faults, code, active);
    k_mutex_unlock(&g_fault_lock);
}

static void on_fault_queued(void *user)
{
    ARG_UNUSED(user);
    k_event_post(&g_comms_ev, EV_FAULTS);
}

/* ---------------------------------------------------------------- ticks */

static void post_1s(void *arg) { ARG_UNUSED(arg); k_event_post(&g_power_ev, EV_TICK_1S); }
static void post_5s(void *arg) { ARG_UNUSED(arg); k_event_post(&g_power_ev, EV_TICK_5S); }

static void tick_thread(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    wait_for_start();
    tick_job_t jobs[] = {
        { 1000, post_1s, NULL, 0 },
        { 5000, post_5s, NULL, 0 },
    };
    for (;;) {
        k_msleep(BASE_TICK_MS);
        tick_sched_advance(jobs, ARRAY_SIZE(jobs), BASE_TICK_MS);
    }
}

/* ---------------------------------------------------------------- power */

/*
 * What the power policy last asked the hardware to do. The brown-out guard
 * overrides loads, radio and peripherals outside the policy; when it lets go
 * (shutdown aborted, or recovery) the hardware goes back to this state, so
 * the policy and the hardware never disagree.
 */
static struct {
    bool loads_on;
    bool radio_low;
    bool periph_sleep;
} g_policy_fx = { .loads_on = true, .radio_low = false, .periph_sleep = false };

static void fx_radio(void *u, bool low)
{
    ARG_UNUSED(u);
    g_policy_fx.radio_low = low;
    board_radio_low_power(low);
}

static void fx_loads(void *u, bool on)
{
    ARG_UNUSED(u);
    g_policy_fx.loads_on = on;
    board_set_loads(on);
}

static void fx_periph(void *u, bool sleep)
{
    ARG_UNUSED(u);
    g_policy_fx.periph_sleep = sleep;
    board_peripherals_sleep(sleep);
}

static void fx_notify(void *u, pwr_event_t ev) { ARG_UNUSED(u); LOG_INF("power event %d", ev); }

static void restore_policy_fx(void)
{
    board_peripherals_sleep(g_policy_fx.periph_sleep);
    board_radio_low_power(g_policy_fx.radio_low);
    board_set_loads(g_policy_fx.loads_on);
}

/*
 * In SLEEP the counter is suspended and only the SENSE edge wake-up is armed.
 * A wake edge resumes counting so the next 1 s tick can measure real motion;
 * if there is none, counting is suspended again.
 */
static bool g_counting = true;

static void set_counting(bool on)
{
    if (on != g_counting) {
        (void)(on ? pulse_counter_resume() : pulse_counter_suspend());
        g_counting = on;
    }
}

static int arb_select(void *u, arb_state_t src) { ARG_UNUSED(u); return board_select_input(src); }

static void arb_event(void *u, arb_event_t ev)
{
    ARG_UNUSED(u);
    switch (ev) {
    case ARB_EV_WIRED_FAULT: report_fault(FAULT_WIRED_CHARGE, true); break;
    case ARB_EV_WIRED_FAULT_CLEARED: report_fault(FAULT_WIRED_CHARGE, false); break;
    case ARB_EV_GEN_FAULT: report_fault(FAULT_GEN_CHARGE, true); break;
    case ARB_EV_GEN_FAULT_CLEARED: report_fault(FAULT_GEN_CHARGE, false); break;
    default: break;
    }
}

static void generator_edge_wake(void)
{
    k_event_post(&g_power_ev, EV_WAKE); /* ISR context: posting is allowed */
}

static void power_thread(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    wait_for_start();

    static const pwr_policy_cfg_t pcfg = {
        .critical_enter_pct = 5, .critical_exit_pct = 8, .keep_awake_min_pct = 25,
        .idle_timeout_s = 600, .motion_rpm = 30,
    };
    static const pwr_effects_t fx = { fx_radio, fx_loads, fx_periph, fx_notify, NULL };
    static const arb_cfg_t acfg = {
        .stall_detect_s = 5, .backoff_ms = 30000,
        .gen_restart_below_pct = 80, .gen_restart_drop_pct = 5,
        .wired_preempts_generator = true, /* a plugged-in cable takes over */
    };
    static const arb_ops_t aops = { arb_select, arb_event, NULL };
    static const bo_rpoint_t r_table[] = { { -10, 300 }, { 10, 160 } };
    static const brownout_cfg_t bcfg = {
        .enter_ocv_mv = 3300, .exit_ocv_mv = 3450, .rebound_ocv_mv = 3500,
        .max_soc_pct = 1, .confirm_samples = 30,
        .r_table = r_table, .r_count = ARRAY_SIZE(r_table), .r_default_mohm = 90,
    };

    pwr_policy_t policy;
    charge_arbiter_t arb;
    brownout_t bo;
    rate_filter_t rpm_filter;

    pwr_policy_init(&policy, &pcfg, &fx);
    arb_init(&arb, &acfg, &aops);
    brownout_init(&bo, &bcfg);
    rate_filter_init(&rpm_filter, 120, 3);
    if (pulse_counter_init(board_generator_pin(), generator_edge_wake) < 0) {
        LOG_ERR("pulse counter init failed");
    }

    for (;;) {
        /* bounded wait: the thread checks in even if no tick arrives */
        uint32_t ev = k_event_wait(&g_power_ev, EV_TICK_1S | EV_TICK_5S | EV_WAKE, false,
                                   K_MSEC(WDT_TIMEOUT_MS / 2));
        k_event_clear(&g_power_ev, ev);
        checkin(WORKER_POWER);
        if (ev & EV_WAKE) {
            set_counting(true);
        }
        if (!(ev & EV_TICK_1S)) {
            continue;
        }

        board_battery_t bat;
        bool read_ok = board_read_battery(&bat) == 0;
        report_fault(FAULT_BATTERY_READ, !read_ok);
        if (!read_ok) {
            continue;
        }

        const uint32_t pulses = g_counting ? pulse_counter_take() : 0;
        const uint16_t rpm = rate_filter_apply(
            &rpm_filter, rate_rpm_from_pulses(pulses, 1000, GEN_PULSES_PER_REV));
        bool cable = false;
        bool weak = false;
        const arb_inputs_t ain = {
            .wired = board_wired_status(&cable),
            .generator = board_generator_status(rpm),
            .phase = board_charger_phase(&weak),
            .soc_pct = bat.soc_pct,
            .weak_source = weak,
            .now_ms = k_uptime_get_32(),
        };
        report_fault(FAULT_CHARGER_BUS, arb_tick(&arb, &ain) < 0);

        const bool charging = ain.phase > CHG_PHASE_IDLE;
        switch (brownout_update(&bo, bat.vbat_mv, bat.ibat_ma, bat.temp_c, bat.soc_pct, charging)) {
        case BO_ACT_UNLOAD_AND_CONFIRM:
            board_set_loads(false);
            k_msleep(500); /* let the cell relax */
            if (board_read_battery(&bat) == 0 &&
                brownout_confirm(&bo, bat.vbat_mv, bat.ibat_ma, bat.temp_c) ==
                    BO_ACT_ENTER_SHUTDOWN) {
                LOG_WRN("brown-out: shutting down");
                board_peripherals_sleep(true);
                board_radio_low_power(true);
            } else {
                brownout_init(&bo, &bcfg); /* aborted or unreadable: start over */
                restore_policy_fx();       /* loads back only if the policy wants them */
            }
            break;
        case BO_ACT_RECOVER:
            LOG_INF("brown-out: recovered");
            restore_policy_fx();
            break;
        default:
            break;
        }

        if (bo.state == BO_SHUTDOWN) {
            continue; /* policy frozen while dark */
        }
        const pwr_inputs_t pin = {
            .soc_pct = bat.soc_pct,
            .wired_present = cable,
            .wired_charging = arb_state(&arb) == ARB_WIRED && charging,
            .rpm = rpm,
        };
        const pwr_state_t st = pwr_policy_tick(&policy, &pin);
        set_counting(st != PWR_SLEEP || rpm > 0);
    }
}

/* ---------------------------------------------------------------- comms */

static void comms_thread(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    wait_for_start();
    for (;;) {
        uint32_t ev = k_event_wait(&g_comms_ev, EV_FAULTS, false, K_MSEC(WDT_TIMEOUT_MS / 2));
        k_event_clear(&g_comms_ev, ev);
        checkin(WORKER_COMMS);

        uint8_t msg;
        for (;;) {
            k_mutex_lock(&g_fault_lock, K_FOREVER);
            bool got = fault_pop(&g_faults, &msg);
            k_mutex_unlock(&g_fault_lock);
            if (!got) {
                break;
            }
            /* hand over to BLE / UART here */
            LOG_INF("fault %u %s", msg & 0x7F, (msg & FAULT_CLEARED_FLAG) ? "cleared" : "raised");
        }
    }
}

/* ---------------------------------------------------------------- supervisor */

static void supervisor_thread(void *a, void *b, void *c)
{
    ARG_UNUSED(a); ARG_UNUSED(b); ARG_UNUSED(c);
    wait_for_start();
    const struct device *wdt = DEVICE_DT_GET(DT_ALIAS(watchdog0));
    const struct wdt_timeout_cfg cfg = {
        .window = { .min = 0, .max = WDT_TIMEOUT_MS },
        .flags = WDT_FLAG_RESET_SOC,
    };

    int ch = device_is_ready(wdt) ? wdt_install_timeout(wdt, &cfg) : -ENODEV;
    if (ch < 0 || wdt_setup(wdt, WDT_OPT_PAUSE_HALTED_BY_DBG) < 0) {
        LOG_ERR("watchdog unavailable");
        return;
    }
    for (;;) {
        k_msleep(WDT_TIMEOUT_MS / 4);
        if ((atomic_get(&g_checkins) & ALL_WORKERS) == ALL_WORKERS) {
            atomic_clear(&g_checkins);
            wdt_feed(wdt, ch);
        }
    }
}

/* All threads start at once but block in wait_for_start() until main() releases them. */
K_THREAD_DEFINE(tick_tid, 512, tick_thread, NULL, NULL, NULL, 9, 0, 0);
K_THREAD_DEFINE(power_tid, 2048, power_thread, NULL, NULL, NULL, 7, 0, 0);
K_THREAD_DEFINE(comms_tid, 1024, comms_thread, NULL, NULL, NULL, 8, 0, 0);
K_THREAD_DEFINE(supervisor_tid, 512, supervisor_thread, NULL, NULL, NULL, 5, 0, 0);

int main(void)
{
    fault_reporter_init(&g_faults, on_fault_queued, NULL);

    const int rc = board_init();
    if (rc < 0) {
        /* threads stay parked: nothing touches hardware that is not set up */
        LOG_ERR("board init failed (%d)", rc);
        return rc;
    }
    k_event_post(&g_start_ev, EV_STARTED);
    return 0;
}

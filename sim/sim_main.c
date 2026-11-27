/*
 * SPDX-License-Identifier: MIT
 *
 * Host simulator: wires every module together against a crude battery model
 * and runs a scripted day (idle, charge, motion, drain to brown-out, recover).
 * Time is compressed: a tiny cell makes SoC move a few % per second.
 *
 * Build and run:  make sim
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "brownout.h"
#include "charge_arbiter.h"
#include "fault_reporter.h"
#include "kv_mem.h"
#include "level_alerts.h"
#include "power_policy.h"
#include "rate_estimator.h"
#include "ring_log.h"
#include "settings_store.h"

/* ------------------------------------------------------------ fault codes */
enum { FAULT_CHARGER_BUS = 1, FAULT_WIRED_CHARGE = 2, FAULT_GEN_CHARGE = 3 };

/* ------------------------------------------------------------ settings */
typedef struct {
    uint16_t idle_timeout_s;
    uint8_t alerts_enabled;
} sim_settings_t;

static bool valid_timeout(const void *v, size_t n)
{
    uint16_t t;
    (void)n;
    memcpy(&t, v, sizeof(t));
    return t >= 5 && t <= 3600;
}

static const settings_field_t k_fields[] = {
    { 1, offsetof(sim_settings_t, idle_timeout_s), 2, valid_timeout },
    { 2, offsetof(sim_settings_t, alerts_enabled), 1, NULL },
};
static const sim_settings_t k_defaults = { .idle_timeout_s = 20, .alerts_enabled = 1 };

/* ------------------------------------------------------------ battery model */
#define CELL_CAPACITY_MAS  (25 * 3600)  /* 20 mAh: compressed time */
#define CELL_R_MOHM        120

typedef struct {
    int32_t charge_mas;
    int32_t current_ma; /* + charging */
} cell_t;

static uint8_t cell_soc(const cell_t *c)
{
    int32_t soc = (c->charge_mas * 100) / CELL_CAPACITY_MAS;
    return (uint8_t)(soc < 0 ? 0 : soc > 100 ? 100 : soc);
}

static int32_t cell_ocv_mv(const cell_t *c)
{
    return 3000 + 12 * (int32_t)cell_soc(c);
}

static int32_t cell_vbat_mv(const cell_t *c)
{
    return cell_ocv_mv(c) + (c->current_ma * CELL_R_MOHM) / 1000;
}

/* ------------------------------------------------------------ world */
typedef struct {
    uint32_t t;
    cell_t cell;
    bool cable;
    bool gen_disabled;
    uint16_t raw_rpm;
    bool loads_on;
    bool policy_loads; /* what the power policy last asked for */
    bool asleep;
    bool shutdown;
    arb_state_t charger_input;
    bool inject_bus_error;
} world_t;

static world_t W;

typedef struct {
    uint32_t t;
    uint8_t from, to;
} transition_rec_t;

static transition_rec_t g_log_storage[8];
static ring_log_t g_log;

#define SAY(...)                                                                         \
    do {                                                                                 \
        printf("[t=%4lus soc=%3u%%] ", (unsigned long)W.t, cell_soc(&W.cell));           \
        printf(__VA_ARGS__);                                                             \
        printf("\n");                                                                    \
    } while (0)

/* ------------------------------------------------------------ effects */
static void fx_radio(void *u, bool low) { (void)u; SAY("  radio -> %s", low ? "low-power advertising" : "normal"); }
static void fx_loads(void *u, bool on) { (void)u; W.loads_on = W.policy_loads = on; SAY("  aux loads -> %s", on ? "ON" : "off"); }
static void fx_periph(void *u, bool s) { (void)u; W.asleep = s; SAY("  peripherals -> %s", s ? "sleep" : "awake"); }
static void fx_notify(void *u, pwr_event_t ev)
{
    static const char *const n[] = { "SLEEP_ENTER", "SLEEP_EXIT", "KEEP_AWAKE_ON", "KEEP_AWAKE_OFF",
                                     "CRITICAL_ON", "CRITICAL_OFF", "CHARGING_ON", "CHARGING_OFF" };
    (void)u;
    SAY("  event %s", n[ev]);
}

static int arb_select(void *u, arb_state_t src)
{
    static const char *const n[] = { "none", "WIRED", "GENERATOR" };
    (void)u;
    W.charger_input = src;
    SAY("  charger input -> %s", n[src]);
    return 0;
}

static fault_reporter_t g_faults;

static void arb_event(void *u, arb_event_t ev)
{
    (void)u;
    switch (ev) {
    case ARB_EV_WIRED_FAULT: fault_report(&g_faults, FAULT_WIRED_CHARGE, true); break;
    case ARB_EV_WIRED_FAULT_CLEARED: fault_report(&g_faults, FAULT_WIRED_CHARGE, false); break;
    case ARB_EV_GEN_FAULT: fault_report(&g_faults, FAULT_GEN_CHARGE, true); break;
    case ARB_EV_GEN_FAULT_CLEARED: fault_report(&g_faults, FAULT_GEN_CHARGE, false); break;
    case ARB_EV_GEN_TAPER_LOCK: SAY("  generator locked out (battery in CV phase)"); break;
    case ARB_EV_GEN_TAPER_UNLOCK: SAY("  generator allowed again"); break;
    default: break;
    }
}

/* ------------------------------------------------------------ physics */
static chg_phase_t charger_phase(void)
{
    if (W.charger_input == ARB_IDLE) {
        return CHG_PHASE_IDLE;
    }
    if (W.charger_input == ARB_GENERATOR && W.raw_rpm < 60) {
        return CHG_PHASE_IDLE; /* not enough input power */
    }
    uint8_t soc = cell_soc(&W.cell);
    return soc < 80 ? CHG_PHASE_FAST : soc < 99 ? CHG_PHASE_TAPER : CHG_PHASE_DONE;
}

static void physics_step(chg_phase_t phase)
{
    int32_t i = 0;

    if (W.shutdown) {
        i = -1;
    } else if (W.asleep) {
        i = -5;
    } else {
        i = -300 - (W.loads_on ? 400 : 0);
    }
    if (phase == CHG_PHASE_FAST) {
        i += (W.charger_input == ARB_WIRED) ? 1500 : 600;
    } else if (phase == CHG_PHASE_TAPER) {
        i += 60 * (100 - (int32_t)cell_soc(&W.cell));
    }
    W.cell.current_ma = i;
    W.cell.charge_mas += i;
    if (W.cell.charge_mas < 0) {
        W.cell.charge_mas = 0;
    }
    if (W.cell.charge_mas > CELL_CAPACITY_MAS) {
        W.cell.charge_mas = CELL_CAPACITY_MAS;
    }
}

/* ------------------------------------------------------------ script */
typedef enum { S_PARKED, S_CHARGING, S_MOTION, S_PARK_AGAIN, S_DRAIN, S_DEAD, S_RESCUE, S_DONE } stage_t;

static stage_t script(stage_t s, uint32_t *stage_t0, pwr_state_t ps, const brownout_t *bo)
{
    const uint32_t dt = W.t - *stage_t0;
    stage_t next = s;

    switch (s) {
    case S_PARKED:
        if (dt >= 40) { SAY(">> cable plugged in"); W.cable = true; next = S_CHARGING; }
        break;
    case S_CHARGING:
        if (cell_soc(&W.cell) >= 92) { SAY(">> cable unplugged, motion starts"); W.cable = false; W.raw_rpm = 180; next = S_MOTION; }
        break;
    case S_MOTION:
        if (dt == 15) { SAY(">> EMI burst on the sensor line"); W.raw_rpm = 5000; }
        else if (dt == 16) { W.raw_rpm = 180; }
        if (dt == 30) { SAY(">> charger read fails once (bus glitch)"); W.inject_bus_error = true; }
        if (dt >= 90) { SAY(">> motion stops"); W.raw_rpm = 0; next = S_PARK_AGAIN; }
        break;
    case S_PARK_AGAIN:
        if (dt >= 40) { SAY(">> long motion session, generator disabled by the user"); W.gen_disabled = true; W.raw_rpm = 150; next = S_DRAIN; }
        break;
    case S_DRAIN:
        if (bo->state == BO_SHUTDOWN) { SAY(">> device is dark, motion stops"); W.raw_rpm = 0; next = S_DEAD; }
        break;
    case S_DEAD:
        if (dt >= 15) { SAY(">> cable plugged in"); W.cable = true; next = S_RESCUE; }
        break;
    case S_RESCUE:
        if (ps == PWR_CHARGING && cell_soc(&W.cell) >= 40) { next = S_DONE; }
        break;
    case S_DONE:
        break;
    }
    if (next != s) {
        *stage_t0 = W.t;
    }
    return next;
}

int main(void)
{
    /* settings */
    kv_mem_t mem;
    kv_backend_t kv;
    sim_settings_t cfg_ram;
    kv_mem_init(&mem, &kv);
    settings_store_t store = {
        .kv = &kv, .version = 1, .fields = k_fields, .field_count = 2,
        .ram = &cfg_ram, .defaults = &k_defaults, .ram_size = sizeof(cfg_ram),
    };
    int rc = settings_init(&store);
    printf("settings: init -> %d (2 = fresh defaults), idle timeout %us\n\n", rc,
           cfg_ram.idle_timeout_s);

    /* modules */
    const pwr_policy_cfg_t pcfg = {
        .critical_enter_pct = 5, .critical_exit_pct = 8, .keep_awake_min_pct = 25,
        .idle_timeout_s = cfg_ram.idle_timeout_s, .motion_rpm = 30,
    };
    const pwr_effects_t fx = { fx_radio, fx_loads, fx_periph, fx_notify, NULL };
    pwr_policy_t policy;
    pwr_policy_init(&policy, &pcfg, &fx);

    const arb_cfg_t acfg = { .stall_detect_s = 5, .backoff_ms = 30000,
                             .gen_restart_below_pct = 75, .gen_restart_drop_pct = 5 };
    const arb_ops_t aops = { arb_select, arb_event, NULL };
    charge_arbiter_t arb;
    arb_init(&arb, &acfg, &aops);

    static const bo_rpoint_t rt[] = { { 0, 250 } };
    const brownout_cfg_t bcfg = { .enter_ocv_mv = 3040, .exit_ocv_mv = 3150, .rebound_ocv_mv = 3300,
                                  .max_soc_pct = 3, .confirm_samples = 5,
                                  .r_table = rt, .r_count = 1, .r_default_mohm = CELL_R_MOHM };
    brownout_t bo;
    brownout_init(&bo, &bcfg);

    static const uint8_t thresholds[] = { 20, 15, 10, 5 };
    level_alerts_t alerts;
    level_alerts_init(&alerts, thresholds, 4, 3);
    level_alerts_enable(&alerts, cfg_ram.alerts_enabled != 0);

    rate_filter_t rpm_filter;
    rate_filter_init(&rpm_filter, 80, 3);

    fault_reporter_init(&g_faults, NULL, NULL);
    ring_log_init(&g_log, g_log_storage, sizeof(transition_rec_t), PH_ARRAY_SIZE(g_log_storage));

    /* world */
    memset(&W, 0, sizeof(W));
    W.cell.charge_mas = CELL_CAPACITY_MAS * 30 / 100;

    stage_t stage = S_PARKED;
    uint32_t stage_t0 = 0;

    for (W.t = 0; W.t < 2000 && stage != S_DONE; W.t++) {
        const uint16_t rpm = rate_filter_apply(&rpm_filter, W.raw_rpm);
        if (rpm != W.raw_rpm) {
            SAY("rpm filter: raw %u rejected, holding %u", W.raw_rpm, rpm);
        }
        const chg_phase_t phase = charger_phase();
        const uint8_t soc = cell_soc(&W.cell);

        /* charging arbiter (charger hardware keeps running even when "off") */
        const arb_inputs_t ain = {
            .wired = W.cable ? SRC_READY : SRC_NOT_READY,
            .generator = W.inject_bus_error ? SRC_BUS_ERROR : (rpm >= 60 ? SRC_READY : SRC_NOT_READY),
            .phase = phase,
            .soc_pct = soc,
            .generator_disabled = W.gen_disabled,
            .weak_source = false,
            .now_ms = W.t * 1000u,
        };
        fault_report(&g_faults, FAULT_CHARGER_BUS, arb_tick(&arb, &ain) < 0);
        W.inject_bus_error = false;

        /* brown-out guard */
        const bool charging = phase != CHG_PHASE_IDLE;
        switch (brownout_update(&bo, cell_vbat_mv(&W.cell), W.cell.current_ma, 20, soc, charging)) {
        case BO_ACT_UNLOAD_AND_CONFIRM:
            SAY("brown-out suspected (OCV %ld mV): loads off, re-measuring", (long)bo.last_ocv_mv);
            W.loads_on = false;
            W.cell.current_ma = -300;
            if (brownout_confirm(&bo, cell_vbat_mv(&W.cell), W.cell.current_ma, 20) ==
                BO_ACT_ENTER_SHUTDOWN) {
                SAY("brown-out CONFIRMED -> software shutdown");
                W.shutdown = true;
            } else {
                SAY("rebound: shutdown aborted");
                W.loads_on = W.policy_loads; /* back to what the policy wants */
            }
            break;
        case BO_ACT_RECOVER:
            SAY("battery recovered -> leaving shutdown");
            W.shutdown = false;
            W.loads_on = W.policy_loads;
            break;
        default:
            break;
        }

        /* power policy is frozen while shut down */
        if (!W.shutdown) {
            const pwr_state_t before = pwr_policy_state(&policy);
            const pwr_inputs_t pin = {
                .soc_pct = soc,
                .wired_present = W.cable,
                .wired_charging = arb_state(&arb) == ARB_WIRED && charging,
                .rpm = rpm,
            };
            const pwr_state_t after = pwr_policy_tick(&policy, &pin);
            if (after != before) {
                SAY("policy %s -> %s", pwr_state_name(before), pwr_state_name(after));
                const transition_rec_t rec = { W.t, (uint8_t)before, (uint8_t)after };
                ring_log_push(&g_log, &rec);
            }
            const int alert = level_alerts_update(&alerts, soc);
            if (alert >= 0) {
                SAY("battery alert: <= %u%% (blink x%d)", thresholds[alert], alert + 1);
            }
        }

        uint8_t msg;
        while (fault_pop(&g_faults, &msg)) {
            SAY("fault %u %s", msg & 0x7Fu, (msg & FAULT_CLEARED_FLAG) ? "cleared" : "RAISED");
        }

        physics_step(phase);
        stage = script(stage, &stage_t0, pwr_policy_state(&policy), &bo);
    }
    if (stage == S_DONE) {
        SAY("scenario complete");
    }

    printf("\nlast %u policy transitions (ring log, %lu overwritten):\n",
           (unsigned)ring_log_count(&g_log), (unsigned long)g_log.overwritten);
    for (size_t i = 0; i < ring_log_count(&g_log); i++) {
        transition_rec_t r;
        ring_log_get(&g_log, i, &r);
        printf("  t=%4lus  %-10s -> %s\n", (unsigned long)r.t, pwr_state_name((pwr_state_t)r.from),
               pwr_state_name((pwr_state_t)r.to));
    }
    return stage == S_DONE ? 0 : 1;
}

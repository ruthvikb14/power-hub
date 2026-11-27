/*
 * SPDX-License-Identifier: MIT
 *
 * Software brown-out protection based on an estimated open-circuit voltage.
 *
 * Terminal voltage under load sags by I * R_internal, and R_internal grows a
 * lot in the cold. Deciding on raw VBAT would shut the device down on every
 * load spike in winter. Instead:
 *
 *   1. OCV = VBAT - IBAT * R(temp)  (IBAT > 0 while charging, < 0 discharging)
 *   2. Shutdown needs N consecutive samples with OCV below threshold AND a
 *      low fuel-gauge SoC AND no charger (two independent witnesses).
 *   3. Before committing, the caller removes the loads, lets the cell relax
 *      and calls brownout_confirm(). A strong rebound aborts the shutdown:
 *      the low reading was load sag, not an empty cell.
 *   4. Recovery needs N consecutive samples above a higher threshold while
 *      charging (hysteresis band between enter and exit).
 */
#ifndef BROWNOUT_H
#define BROWNOUT_H

#include "ph_common.h"

/** Piecewise internal resistance: first row with temp_c < below_c applies. */
typedef struct {
    int16_t below_c;
    uint16_t r_mohm;
} bo_rpoint_t;

typedef struct {
    int32_t enter_ocv_mv;     /**< shutdown if OCV below */
    int32_t exit_ocv_mv;      /**< recover if OCV above (while charging) */
    int32_t rebound_ocv_mv;   /**< abort the shutdown if unloaded OCV above */
    uint8_t max_soc_pct;      /**< shutdown only if SoC <= this */
    uint16_t confirm_samples; /**< debounce length for enter and exit */
    const bo_rpoint_t *r_table;
    size_t r_count;
    uint16_t r_default_mohm;  /**< used above the last table row */
} brownout_cfg_t;

typedef enum { BO_RUNNING = 0, BO_PENDING_CONFIRM, BO_SHUTDOWN } bo_state_t;

typedef enum {
    BO_ACT_NONE = 0,
    BO_ACT_UNLOAD_AND_CONFIRM, /**< remove loads, wait, then call brownout_confirm() */
    BO_ACT_ENTER_SHUTDOWN,
    BO_ACT_ABORTED,
    BO_ACT_RECOVER,
} bo_action_t;

typedef struct {
    brownout_cfg_t cfg;
    bo_state_t state;
    uint16_t enter_count;
    uint16_t exit_count;
    int32_t last_ocv_mv;
} brownout_t;

void brownout_init(brownout_t *bo, const brownout_cfg_t *cfg);

uint16_t brownout_resistance_mohm(const brownout_cfg_t *cfg, int16_t temp_c);

int32_t brownout_estimate_ocv(const brownout_cfg_t *cfg, int32_t vbat_mv, int32_t ibat_ma, int16_t temp_c);

/** Feed one sample (1 Hz). */
bo_action_t brownout_update(brownout_t *bo, int32_t vbat_mv, int32_t ibat_ma, int16_t temp_c, uint8_t soc_pct, bool charging);

/** Second-stage check with loads removed. Valid only in BO_PENDING_CONFIRM. */
bo_action_t brownout_confirm(brownout_t *bo, int32_t vbat_mv, int32_t ibat_ma, int16_t temp_c);

#endif /* BROWNOUT_H */

/* SPDX-License-Identifier: MIT */
#include "brownout.h"

void brownout_init(brownout_t *bo, const brownout_cfg_t *cfg)
{
    *bo = (brownout_t){ 0 };
    bo->cfg = *cfg;
    bo->state = BO_RUNNING;
}

uint16_t brownout_resistance_mohm(const brownout_cfg_t *cfg, int16_t temp_c)
{
    for (size_t i = 0; i < cfg->r_count; i++) {
        if (temp_c < cfg->r_table[i].below_c) {
            return cfg->r_table[i].r_mohm;
        }
    }
    return cfg->r_default_mohm;
}

int32_t brownout_estimate_ocv(const brownout_cfg_t *cfg, int32_t vbat_mv, int32_t ibat_ma, int16_t temp_c)
{
    const int32_t r_mohm = brownout_resistance_mohm(cfg, temp_c);
    /* mA * mOhm = uV  ->  / 1000 = mV */
    const int32_t drop_mv = (ibat_ma * r_mohm) / 1000;
    return vbat_mv - drop_mv;
}

bo_action_t brownout_update(brownout_t *bo, int32_t vbat_mv, int32_t ibat_ma, int16_t temp_c, uint8_t soc_pct, bool charging)
{
    const int32_t ocv = brownout_estimate_ocv(&bo->cfg, vbat_mv, ibat_ma, temp_c);
    bo->last_ocv_mv = ocv;

    switch (bo->state) {
    case BO_RUNNING:
        bo->exit_count = 0;
        if (ocv < bo->cfg.enter_ocv_mv && soc_pct <= bo->cfg.max_soc_pct && !charging) {
            if (++bo->enter_count >= bo->cfg.confirm_samples) {
                bo->enter_count = 0;
                bo->state = BO_PENDING_CONFIRM;
                return BO_ACT_UNLOAD_AND_CONFIRM;
            }
        } else {
            bo->enter_count = 0;
        }
        return BO_ACT_NONE;

    case BO_PENDING_CONFIRM:
        return BO_ACT_NONE; /* waiting for brownout_confirm() */

    case BO_SHUTDOWN:
        bo->enter_count = 0;
        if (ocv > bo->cfg.exit_ocv_mv && charging) {
            if (++bo->exit_count >= bo->cfg.confirm_samples) {
                bo->exit_count = 0;
                bo->state = BO_RUNNING;
                return BO_ACT_RECOVER;
            }
        } else {
            bo->exit_count = 0;
        }
        return BO_ACT_NONE;
    }
    return BO_ACT_NONE;
}

bo_action_t brownout_confirm(brownout_t *bo, int32_t vbat_mv, int32_t ibat_ma, int16_t temp_c)
{
    if (bo->state != BO_PENDING_CONFIRM) {
        return BO_ACT_NONE;
    }
    const int32_t ocv = brownout_estimate_ocv(&bo->cfg, vbat_mv, ibat_ma, temp_c);
    bo->last_ocv_mv = ocv;

    if (ocv > bo->cfg.rebound_ocv_mv) {
        bo->state = BO_RUNNING;
        return BO_ACT_ABORTED;
    }
    bo->state = BO_SHUTDOWN;
    return BO_ACT_ENTER_SHUTDOWN;
}

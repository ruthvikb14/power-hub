/*
 * SPDX-License-Identifier: MIT
 *
 * Board hooks used by app_main.c. Implement these for your hardware
 * (charger, fuel gauge, PD controller, load switches). They are intentionally
 * thin: all decisions live in the portable modules under src/.
 */
#ifndef BOARD_H
#define BOARD_H

#include "charge_arbiter.h"
#include "ph_common.h"

typedef struct {
    int32_t vbat_mv;
    int32_t ibat_ma;   /**< + charging */
    uint8_t soc_pct;
    int16_t temp_c;
} board_battery_t;

int board_init(void);
int board_read_battery(board_battery_t *out);
src_status_t board_wired_status(bool *cable_present);
src_status_t board_generator_status(uint16_t rpm);
chg_phase_t board_charger_phase(bool *weak_source);
int board_select_input(arb_state_t src);

void board_set_loads(bool on);
void board_radio_low_power(bool low);
void board_peripherals_sleep(bool sleep);

uint32_t board_generator_pin(void);

#endif /* BOARD_H */

/*
 * SPDX-License-Identifier: MIT
 *
 * Zephyr I2C adapter for bus_t and ph_clock_t.
 *
 * A board.c that talks to a mailbox device wires the bus lock into it:
 *
 *     mailbox_t mb = {
 *         .bus = &bus, .clk = &g_zephyr_clock, ...,
 *         .lock = bus_i2c_lock, .unlock = bus_i2c_unlock,
 *     };
 */
#ifndef BUS_I2C_H
#define BUS_I2C_H

#include <zephyr/device.h>

#include "bus.h"

int bus_i2c_init(bus_t *bus, const struct device *i2c_dev);

/** Recursive bus lock; signatures match the mailbox_t lock hooks. */
void bus_i2c_lock(void *ctx);
void bus_i2c_unlock(void *ctx);

extern const ph_clock_t g_zephyr_clock;

#endif /* BUS_I2C_H */

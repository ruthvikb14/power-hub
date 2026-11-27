/*
 * SPDX-License-Identifier: MIT
 *
 * Hardware abstraction for register-based peripherals and time.
 *
 * Drivers take these interfaces instead of calling an RTOS directly, so the
 * same driver code runs against real I2C on target (port/zephyr/bus_i2c.c)
 * and against scripted fakes in unit tests.
 */
#ifndef BUS_H
#define BUS_H

#include "ph_common.h"

typedef struct {
    int (*write)(void *ctx, uint8_t addr, const uint8_t *buf, size_t len);
    int (*write_read)(void *ctx, uint8_t addr, const uint8_t *tx, size_t tx_len, uint8_t *rx, size_t rx_len);
    void *ctx;
} bus_t;

typedef struct {
    uint32_t (*now_ms)(void *ctx);
    void (*sleep_ms)(void *ctx, uint32_t ms);
    void *ctx;
} ph_clock_t;

/** Read `len` bytes starting at register `reg`. */
static inline int bus_read_regs(const bus_t *bus, uint8_t addr, uint8_t reg, uint8_t *out, size_t len)
{
    return bus->write_read(bus->ctx, addr, &reg, 1, out, len);
}

#endif /* BUS_H */

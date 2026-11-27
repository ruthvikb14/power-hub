/*
 * SPDX-License-Identifier: MIT
 *
 * bus_t adapter for Zephyr I2C.
 *
 * Several threads talk to devices on the same bus, and multi-transfer
 * sequences (mailbox command + poll + read) must not interleave with another
 * thread's traffic. The adapter serialises single transfers; a mailbox is
 * given bus_i2c_lock()/bus_i2c_unlock() as its lock hooks so that it holds
 * the bus for a whole command (see bus_i2c.h).
 */
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>

#include "bus_i2c.h"

K_MUTEX_DEFINE(g_bus_lock);

void bus_i2c_lock(void *ctx)
{
    ARG_UNUSED(ctx);
    k_mutex_lock(&g_bus_lock, K_FOREVER); /* recursive: nested transfers are fine */
}

void bus_i2c_unlock(void *ctx)
{
    ARG_UNUSED(ctx);
    k_mutex_unlock(&g_bus_lock);
}

static int z_write(void *ctx, uint8_t addr, const uint8_t *buf, size_t len)
{
    const struct device *dev = ctx;

    bus_i2c_lock(NULL);
    int rc = i2c_write(dev, buf, (uint32_t)len, addr);
    bus_i2c_unlock(NULL);
    return rc;
}

static int z_write_read(void *ctx, uint8_t addr, const uint8_t *tx, size_t tx_len, uint8_t *rx,
                        size_t rx_len)
{
    const struct device *dev = ctx;

    bus_i2c_lock(NULL);
    int rc = i2c_write_read(dev, addr, tx, tx_len, rx, rx_len);
    bus_i2c_unlock(NULL);
    return rc;
}

int bus_i2c_init(bus_t *bus, const struct device *i2c_dev)
{
    if (!device_is_ready(i2c_dev)) {
        return -ENODEV;
    }
    bus->write = z_write;
    bus->write_read = z_write_read;
    bus->ctx = (void *)i2c_dev;
    return 0;
}

/* ---- clock ---- */

static uint32_t z_now_ms(void *ctx)
{
    ARG_UNUSED(ctx);
    return k_uptime_get_32();
}

static void z_sleep_ms(void *ctx, uint32_t ms)
{
    ARG_UNUSED(ctx);
    k_msleep((int32_t)ms);
}

const ph_clock_t g_zephyr_clock = { z_now_ms, z_sleep_ms, NULL };

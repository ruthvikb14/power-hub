/*
 * SPDX-License-Identifier: MIT
 *
 * Write-then-read-back helper for configuration registers.
 *
 * Some devices (fuel gauges in particular) may silently ignore a write while
 * an internal update is running. Configuration that matters is therefore
 * written, read back and retried until it sticks.
 */
#ifndef REG_VERIFY_H
#define REG_VERIFY_H

#include "bus.h"

/**
 * Write a little-endian 16-bit register and verify it.
 * @param attempts total tries (>= 1)
 * @param settle_ms delay between write and read-back
 * @return 0 on success, -EIO if it never verified, -EINVAL on bad args.
 */
int reg16_write_verify(const bus_t *bus, const ph_clock_t *clk, uint8_t addr, uint8_t reg, uint16_t value, unsigned attempts, uint32_t settle_ms);

#endif /* REG_VERIFY_H */

/* SPDX-License-Identifier: MIT */
#include "reg_verify.h"

int reg16_write_verify(const bus_t *bus, const ph_clock_t *clk, uint8_t addr, uint8_t reg, uint16_t value, unsigned attempts, uint32_t settle_ms)
{
    if (attempts == 0) {
        return -EINVAL;
    }
    const uint8_t tx[3] = { reg, (uint8_t)value, (uint8_t)(value >> 8) };

    for (unsigned i = 0; i < attempts; i++) {
        uint8_t rb[2];

        if (bus->write(bus->ctx, addr, tx, sizeof(tx)) < 0) {
            continue;
        }
        if (clk && settle_ms) {
            clk->sleep_ms(clk->ctx, settle_ms);
        }
        if (bus_read_regs(bus, addr, reg, rb, sizeof(rb)) < 0) {
            continue;
        }
        if ((uint16_t)(rb[0] | (rb[1] << 8)) == value) {
            return 0;
        }
    }
    return -EIO;
}

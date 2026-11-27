/* SPDX-License-Identifier: MIT */
#include "mailbox.h"

#include <string.h>

/* Status nibble returned as the first output byte of the tunnel commands. */
#define TUNNEL_STATUS_MASK 0x0Fu

static int write_reg(const mailbox_t *mb, uint8_t reg, const uint8_t *data, size_t len)
{
    uint8_t tx[2 + MAILBOX_MAX_DATA];

    if (len > MAILBOX_MAX_DATA) {
        return -EINVAL;
    }
    tx[0] = reg;
    tx[1] = (uint8_t)len;
    memcpy(&tx[2], data, len);
    return mb->bus->write(mb->bus->ctx, mb->addr, tx, len + 2);
}

static int read_reg(const mailbox_t *mb, uint8_t reg, uint8_t *data, size_t len)
{
    uint8_t rx[1 + MAILBOX_MAX_DATA];

    if (len > MAILBOX_MAX_DATA) {
        return -EINVAL;
    }
    int rc = bus_read_regs(mb->bus, mb->addr, reg, rx, len + 1);
    if (rc < 0) {
        return rc;
    }
    memcpy(data, &rx[1], len); /* skip the length prefix */
    return 0;
}

static int exec_unlocked(const mailbox_t *mb, const char cmd[4], const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len)
{
    static const uint8_t k_done[4] = { 0, 0, 0, 0 };
    uint8_t status[4];
    int rc;

    if (in_len) {
        rc = write_reg(mb, mb->data_reg, in, in_len);
        if (rc < 0) {
            return rc;
        }
    }
    rc = write_reg(mb, mb->cmd_reg, (const uint8_t *)cmd, 4);
    if (rc < 0) {
        return rc;
    }

    const uint32_t start = mb->clk->now_ms(mb->clk->ctx);
    for (;;) {
        rc = read_reg(mb, mb->cmd_reg, status, sizeof(status));
        if (rc < 0) {
            return rc;
        }
        if (memcmp(status, k_done, 4) == 0) {
            break;
        }
        if (memcmp(status, mb->rejected_code, 4) == 0) {
            return -EINVAL;
        }
        if (mb->clk->now_ms(mb->clk->ctx) - start >= mb->timeout_ms) {
            return -ETIMEDOUT;
        }
        mb->clk->sleep_ms(mb->clk->ctx, mb->poll_interval_ms);
    }

    return out_len ? read_reg(mb, mb->data_reg, out, out_len) : 0;
}

int mailbox_exec(const mailbox_t *mb, const char cmd[4], const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len)
{
    if (in_len > MAILBOX_MAX_DATA || out_len > MAILBOX_MAX_DATA) {
        return -EINVAL;
    }
    if (mb->lock) {
        mb->lock(mb->lock_ctx);
    }
    const int rc = exec_unlocked(mb, cmd, in, in_len, out, out_len);
    if (mb->unlock) {
        mb->unlock(mb->lock_ctx);
    }
    return rc;
}

int tunnel_read(const mailbox_tunnel_t *t, uint8_t reg, uint8_t *buf, size_t len)
{
    uint8_t out[1 + MAILBOX_MAX_DATA];

    if (len == 0 || len + 1 > MAILBOX_MAX_DATA) {
        return -EINVAL;
    }
    const uint8_t in[3] = { t->target_addr, reg, (uint8_t)len };
    int rc = mailbox_exec(t->mb, t->read_cmd, in, sizeof(in), out, len + 1);
    if (rc < 0) {
        return rc;
    }
    if (out[0] & TUNNEL_STATUS_MASK) {
        return -EIO; /* controller reached the bus but the target NAKed */
    }
    memcpy(buf, &out[1], len);
    return 0;
}

int tunnel_write(const mailbox_tunnel_t *t, uint8_t reg, const uint8_t *buf, size_t len)
{
    uint8_t in[3 + MAILBOX_MAX_DATA];
    uint8_t status;

    if (len == 0 || len + 3 > MAILBOX_MAX_DATA) {
        return -EINVAL;
    }
    in[0] = t->target_addr;
    in[1] = (uint8_t)(len + 1); /* register byte + data */
    in[2] = reg;
    memcpy(&in[3], buf, len);

    int rc = mailbox_exec(t->mb, t->write_cmd, in, len + 3, &status, 1);
    if (rc < 0) {
        return rc;
    }
    return (status & TUNNEL_STATUS_MASK) ? -EIO : 0;
}

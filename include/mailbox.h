/*
 * SPDX-License-Identifier: MIT
 *
 * Command-mailbox transport, as used by many USB-PD / smart power controllers.
 *
 * Protocol (register access is length-prefixed: write [reg, len, bytes...],
 * read returns [len, bytes...]):
 *
 *   1. optional: write the input payload into the DATA register
 *   2. write a 4-character command code into the CMD register
 *   3. poll CMD until it reads back as four zero bytes (= done), or as the
 *      controller's "rejected" code, or the timeout expires
 *   4. optional: read the output payload from the DATA register
 *
 * On top of it, the "tunnel" helpers reach a SECOND device that sits behind
 * the controller on its own I2C bus (e.g. a battery charger wired only to the
 * PD controller), through the controller's I2C-master commands.
 */
#ifndef MAILBOX_H
#define MAILBOX_H

#include "bus.h"

#define MAILBOX_MAX_DATA 64u

typedef struct {
    const bus_t *bus;
    const ph_clock_t *clk;
    uint8_t addr;
    uint8_t cmd_reg;
    uint8_t data_reg;
    char rejected_code[4];   /**< what CMD reads back as for an unknown command */
    uint32_t poll_interval_ms;
    uint32_t timeout_ms;
    /**
     * Optional bus lock held for the whole command (write, poll, read), so
     * another thread's traffic cannot land in the middle of it. Both NULL
     * when the bus has a single user.
     */
    void (*lock)(void *lock_ctx);
    void (*unlock)(void *lock_ctx);
    void *lock_ctx;
} mailbox_t;

/**
 * Execute one command, holding the mailbox lock (if any) throughout.
 * @return 0, -EINVAL (rejected / bad args), -ETIMEDOUT, or a bus error.
 */
int mailbox_exec(const mailbox_t *mb, const char cmd[4], const uint8_t *in, size_t in_len, uint8_t *out, size_t out_len);

typedef struct {
    const mailbox_t *mb;
    char read_cmd[4];
    char write_cmd[4];
    uint8_t target_addr;     /**< address of the device behind the controller */
} mailbox_tunnel_t;

/** Read `len` registers of the tunnelled device. @return 0 or negative errno. */
int tunnel_read(const mailbox_tunnel_t *t, uint8_t reg, uint8_t *buf, size_t len);

/** Write `len` registers of the tunnelled device. @return 0 or negative errno. */
int tunnel_write(const mailbox_tunnel_t *t, uint8_t reg, const uint8_t *buf, size_t len);

#endif /* MAILBOX_H */

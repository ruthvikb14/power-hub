/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "mailbox.h"
#include "reg_verify.h"
#include "test.h"

/* ------------------------------------------------------------------ clock */

typedef struct {
    uint32_t now;
} fake_clock_t;

static uint32_t clk_now(void *c) { return ((fake_clock_t *)c)->now; }
static void clk_sleep(void *c, uint32_t ms) { ((fake_clock_t *)c)->now += ms; }

/* ------------------------------------------- 16-bit register device (gauge) */

#define GAUGE_ADDR 0x48

typedef struct {
    uint16_t regs[256];
    int ignore_writes; /* drop this many writes (device busy) */
    bool bus_down;
} fake_gauge_t;

static int gauge_write(void *ctx, uint8_t addr, const uint8_t *buf, size_t len)
{
    fake_gauge_t *g = ctx;
    if (g->bus_down || addr != GAUGE_ADDR || len != 3) {
        return -EIO;
    }
    if (g->ignore_writes > 0) {
        g->ignore_writes--;
        return 0; /* ACKed but not applied */
    }
    g->regs[buf[0]] = (uint16_t)(buf[1] | (buf[2] << 8));
    return 0;
}

static int gauge_write_read(void *ctx, uint8_t addr, const uint8_t *tx, size_t tx_len,
                            uint8_t *rx, size_t rx_len)
{
    fake_gauge_t *g = ctx;
    if (g->bus_down || addr != GAUGE_ADDR || tx_len != 1 || rx_len != 2) {
        return -EIO;
    }
    rx[0] = (uint8_t)g->regs[tx[0]];
    rx[1] = (uint8_t)(g->regs[tx[0]] >> 8);
    return 0;
}

static void test_write_verify_paths(void)
{
    static fake_gauge_t g;
    fake_clock_t c = { 0 };
    const bus_t bus = { gauge_write, gauge_write_read, &g };
    const ph_clock_t clk = { clk_now, clk_sleep, &c };

    memset(&g, 0, sizeof(g));
    CHECK_EQ(reg16_write_verify(&bus, &clk, GAUGE_ADDR, 0x18, 0x1234, 3, 1), 0);
    CHECK_EQ(g.regs[0x18], 0x1234);
    CHECK_EQ(c.now, 1);

    g.ignore_writes = 2; /* succeeds on the 3rd and last try */
    CHECK_EQ(reg16_write_verify(&bus, &clk, GAUGE_ADDR, 0x1E, 0xBEEF, 3, 1), 0);

    g.ignore_writes = 3;
    CHECK_EQ(reg16_write_verify(&bus, &clk, GAUGE_ADDR, 0x1F, 0xCAFE, 3, 1), -EIO);

    g.bus_down = true;
    CHECK_EQ(reg16_write_verify(&bus, &clk, GAUGE_ADDR, 0x1F, 0xCAFE, 3, 1), -EIO);
    CHECK_EQ(reg16_write_verify(&bus, &clk, GAUGE_ADDR, 0x1F, 0xCAFE, 0, 1), -EINVAL);
}

/* -------------------------------------------------- mailbox controller fake */

#define PD_ADDR    0x2C
#define CMD_REG    0x08
#define DATA_REG   0x09
#define TARGET     0x5A
#define REJECTED   "NAK?" /* made-up "unknown command" code for the fake */

typedef struct {
    uint8_t cmd[4];
    uint8_t data[MAILBOX_MAX_DATA];
    uint8_t data_len;
    int busy_polls;
    int busy_left;
    bool never_complete;
    bool target_nak;
    uint8_t target_regs[256];
    int commands_run;
} fake_pd_t;

static void pd_execute(fake_pd_t *pd)
{
    pd->commands_run++;
    if (memcmp(pd->cmd, "TNrd", 4) == 0) {
        uint8_t target = pd->data[0], reg = pd->data[1], n = pd->data[2];
        if (target != TARGET || pd->target_nak) {
            pd->data[0] = 0x02;
        } else {
            pd->data[0] = 0x00;
            memcpy(&pd->data[1], &pd->target_regs[reg], n);
        }
        memset(pd->cmd, 0, 4);
    } else if (memcmp(pd->cmd, "TNwr", 4) == 0) {
        uint8_t target = pd->data[0], n = pd->data[1], reg = pd->data[2];
        if (target != TARGET || pd->target_nak) {
            pd->data[0] = 0x02;
        } else {
            memcpy(&pd->target_regs[reg], &pd->data[3], (size_t)(n - 1));
            pd->data[0] = 0x00;
        }
        memset(pd->cmd, 0, 4);
    } else if (memcmp(pd->cmd, "PING", 4) == 0) {
        memset(pd->cmd, 0, 4);
    } else {
        memcpy(pd->cmd, REJECTED, 4);
    }
}

static int pd_write(void *ctx, uint8_t addr, const uint8_t *buf, size_t len)
{
    fake_pd_t *pd = ctx;
    if (addr != PD_ADDR || len < 2 || buf[1] != len - 2) {
        return -EIO;
    }
    if (buf[0] == CMD_REG && len == 6) {
        memcpy(pd->cmd, &buf[2], 4);
        pd->busy_left = pd->busy_polls;
        return 0;
    }
    if (buf[0] == DATA_REG) {
        memcpy(pd->data, &buf[2], len - 2);
        pd->data_len = (uint8_t)(len - 2);
        return 0;
    }
    return -EIO;
}

static int pd_write_read(void *ctx, uint8_t addr, const uint8_t *tx, size_t tx_len, uint8_t *rx,
                         size_t rx_len)
{
    static const uint8_t zero[4] = { 0 };
    fake_pd_t *pd = ctx;
    if (addr != PD_ADDR || tx_len != 1 || rx_len < 1) {
        return -EIO;
    }
    if (tx[0] == CMD_REG) {
        bool pending = memcmp(pd->cmd, zero, 4) != 0 && memcmp(pd->cmd, REJECTED, 4) != 0;
        if (pending && !pd->never_complete) {
            if (pd->busy_left > 0) {
                pd->busy_left--;
            } else {
                pd_execute(pd);
            }
        }
        rx[0] = 4;
        memcpy(&rx[1], pd->cmd, PH_MIN(rx_len - 1, 4u));
        return 0;
    }
    if (tx[0] == DATA_REG) {
        rx[0] = MAILBOX_MAX_DATA;
        memcpy(&rx[1], pd->data, rx_len - 1);
        return 0;
    }
    return -EIO;
}

typedef struct {
    fake_pd_t pd;
    fake_clock_t c;
    bus_t bus;
    ph_clock_t clk;
    mailbox_t mb;
    mailbox_tunnel_t tun;
} pd_fixture_t;

static void pd_setup(pd_fixture_t *f)
{
    memset(f, 0, sizeof(*f));
    f->bus = (bus_t){ pd_write, pd_write_read, &f->pd };
    f->clk = (ph_clock_t){ clk_now, clk_sleep, &f->c };
    f->mb = (mailbox_t){
        .bus = &f->bus,
        .clk = &f->clk,
        .addr = PD_ADDR,
        .cmd_reg = CMD_REG,
        .data_reg = DATA_REG,
        .rejected_code = { 'N', 'A', 'K', '?' },
        .poll_interval_ms = 10,
        .timeout_ms = 100,
    };
    f->tun = (mailbox_tunnel_t){
        .mb = &f->mb,
        .read_cmd = { 'T', 'N', 'r', 'd' },
        .write_cmd = { 'T', 'N', 'w', 'r' },
        .target_addr = TARGET,
    };
}

static void test_mailbox_exec_polls_until_done(void)
{
    static pd_fixture_t f;
    pd_setup(&f);
    f.pd.busy_polls = 3;
    CHECK_EQ(mailbox_exec(&f.mb, "PING", NULL, 0, NULL, 0), 0);
    CHECK_EQ(f.pd.commands_run, 1);
    CHECK_EQ(f.c.now, 30); /* three busy polls, 10 ms apart */
}

static void test_mailbox_rejected_and_timeout(void)
{
    static pd_fixture_t f;
    pd_setup(&f);
    CHECK_EQ(mailbox_exec(&f.mb, "XXXX", NULL, 0, NULL, 0), -EINVAL);

    pd_setup(&f);
    f.pd.never_complete = true;
    CHECK_EQ(mailbox_exec(&f.mb, "PING", NULL, 0, NULL, 0), -ETIMEDOUT);
    CHECK(f.c.now >= 100);
}

typedef struct {
    int depth;     /* current nesting */
    int max_depth;
    int locks;
    int bad_unlocks;
} fake_lock_t;

static void lk_lock(void *c)
{
    fake_lock_t *l = c;
    l->locks++;
    if (++l->depth > l->max_depth) {
        l->max_depth = l->depth;
    }
}

static void lk_unlock(void *c)
{
    fake_lock_t *l = c;
    if (--l->depth < 0) {
        l->bad_unlocks++;
    }
}

static void test_mailbox_holds_lock_for_whole_command(void)
{
    static pd_fixture_t f;
    fake_lock_t l = { 0 };

    /* success, rejected and timeout paths must all release the lock once */
    pd_setup(&f);
    f.mb.lock = lk_lock;
    f.mb.unlock = lk_unlock;
    f.mb.lock_ctx = &l;
    f.pd.busy_polls = 2;
    CHECK_EQ(mailbox_exec(&f.mb, "PING", NULL, 0, NULL, 0), 0);
    CHECK_EQ(mailbox_exec(&f.mb, "XXXX", NULL, 0, NULL, 0), -EINVAL);
    f.pd.never_complete = true;
    CHECK_EQ(mailbox_exec(&f.mb, "PING", NULL, 0, NULL, 0), -ETIMEDOUT);

    CHECK_EQ(l.locks, 3); /* one lock per command, not per transfer */
    CHECK_EQ(l.depth, 0);
    CHECK_EQ(l.max_depth, 1);
    CHECK_EQ(l.bad_unlocks, 0);
}

static void test_tunnel_round_trip(void)
{
    static pd_fixture_t f;
    pd_setup(&f);
    f.pd.busy_polls = 1;

    const uint8_t cfg[3] = { 0x11, 0x22, 0x33 };
    CHECK_EQ(tunnel_write(&f.tun, 0x10, cfg, sizeof(cfg)), 0);
    CHECK_EQ(f.pd.target_regs[0x12], 0x33);

    uint8_t back[3] = { 0 };
    CHECK_EQ(tunnel_read(&f.tun, 0x10, back, sizeof(back)), 0);
    CHECK(memcmp(back, cfg, 3) == 0);
}

static void test_tunnel_target_nak(void)
{
    static pd_fixture_t f;
    uint8_t b = 0;
    pd_setup(&f);
    f.pd.target_nak = true;
    CHECK_EQ(tunnel_read(&f.tun, 0x00, &b, 1), -EIO);
    CHECK_EQ(tunnel_write(&f.tun, 0x00, &b, 1), -EIO);
    CHECK_EQ(tunnel_read(&f.tun, 0x00, &b, 0), -EINVAL);
}

void suite_drivers(void)
{
    printf("drivers\n");
    RUN_TEST(test_write_verify_paths);
    RUN_TEST(test_mailbox_exec_polls_until_done);
    RUN_TEST(test_mailbox_rejected_and_timeout);
    RUN_TEST(test_mailbox_holds_lock_for_whole_command);
    RUN_TEST(test_tunnel_round_trip);
    RUN_TEST(test_tunnel_target_nak);
}

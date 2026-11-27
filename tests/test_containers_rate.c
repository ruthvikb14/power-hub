/* SPDX-License-Identifier: MIT */
#include "crc32.h"
#include "moving_avg.h"
#include "rate_estimator.h"
#include "ring_log.h"
#include "test.h"
#include "tick_sched.h"

typedef struct {
    uint8_t reason;
    uint16_t value;
} log_rec_t;

static void test_ring_log_overwrites_oldest(void)
{
    log_rec_t storage[4];
    ring_log_t rl;
    log_rec_t out;
    ring_log_init(&rl, storage, sizeof(log_rec_t), 4);

    CHECK(!ring_log_get(&rl, 0, &out));
    for (uint16_t i = 1; i <= 6; i++) {
        log_rec_t rec = { (uint8_t)(i % 3), i };
        ring_log_push(&rl, &rec);
    }
    CHECK_EQ(ring_log_count(&rl), 4);
    CHECK_EQ(rl.overwritten, 2);
    CHECK(ring_log_get(&rl, 0, &out));
    CHECK_EQ(out.value, 3); /* 1 and 2 overwritten */
    CHECK(ring_log_get(&rl, 3, &out));
    CHECK_EQ(out.value, 6);
    CHECK(!ring_log_get(&rl, 4, &out));
}

static void test_ring_log_zero_capacity_is_safe(void)
{
    log_rec_t dummy;
    ring_log_t rl;
    log_rec_t rec = { 1, 1 };
    ring_log_init(&rl, &dummy, sizeof(log_rec_t), 0);
    ring_log_push(&rl, &rec); /* used to divide by zero */
    CHECK_EQ(ring_log_count(&rl), 0);
    CHECK_EQ(rl.overwritten, 1);
    CHECK(!ring_log_get(&rl, 0, &dummy));
}

static void test_moving_avg_rounding_and_stuck(void)
{
    moving_avg_t m;
    CHECK_EQ(mavg_init(&m, 0), -EINVAL);
    CHECK_EQ(mavg_init(&m, 4), 0);
    CHECK_EQ(mavg_mean(&m), 0);

    mavg_push(&m, 1);
    mavg_push(&m, 2);
    CHECK_EQ(mavg_mean(&m), 2); /* 1.5 -> 2 */
    mavg_init(&m, 2);
    mavg_push(&m, -1);
    mavg_push(&m, -2);
    CHECK_EQ(mavg_mean(&m), -2); /* -1.5 -> -2 */

    mavg_init(&m, 3);
    mavg_push(&m, -150);
    mavg_push(&m, -150);
    CHECK(!mavg_is_stuck(&m)); /* not full yet */
    mavg_push(&m, -150);
    CHECK(mavg_is_stuck(&m));
    mavg_push(&m, -149);
    CHECK(!mavg_is_stuck(&m));
}

static void test_crc32_reference_vector(void)
{
    CHECK_EQ(crc32_compute("123456789", 9), (long)0xCBF43926u);
    /* incremental == one-shot */
    uint32_t c = crc32_update(0, "1234", 4);
    c = crc32_update(c, "56789", 5);
    CHECK_EQ(c, (long)0xCBF43926u);
}

static int g_fast, g_slow;
static void on_fast(void *a) { (void)a; g_fast++; }
static void on_slow(void *a) { (void)a; g_slow++; }

static void test_tick_sched_multi_rate(void)
{
    tick_job_t jobs[] = {
        { 1000, on_fast, NULL, 0 },
        { 5000, on_slow, NULL, 0 },
    };
    g_fast = g_slow = 0;
    for (int i = 0; i < 10; i++) {
        tick_sched_advance(jobs, 2, 1000);
    }
    CHECK_EQ(g_fast, 10);
    CHECK_EQ(g_slow, 2);
    tick_sched_advance(jobs, 2, 3500); /* late wake-up */
    CHECK_EQ(g_fast, 13);
    CHECK_EQ(g_slow, 2);
}

static void test_rpm_conversion(void)
{
    CHECK_EQ(rate_rpm_from_pulses(0, 1000, 28), 0);
    CHECK_EQ(rate_rpm_from_pulses(28, 1000, 28), 60);    /* 1 rev/s */
    CHECK_EQ(rate_rpm_from_pulses(140, 2000, 28), 150);
    CHECK_EQ(rate_rpm_from_pulses(1, 1000, 0), 0);
    CHECK_EQ(rate_rpm_from_pulses(0xFFFFFFFFu, 1, 1), UINT16_MAX);
}

static void test_rate_filter_rejects_spikes(void)
{
    rate_filter_t f;
    rate_filter_init(&f, 40, 3);
    CHECK_EQ(rate_filter_apply(&f, 30), 30);
    CHECK_EQ(rate_filter_apply(&f, 60), 60);
    CHECK_EQ(rate_filter_apply(&f, 900), 60); /* EMI burst */
    CHECK_EQ(rate_filter_apply(&f, 70), 70);
    /* a genuine fast change is accepted once it repeats */
    CHECK_EQ(rate_filter_apply(&f, 200), 70);
    CHECK_EQ(rate_filter_apply(&f, 210), 70);
    CHECK_EQ(rate_filter_apply(&f, 205), 205);
    /* a stop is never delayed: stale high rpm would fake an available source */
    CHECK_EQ(rate_filter_apply(&f, 0), 0);
}

void suite_containers(void)
{
    printf("containers\n");
    RUN_TEST(test_ring_log_overwrites_oldest);
    RUN_TEST(test_ring_log_zero_capacity_is_safe);
    RUN_TEST(test_moving_avg_rounding_and_stuck);
    RUN_TEST(test_crc32_reference_vector);
    RUN_TEST(test_tick_sched_multi_rate);
}

void suite_rate(void)
{
    printf("rate_estimator\n");
    RUN_TEST(test_rpm_conversion);
    RUN_TEST(test_rate_filter_rejects_spikes);
}

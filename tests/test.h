/*
 * SPDX-License-Identifier: MIT
 *
 * Dependency-free micro test harness.
 */
#ifndef TEST_H
#define TEST_H

#include <stdio.h>

extern int g_test_checks;
extern int g_test_failures;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        g_test_checks++;                                                                 \
        if (!(cond)) {                                                                   \
            g_test_failures++;                                                           \
            printf("    FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
        }                                                                                \
    } while (0)

#define CHECK_EQ(actual, expected)                                                       \
    do {                                                                                 \
        long a_ = (long)(actual);                                                        \
        long e_ = (long)(expected);                                                      \
        g_test_checks++;                                                                 \
        if (a_ != e_) {                                                                  \
            g_test_failures++;                                                           \
            printf("    FAIL %s:%d: %s == %s (got %ld, expected %ld)\n", __FILE__,       \
                   __LINE__, #actual, #expected, a_, e_);                                \
        }                                                                                \
    } while (0)

#define RUN_TEST(fn)                                                                     \
    do {                                                                                 \
        printf("  %s\n", #fn);                                                           \
        fn();                                                                            \
    } while (0)

/* suites */
void suite_power_policy(void);
void suite_charge_arbiter(void);
void suite_brownout(void);
void suite_level_alerts(void);
void suite_fault_reporter(void);
void suite_containers(void);
void suite_settings(void);
void suite_drivers(void);
void suite_rate(void);

#endif /* TEST_H */

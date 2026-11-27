/* SPDX-License-Identifier: MIT */
#include "test.h"

int g_test_checks;
int g_test_failures;

int main(void)
{
    static void (*const suites[])(void) = {
        suite_power_policy, suite_charge_arbiter, suite_brownout,
        suite_level_alerts, suite_fault_reporter, suite_containers,
        suite_settings,     suite_drivers,        suite_rate,
    };

    for (size_t i = 0; i < sizeof(suites) / sizeof(suites[0]); i++) {
        suites[i]();
    }
    printf("\n%d checks, %d failures\n", g_test_checks, g_test_failures);
    return g_test_failures ? 1 : 0;
}

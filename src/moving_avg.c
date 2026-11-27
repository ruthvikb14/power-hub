/* SPDX-License-Identifier: MIT */
#include "moving_avg.h"

int mavg_init(moving_avg_t *m, uint8_t window)
{
    if (window == 0 || window > MAVG_MAX_WINDOW) {
        return -EINVAL;
    }
    *m = (moving_avg_t){ 0 };
    m->window = window;
    return 0;
}

void mavg_push(moving_avg_t *m, int16_t sample)
{
    m->samples[m->next] = sample;
    m->next = (uint8_t)((m->next + 1u) % m->window);
    if (m->count < m->window) {
        m->count++;
    }
}

int16_t mavg_mean(const moving_avg_t *m)
{
    if (m->count == 0) {
        return 0;
    }
    int32_t sum = 0; /* 16 x int16 cannot overflow int32 */
    for (uint8_t i = 0; i < m->count; i++) {
        sum += m->samples[i];
    }
    const int32_t half = m->count / 2;
    return (int16_t)((sum + (sum < 0 ? -half : half)) / m->count);
}

bool mavg_is_stuck(const moving_avg_t *m)
{
    if (m->count < m->window) {
        return false;
    }
    for (uint8_t i = 1; i < m->count; i++) {
        if (m->samples[i] != m->samples[0]) {
            return false;
        }
    }
    return true;
}

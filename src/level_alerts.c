/* SPDX-License-Identifier: MIT */
#include "level_alerts.h"

/* bits [from, count) */
static uint16_t mask_from(size_t from, size_t count)
{
    uint16_t all = (uint16_t)((1u << count) - 1u);
    uint16_t below = (uint16_t)((1u << from) - 1u);
    return (uint16_t)(all & ~below);
}

/* bits [0, to] */
static uint16_t mask_upto(size_t to)
{
    return (uint16_t)((1u << (to + 1u)) - 1u);
}

int level_alerts_init(level_alerts_t *la, const uint8_t *thresholds, size_t count, uint8_t hysteresis)
{
    if (count == 0 || count > LEVEL_ALERTS_MAX) {
        return -EINVAL;
    }
    for (size_t i = 1; i < count; i++) {
        if (thresholds[i] >= thresholds[i - 1]) {
            return -EINVAL;
        }
    }
    la->thresholds = thresholds;
    la->count = count;
    la->hysteresis = hysteresis;
    la->fired_mask = 0;
    la->enabled = true;
    return 0;
}

void level_alerts_enable(level_alerts_t *la, bool enable)
{
    la->enabled = enable;
}

int level_alerts_update(level_alerts_t *la, uint8_t level)
{
    if (!la->enabled) {
        return -1;
    }

    /* re-arm: the shallowest threshold we climbed back above, and everything deeper */
    for (size_t i = 0; i < la->count; i++) {
        bool fired = (la->fired_mask >> i) & 1u;
        if (fired && (unsigned)level > (unsigned)la->thresholds[i] + la->hysteresis) {
            la->fired_mask &= (uint16_t)~mask_from(i, la->count);
            break;
        }
    }

    /* fire: deepest threshold currently crossed, if not already latched */
    for (size_t i = la->count; i-- > 0;) {
        if (level <= la->thresholds[i]) {
            if ((la->fired_mask >> i) & 1u) {
                return -1;
            }
            la->fired_mask |= mask_upto(i);
            return (int)i;
        }
    }
    return -1;
}

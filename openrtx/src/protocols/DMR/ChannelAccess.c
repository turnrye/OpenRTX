/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/ChannelAccess.h"

/*
 * The timers, ETSI TS 102 361-1 annex F (page 163), in
 * milliseconds. T_IdleSrch is the designer's choice up to 540 ms; the longest
 * is taken, for the channel to be seen idle where it can be. T_Holdoff is
 * drawn evenly from 0 to its recommended maximum for CSBK answers that are
 * not time critical, 1 s. The give-up time is the designer's: clause 5.2.2.3
 * allows "counters or timers to limit how long an MS will attempt".
 */
#define DMR_T_IDLE_SEARCH 540
#define DMR_T_HOLDOFF_MAX 1000
#define DMR_ACCESS_GIVE_UP 3000

/*
 * A seed of zero would leave the generator stuck at zero: this one, the golden
 * ratio, stands in for it.
 */
#define DMR_RANDOM_SEED 0x9E3779B9u

/**
 * Draw a holdoff, with a 32-bit xorshift generator: a fair spread is all a
 * holdoff needs.
 */
static long long drawHoldoff(struct dmrPoliteAccess *access)
{
    uint32_t x = access->random;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    access->random = x;

    return x % (DMR_T_HOLDOFF_MAX + 1);
}

void dmrPolite_start(struct dmrPoliteAccess *access, const long long now,
                     const uint32_t seed)
{
    access->searchStart = now;
    access->holdoffEnd = now;
    access->deadline = now + DMR_ACCESS_GIVE_UP;
    access->random = (seed != 0) ? seed : DMR_RANDOM_SEED;
}

enum dmrPoliteStep dmrPolite_step(struct dmrPoliteAccess *access,
                                  const bool idle, const long long now)
{
    if (now >= access->deadline)
        return DMR_POLITE_GIVE_UP;

    if (now < access->holdoffEnd)
        return DMR_POLITE_WAIT;

    if (idle)
        return DMR_POLITE_SEND;

    /* Busy for the whole idle search: hold off, then search again. */
    if ((now - access->searchStart) >= DMR_T_IDLE_SEARCH) {
        access->holdoffEnd = now + drawHoldoff(access);
        access->searchStart = access->holdoffEnd;
    }

    return DMR_POLITE_WAIT;
}

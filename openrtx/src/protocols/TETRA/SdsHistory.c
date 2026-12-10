/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/TETRA/SdsHistory.h"

void tetraSdsHistory_reset(struct tetraSdsHistory *history)
{
    history->valid = false;
}

bool tetraSdsHistory_repeated(struct tetraSdsHistory *history,
                              const uint32_t src, const uint8_t ref)
{
    if (history->valid && (history->src == src) && (history->ref == ref))
        return true;

    history->src = src;
    history->ref = ref;
    history->valid = true;
    return false;
}

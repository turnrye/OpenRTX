/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/ChannelPlan.hpp"
#include <cerrno>
#include <cstring>

using namespace P25;

ChannelPlan::ChannelPlan()
{
    reset();
}

ChannelPlan::~ChannelPlan()
{
}

void ChannelPlan::reset()
{
    memset(entries.data(), 0, sizeof(entries));
}

void ChannelPlan::update(const Tsbk::Identifier &id)
{
    Entry &e = entries[id.iden % IDENTIFIERS];
    e.base = id.base;
    e.txOffset = id.txOffset;
    e.spacing = id.spacing;
    e.tdma = id.tdma;
    e.valid = true;
}

int ChannelPlan::frequency(const uint16_t channel, freq_t &rx, freq_t &tx) const
{
    const Entry &e = entries[iden(channel)];
    if (e.valid == false)
        return -ENOENT;
    if (e.tdma)
        return -ENOTSUP;

    // A base near the top of the 32 bits overflows: compute in 64 bits
    const int64_t number = channel & NUMBER_MASK;
    const int64_t down = static_cast<int64_t>(e.base) + (number * e.spacing);
    const int64_t up = down + e.txOffset;
    if ((down <= 0) || (down > UINT32_MAX) || (up <= 0) || (up > UINT32_MAX))
        return -ERANGE;

    rx = static_cast<freq_t>(down);
    tx = static_cast<freq_t>(up);
    return 0;
}

bool ChannelPlan::known(const uint8_t iden) const
{
    return entries[iden % IDENTIFIERS].valid;
}

size_t ChannelPlan::count() const
{
    size_t n = 0;
    for (const Entry &e : entries)
        n += e.valid ? 1 : 0;

    return n;
}

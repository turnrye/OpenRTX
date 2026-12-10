/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cstring>

#include "TetraRecords.hpp"

constexpr uint32_t TetraRecords::LEAD_SLOTS;
constexpr size_t TetraRecords::BURST_HEADER;
constexpr size_t TetraRecords::TICK_SIZE;

TetraRecords::TetraRecords(const char *path) :
    file(nullptr), path(path), tick(0)
{
}

TetraRecords::~TetraRecords()
{
    if (file != nullptr)
        fclose(file);
}

bool TetraRecords::read(std::vector<Burst> &bursts)
{
    uint8_t chunk[4096];

    if (file == nullptr) {
        file = fopen(path, "rb");
        if (file == nullptr)
            return true;
    }

    size_t got;
    clearerr(file);
    while ((got = fread(chunk, 1, sizeof(chunk), file)) > 0)
        pending.insert(pending.end(), chunk, chunk + got);

    size_t at = 0;
    bool good = true;
    while ((pending.size() - at) >= TICK_SIZE) {
        const uint8_t *p = &pending[at];
        if (memcmp(p, "TUT1", 4) == 0) {
            memcpy(&tick, p + 4, sizeof(tick));
            at += TICK_SIZE;
            continue;
        }

        if (memcmp(p, "TUB1", 4) != 0) {
            good = false;
            at = pending.size();
            break;
        }

        if ((pending.size() - at) < BURST_HEADER)
            break;

        uint32_t samples;
        memcpy(&samples, p + 16, sizeof(samples));
        const size_t size = BURST_HEADER + (samples * 2 * sizeof(int16_t));
        if ((pending.size() - at) < size)
            break;

        Burst burst;
        memcpy(&burst.start, p + 4, sizeof(burst.start));
        memcpy(&burst.frequency, p + 8, sizeof(burst.frequency));
        burst.mn = p[12];
        burst.fn = p[13];
        burst.tn = p[14];
        burst.kind = p[15];
        burst.hertz.resize(samples);
        burst.amplitude.resize(samples);
        for (size_t i = 0; i < samples; i++) {
            int16_t pair[2];
            memcpy(pair, p + BURST_HEADER + (i * sizeof(pair)), sizeof(pair));
            burst.hertz[i] = pair[0];
            burst.amplitude[i] = pair[1];
        }

        bursts.push_back(burst);
        at += size;
    }

    pending.erase(pending.begin(), pending.begin() + at);
    return good;
}

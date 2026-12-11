/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/MlseDetector.hpp"
#include <cstring>

using namespace Modem;

constexpr size_t MlseDetector::PATTERNS;
constexpr size_t MlseDetector::OBSERVATIONS;
constexpr size_t MlseDetector::TABLE_SIZE;
constexpr size_t MlseDetector::LATENCY;
constexpr uint32_t MlseDetector::RESIDUAL_GOOD;
constexpr size_t MlseDetector::STATES;
constexpr unsigned MlseDetector::DEPTH;
constexpr unsigned MlseDetector::SPAN;
constexpr size_t MlseDetector::WINDOW;
constexpr size_t MlseDetector::OBS_WINDOW;
constexpr unsigned MlseDetector::METRIC_SHIFT;
constexpr unsigned MlseDetector::AVG_SHIFT;
constexpr unsigned MlseDetector::ADAPT_SHIFT;
constexpr int32_t MlseDetector::SOFT_SCALE;

/* Bits of each symbol index: the first is the sign, the second the size */
static constexpr uint8_t FIRST_BIT[4] = { 1, 1, 0, 0 };
static constexpr uint8_t SECOND_BIT[4] = { 1, 0, 0, 1 };

/* Soft bits below this do not move the table */
static constexpr int8_t ADAPT_MIN_SOFT = 48;

static void opsReset(void *ctx)
{
    static_cast<MlseDetector *>(ctx)->reset();
}

static void opsReload(void *ctx)
{
    static_cast<MlseDetector *>(ctx)->reload();
}

static bool opsStep(void *ctx, int16_t first, int16_t second,
                    struct mlseSymbol *out)
{
    return static_cast<MlseDetector *>(ctx)->step(first, second, *out);
}

const struct seqdet_ops MlseDetector::OPS = {
    opsReset,  // reset
    opsReload, // reload
    opsStep,   // step
};

MlseDetector::MlseDetector() :
    calibration(nullptr), count(0), residualAvg(0), outPattern(0), adapt(true)
{
}

MlseDetector::~MlseDetector()
{
}

void MlseDetector::init(const int16_t *calibration)
{
    this->calibration = calibration;
    table = std::make_unique<int16_t[]>(TABLE_SIZE);
    reload();
    reset();
}

void MlseDetector::terminate()
{
    table.reset();
}

void MlseDetector::reset()
{
    cost.fill(0);
    path.fill(0);
    obs.fill(0);
    decided.fill(0);
    count = 0;
    residualAvg = RESIDUAL_GOOD << AVG_SHIFT;
    outPattern = 0;
}

void MlseDetector::reload()
{
    memcpy(table.get(), calibration, TABLE_SIZE * sizeof(int16_t));
}

void MlseDetector::setAdaptation(const bool enable)
{
    adapt = enable;
}

bool MlseDetector::step(const int16_t first, const int16_t second,
                        struct mlseSymbol &out)
{
    obs[2 * (count % OBS_WINDOW)] = first;
    obs[2 * (count % OBS_WINDOW) + 1] = second;

    /*
     * The new symbol completes the pattern around the symbol SPAN back:
     * score that one's observations on every branch.
     */
    const int16_t *o = &obs[2 * ((count - SPAN) % OBS_WINDOW)];
    std::array<uint32_t, STATES> newCost;
    std::array<uint64_t, STATES> newPath;
    uint32_t best = UINT32_MAX;
    size_t bestState = 0;

    for (size_t state = 0; state < STATES; state++) {
        /* state = (symbol before) * 4 + new symbol */
        uint32_t minCost = UINT32_MAX;
        size_t minPrev = 0;
        for (size_t older = 0; older < 4; older++) {
            size_t prev = (older << 2) | (state >> 2);
            size_t pattern = ((path[prev] & 0xFF) << 2) | (state & 3);
            uint32_t c = cost[prev] + metric(&table[2 * pattern], o[0], o[1]);
            if (c < minCost) {
                minCost = c;
                minPrev = prev;
            }
        }
        newCost[state] = minCost;
        newPath[state] = (path[minPrev] << 2) | (state & 3);
        if (minCost < best) {
            best = minCost;
            bestState = state;
        }
    }

    for (size_t state = 0; state < STATES; state++)
        cost[state] = newCost[state] - best;
    path = newPath;

    decided[count % WINDOW] = (path[bestState] >> (2 * DEPTH)) & 3;
    count++;
    if (count <= LATENCY)
        return false;

    softOutput(out);
    return true;
}

void MlseDetector::softOutput(struct mlseSymbol &out)
{
    /* Index of the newest decided symbol, and of the one to output */
    const uint32_t newest = count - 1;
    const uint32_t n = newest - 2 * SPAN;
    const uint8_t mine = decided[n % WINDOW];

    /* The nine decided symbols around it, oldest in the top bits */
    uint32_t run = 0;
    for (uint32_t i = n - 2 * SPAN; i <= n + 2 * SPAN; i++)
        run = (run << 2) | decided[i % WINDOW];

    uint32_t delta[4] = { 0, 0, 0, 0 };
    for (unsigned j = 0; j <= 2 * SPAN; j++) {
        /* Observation n - SPAN + j: the symbol is 2 j bits up its pattern */
        uint32_t pattern = (run >> (2 * (2 * SPAN - j))) & (PATTERNS - 1);
        uint32_t i = n - SPAN + j - DEPTH;
        const int16_t *o = &obs[2 * (i % OBS_WINDOW)];
        unsigned shift = 2 * j;
        uint32_t current = metric(&table[2 * pattern], o[0], o[1]);

        for (uint32_t alt = 0; alt < 4; alt++) {
            uint32_t p = (pattern & ~(3u << shift)) | (alt << shift);
            delta[alt] += metric(&table[2 * p], o[0], o[1]);
        }

        if (j == SPAN) {
            int16_t *t = &table[2 * pattern];
            out.error[0] = static_cast<int16_t>(o[0] - t[0]);
            out.error[1] = static_cast<int16_t>(o[1] - t[1]);
            out.residual = current;
            outPattern = static_cast<uint16_t>(pattern);
        }
    }

    /* Soft bits: how much worse the best sequence with the other bit is */
    uint32_t variance = (residualAvg >> AVG_SHIFT) + 1;
    const uint8_t *bits[2] = { FIRST_BIT, SECOND_BIT };
    for (unsigned b = 0; b < 2; b++) {
        uint32_t other = UINT32_MAX;
        for (uint32_t alt = 0; alt < 4; alt++) {
            if ((bits[b][alt] != bits[b][mine]) && (delta[alt] < other))
                other = delta[alt];
        }
        int32_t gap = (other > delta[mine]) ? (other - delta[mine]) : 0;
        int32_t soft = static_cast<int32_t>(
            (static_cast<int64_t>(gap) * SOFT_SCALE) / variance);
        if (soft > 127)
            soft = 127;
        out.soft[b] = static_cast<int8_t>(bits[b][mine] ? soft : -soft);
    }
    out.symbol = mine;

    residualAvg += out.residual - (residualAvg >> AVG_SHIFT);

    /* Move the pattern's entry towards what was seen, when sure of it */
    bool sure =
        (out.soft[0] >= ADAPT_MIN_SOFT || out.soft[0] <= -ADAPT_MIN_SOFT)
        && (out.soft[1] >= ADAPT_MIN_SOFT || out.soft[1] <= -ADAPT_MIN_SOFT);
    if (adapt && sure) {
        int16_t *t = &table[2 * outPattern];
        t[0] = static_cast<int16_t>(t[0] + (out.error[0] >> ADAPT_SHIFT));
        t[1] = static_cast<int16_t>(t[1] + (out.error[1] >> ADAPT_SHIFT));
    }
}

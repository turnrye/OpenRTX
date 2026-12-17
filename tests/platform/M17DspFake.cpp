/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "M17DspFake.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdlib>

#include "core/fir.hpp"
#include "protocols/M17/Constants.hpp"
#include "protocols/M17/DSP.hpp"
#include "protocols/modem/Fsk4.hpp"

using namespace M17;

static constexpr size_t SPS = 24000 / SYMBOL_RATE;
static constexpr int32_t OUTER = M17_MODEM_SOFT_OUTER;
static constexpr int32_t INNER = OUTER / 3;

/* The DSP ends a lock on this many missed syncwords in a row. */
static constexpr uint32_t LOCK_LOSS = 5;

const struct m17modem_ops M17DspFake::RX_OPS = {
    M17DspFake::rxStart, // start
    M17DspFake::rxStop,  // stop
    M17DspFake::receive, // receive
};

const struct symbol_sink_ops M17DspFake::TX_OPS = {
    M17DspFake::txStart, // start
    M17DspFake::write,   // write
    M17DspFake::drain,   // drain
    M17DspFake::txStop,  // stop
};

/* Hard symbol of a soft one, as M17::Demodulator::hardSlice() at OUTER. */
static int8_t hardSymbol(const int32_t soft)
{
    if (soft > (2 * OUTER) / 3)
        return +3;
    if (soft < -(2 * OUTER) / 3)
        return -3;
    return (soft > 0) ? +1 : -1;
}

static std::array<int8_t, SYNCWORD_SYMBOLS> syncSymbols(const syncw_t &sync)
{
    std::array<int8_t, SYNCWORD_SYMBOLS> out;
    for (size_t i = 0; i < sync.size(); i++) {
        auto four = Modem::byteToSymbols(sync[i]);
        std::copy(four.begin(), four.end(), out.begin() + (4 * i));
    }
    return out;
}

/* Symbols of the window at k that differ from a syncword. */
static size_t syncErrors(const std::vector<int8_t> &soft, const size_t k,
                         const syncw_t &sync)
{
    const auto expected = syncSymbols(sync);
    size_t errors = 0;
    for (size_t i = 0; i < SYNCWORD_SYMBOLS; i++) {
        if (hardSymbol(soft[k + i]) != expected[i])
            errors++;
    }
    return errors;
}

/* The syncword at k, exact, or M17_MODEM_SYNC_NONE. */
static uint8_t syncAt(const std::vector<int8_t> &soft, const size_t k)
{
    static const struct {
        const syncw_t *sync;
        uint8_t kind;
    } SYNCS[] = {
        { &LSF_SYNC_WORD, M17_MODEM_SYNC_LSF },
        { &STREAM_SYNC_WORD, M17_MODEM_SYNC_STREAM },
        { &PACKET_SYNC_WORD, M17_MODEM_SYNC_PACKET },
        { &BERT_SYNC_WORD, M17_MODEM_SYNC_BERT },
        { &EOT_SYNC_WORD, M17_MODEM_SYNC_EOT },
    };

    if (k + SYNCWORD_SYMBOLS > soft.size())
        return M17_MODEM_SYNC_NONE;

    for (const auto &s : SYNCS) {
        if (syncErrors(soft, k, *s.sync) == 0)
            return s.kind;
    }
    return M17_MODEM_SYNC_NONE;
}

M17DspFake::M17DspFake(const std::vector<int16_t> &baseband) :
    txLevels(0), writeResult(0), writes(0), drains(0), running(false),
    onAir(false)
{
    // DC removal and the matched filter
    double mean = 0.0;
    for (const int16_t s : baseband)
        mean += s;
    mean /= std::max<size_t>(baseband.size(), 1);

    Fir<float, rrc_taps_24k.size()> rrc(rrc_taps_24k);
    std::vector<float> filtered(baseband.size());
    for (size_t i = 0; i < baseband.size(); i++)
        filtered[i] = rrc(static_cast<float>(baseband[i] - mean));

    // The symbol phase where the eye is widest
    size_t phase = 0;
    double best = -1.0;
    for (size_t p = 0; p < SPS; p++) {
        double sum = 0.0;
        for (size_t i = p; i < filtered.size(); i += SPS)
            sum += std::fabs(filtered[i]);
        if (sum > best) {
            best = sum;
            phase = p;
        }
    }

    // The outer level: half the symbols of a signal are outer
    std::vector<float> mags;
    float peak = 0.0f;
    for (size_t i = phase; i < filtered.size(); i += SPS)
        peak = std::max(peak, std::fabs(filtered[i]));
    for (size_t i = phase; i < filtered.size(); i += SPS) {
        if (std::fabs(filtered[i]) > (0.1f * peak))
            mags.push_back(std::fabs(filtered[i]));
    }
    float outer = 1.0f;
    if (mags.empty() == false) {
        std::sort(mags.begin(), mags.end());
        outer = std::max(mags[(3 * mags.size()) / 4], 1.0f);
    }

    std::vector<int8_t> soft;
    for (size_t i = phase; i < filtered.size(); i += SPS) {
        long v = std::lround((filtered[i] * OUTER) / outer);
        soft.push_back(static_cast<int8_t>(std::max(-127L, std::min(127L, v))));
    }

    frame(soft);
}

void M17DspFake::frame(const std::vector<int8_t> &soft)
{
    bool locked = false;
    uint32_t misses = 0;
    size_t k = 0;

    auto emit = [&](const size_t at, const uint8_t kind, const bool newLock) {
        struct m17ModemFrame f = {};
        f.sync = kind;
        f.newLock = newLock;
        if ((kind == M17_MODEM_SYNC_EOT) || (kind == M17_MODEM_SYNC_LOST)) {
            air.push_back(f);
            return;
        }

        uint32_t distance = 0;
        f.nsym = M17_MODEM_SYMBOLS;
        for (size_t i = 0; i < M17_MODEM_SYMBOLS; i++) {
            const int8_t v = soft[at + SYNCWORD_SYMBOLS + i];
            f.symbols[i] = v;
            distance += std::abs(v - (hardSymbol(v) * INNER));
        }
        f.quality = static_cast<uint8_t>(distance / M17_MODEM_SYMBOLS);

        if (kind == M17_MODEM_SYNC_NONE) {
            const size_t toStream = syncErrors(soft, at, STREAM_SYNC_WORD);
            const size_t toPacket = syncErrors(soft, at, PACKET_SYNC_WORD);
            f.guess = (toPacket < toStream) ? M17_MODEM_SYNC_PACKET :
                                              M17_MODEM_SYNC_STREAM;
        }

        air.push_back(f);
    };

    while ((k + FRAME_SYMBOLS) <= soft.size()) {
        const uint8_t kind = syncAt(soft, k);

        if (locked == false) {
            // A new lock goes out once the next syncword confirms it
            const bool data = (kind != M17_MODEM_SYNC_NONE)
                           && (kind != M17_MODEM_SYNC_EOT);
            const uint8_t next = syncAt(soft, k + FRAME_SYMBOLS);
            if (data && (next != M17_MODEM_SYNC_NONE)) {
                emit(k, kind, true);
                locked = true;
                misses = 0;
                k += FRAME_SYMBOLS;
            } else {
                k += 1;
            }
            continue;
        }

        if (kind == M17_MODEM_SYNC_EOT) {
            emit(k, kind, false);
            locked = false;
            k += SYNCWORD_SYMBOLS;
            continue;
        }

        if (kind == M17_MODEM_SYNC_NONE) {
            misses += 1;
            if (misses == LOCK_LOSS) {
                emit(k, M17_MODEM_SYNC_LOST, false);
                locked = false;
                k += 1;
                continue;
            }
        } else {
            misses = 0;
        }

        emit(k, kind, false);
        k += FRAME_SYMBOLS;
    }
}

int M17DspFake::rxStart(void *priv)
{
    M17DspFake *dsp = static_cast<M17DspFake *>(priv);

    dsp->running = true;
    dsp->onAir = false;
    return 0;
}

void M17DspFake::rxStop(void *priv)
{
    static_cast<M17DspFake *>(priv)->running = false;
}

int M17DspFake::receive(void *priv, struct m17ModemFrame *frame,
                        uint32_t waitMs)
{
    (void)waitMs;
    M17DspFake *dsp = static_cast<M17DspFake *>(priv);

    if (dsp->running == false)
        return -ENODEV;

    if (dsp->frames.empty() == false) {
        *frame = dsp->frames.front();
        dsp->frames.pop_front();
        return 0;
    }

    // The air frames come after the first wait since the start
    if ((dsp->onAir == false) || dsp->air.empty()) {
        dsp->onAir = true;
        return -EAGAIN;
    }

    *frame = dsp->air.front();
    dsp->air.pop_front();
    return 0;
}

int M17DspFake::txStart(void *priv, struct symbolFormat *format)
{
    M17DspFake *dsp = static_cast<M17DspFake *>(priv);

    dsp->txLevels = format->levels;
    format->chunk = FRAME_SYMBOLS;
    dsp->running = true;
    return 0;
}

int M17DspFake::write(void *priv, const uint8_t *bits, size_t count,
                      uint32_t waitMs)
{
    (void)waitMs;
    M17DspFake *dsp = static_cast<M17DspFake *>(priv);

    dsp->writes += 1;
    if (dsp->running == false)
        return -ENODEV;
    if (dsp->writeResult != 0)
        return dsp->writeResult;

    for (size_t i = 0; i < count; i++) {
        if (dsp->txLevels == 4)
            dsp->txSymbols.push_back((bits[i / 4] >> (6 - (2 * (i % 4)))) & 3);
        else
            dsp->txSymbols.push_back((bits[i / 8] >> (7 - (i % 8))) & 1);
    }

    return 0;
}

void M17DspFake::drain(void *priv)
{
    static_cast<M17DspFake *>(priv)->drains += 1;
}

void M17DspFake::txStop(void *priv)
{
    static_cast<M17DspFake *>(priv)->running = false;
}

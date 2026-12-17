/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/SymbolSink.hpp"
#include <algorithm>
#include <cerrno>

using namespace Modem;

// Passed by reference to std::min()
constexpr size_t SymbolSink::MAX_CHUNK;

SymbolSink::SymbolSink(const struct symbol_sink_ops &ops, void *priv,
                       const struct symbolFormat &format) :
    ops(ops), priv(priv), format(format), chunk(MAX_CHUNK), pending(0),
    lastError(0), active(false)
{
}

SymbolSink::~SymbolSink()
{
    stop();
}

bool SymbolSink::start()
{
    if (active)
        return true;

    pending = 0;
    format.chunk = 0;
    lastError = ops.start(priv, &format);
    if (lastError != 0)
        return false;

    chunk = MAX_CHUNK;
    if (format.chunk != 0)
        chunk = std::min<size_t>(format.chunk, MAX_CHUNK);

    active = true;
    return true;
}

void SymbolSink::send(const int8_t symbol)
{
    if (active == false)
        return;

    if (pending == 0)
        bits.fill(0);

    // As Demodulator::symbolBits(): the sign first, then the outer level
    if (format.levels == 4) {
        uint8_t sign = (symbol < 0) ? 2 : 0;
        uint8_t outer = ((symbol == 3) || (symbol == -3)) ? 1 : 0;
        size_t shift = 6 - (2 * (pending % 4));
        bits[pending / 4] |= static_cast<uint8_t>((sign | outer) << shift);
    } else if (symbol < 0) {
        bits[pending / 8] |= static_cast<uint8_t>(0x80 >> (pending % 8));
    }

    pending += 1;
    if (pending == chunk)
        flush();
}

void SymbolSink::stop()
{
    if (active == false)
        return;

    flush();
    if (active)
        ops.drain(priv);

    ops.stop(priv);
    active = false;
}

void SymbolSink::flush()
{
    if ((active == false) || (pending == 0))
        return;

    for (uint32_t waited = 0; waited < SEND_TIMEOUT_MS; waited += RETRY_MS) {
        int ret = ops.write(priv, bits.data(), pending, RETRY_MS);
        if (ret == 0) {
            pending = 0;
            return;
        }

        if (ret != -EAGAIN) {
            fail(ret);
            return;
        }
    }

    fail(-ETIMEDOUT);
}

void SymbolSink::fail(const int err)
{
    lastError = err;
    pending = 0;
    active = false;
    ops.stop(priv);
}

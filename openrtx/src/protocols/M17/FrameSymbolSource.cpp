/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/M17/FrameSymbolSource.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include "protocols/modem/Fsk4.hpp"

using namespace M17;

/// Reliability of a syncword the modem missed and this class supplied.
static constexpr uint8_t SUPPLIED_SYNC = SYMBOL_RELIABLE / 2;

const struct symbol_source_ops FrameSymbolSource::OPS = {
    FrameSymbolSource::start, // start
    FrameSymbolSource::stop,  // stop
    FrameSymbolSource::read,  // read
};

FrameSymbolSource::FrameSymbolSource(const struct m17modem_ops &ops,
                                     void *priv) :
    ops(ops), priv(priv), head(0), count(0), lastData(M17_MODEM_SYNC_NONE),
    pendingFlags(0)
{
}

FrameSymbolSource::~FrameSymbolSource()
{
}

int FrameSymbolSource::start(void *priv, struct symbolFormat *format)
{
    FrameSymbolSource *src = static_cast<FrameSymbolSource *>(priv);

    // The modem runs M17 and nothing else
    if ((format->symbolRate != SYMBOL_RATE) || (format->levels != 4)
        || (format->pulse != SYMBOL_PULSE_RRC))
        return -ENOTSUP;

    int ret = src->ops.start(src->priv);
    if (ret != 0)
        return ret;

    // Frames the modem held before are stale
    struct m17ModemFrame stale;
    while (src->ops.receive(src->priv, &stale, 0) == 0)
        ;

    src->head = 0;
    src->count = 0;
    src->lastData = M17_MODEM_SYNC_NONE;
    src->pendingFlags = 0;

    format->outer = M17_MODEM_SOFT_OUTER;
    format->idleMs = LOCK_TIMEOUT_MS;
    format->trackLevels = false;
    return 0;
}

void FrameSymbolSource::stop(void *priv)
{
    FrameSymbolSource *src = static_cast<FrameSymbolSource *>(priv);

    src->ops.stop(src->priv);
    src->count = 0;
}

int FrameSymbolSource::read(void *priv, struct softSymbol *symbols, size_t max,
                            uint32_t waitMs)
{
    FrameSymbolSource *src = static_cast<FrameSymbolSource *>(priv);

    if (src->count == 0) {
        struct m17ModemFrame frame;
        int ret = src->ops.receive(src->priv, &frame, waitMs);
        if (ret == -EAGAIN)
            return 0;
        if (ret != 0)
            return ret;

        src->head = 0;
        src->expand(frame);
    }

    size_t taken = std::min(max, src->count);
    memcpy(symbols, &src->queue[src->head], taken * sizeof(symbols[0]));
    src->head += taken;
    src->count -= taken;

    return static_cast<int>(taken);
}

void FrameSymbolSource::expand(const struct m17ModemFrame &frame)
{
    // A new lock breaks the stream, and has not shown yet whether it
    // carries a stream or packets
    if (frame.newLock) {
        pendingFlags = SYMBOL_BREAK;
        lastData = M17_MODEM_SYNC_NONE;
    }

    uint8_t sync = frame.sync;
    uint8_t syncReliability = SYMBOL_RELIABLE;
    switch (sync) {
        case M17_MODEM_SYNC_LOST:
            push(0, 0, SYMBOL_EMPTY | SYMBOL_BREAK);
            return;

        case M17_MODEM_SYNC_EOT:
            pushSyncword(EOT_SYNC_WORD, SYMBOL_RELIABLE);
            while (count < FRAME_SYMBOLS)
                push(0, 0, 0);
            return;

        case M17_MODEM_SYNC_NONE:
            sync = missedSync(frame);
            syncReliability = SUPPLIED_SYNC;
            break;

        case M17_MODEM_SYNC_STREAM:
        case M17_MODEM_SYNC_PACKET:
            lastData = sync;
            break;

        case M17_MODEM_SYNC_LSF:
        case M17_MODEM_SYNC_BERT:
            break;

        default:
            pendingFlags = 0;
            return;
    }

    if (frame.nsym != M17_MODEM_SYMBOLS) {
        pendingFlags = 0;
        return;
    }

    static const syncw_t *const syncwords[] = {
        nullptr,           &LSF_SYNC_WORD,  &STREAM_SYNC_WORD,
        &PACKET_SYNC_WORD, &BERT_SYNC_WORD,
    };
    pushSyncword(*syncwords[sync], syncReliability);

    // From the frame's quality: a clean frame is reliable, noise erased
    const uint32_t quality = std::min<uint32_t>(frame.quality,
                                                M17_MODEM_QUALITY_NOISE);
    const uint8_t reliability = static_cast<uint8_t>(
        (SYMBOL_RELIABLE * (M17_MODEM_QUALITY_NOISE - quality))
        / M17_MODEM_QUALITY_NOISE);

    for (size_t i = 0; i < M17_MODEM_SYMBOLS; i++)
        push(frame.symbols[i], reliability, 0);
}

uint8_t FrameSymbolSource::missedSync(const struct m17ModemFrame &frame) const
{
    // The lock's own data syncword, once it showed one; the modem's guess
    // before that (right after the LSF); a stream, the common case, when the
    // modem has none
    if (lastData != M17_MODEM_SYNC_NONE)
        return lastData;
    if (frame.guess != M17_MODEM_SYNC_NONE)
        return frame.guess;

    return M17_MODEM_SYNC_STREAM;
}

void FrameSymbolSource::pushSyncword(const syncw_t &sync,
                                     const uint8_t reliability)
{
    for (const uint8_t byte : sync) {
        for (const int8_t symbol : Modem::byteToSymbols(byte)) {
            int16_t value = (symbol * M17_MODEM_SOFT_OUTER) / 3;
            push(value, reliability, 0);
        }
    }
}

void FrameSymbolSource::push(const int16_t value, const uint8_t reliability,
                             const uint8_t flags)
{
    struct softSymbol &sym = queue[count];

    sym.value = value;
    sym.reliability = reliability;
    sym.flags = flags | pendingFlags;
    pendingFlags = 0;
    count += 1;
}

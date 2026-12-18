/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The DMR baseband of interfaces/dmr.h on a radio's symbol modem
 * (interfaces/symbolmodem.h, symbolModem_get()): a physical layer outside
 * the MCU filters and times the 4FSK symbols, and the receiver here finds
 * the syncs, the bursts and the repeater's timeslots in them, as the
 * software baseband (dmr_soft.cpp) does in its samples. It receives in
 * direct mode and through a repeater; it does not transmit yet, the TDMA
 * timing of a burst against the repeater's being the baseband's: the layer
 * above is told it cannot (DMR_TX_UNABLE).
 *
 * The rtx thread runs it, from dmr_task(): no thread of its own.
 */

#include "interfaces/dmr.h"
#include "interfaces/dmr_codec.h"
#include "interfaces/delays.h"
#include "interfaces/symbolmodem.h"
#include "protocols/DMR/BurstDecoder.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Demodulator.hpp"
#include "hwconfig.h"
#include <array>
#include <cerrno>
#include <memory>

using namespace DMR;

#ifndef CONFIG_BASEBAND_RX_INVERT
#define CONFIG_BASEBAND_RX_INVERT 0
#endif

/* The DMR stream, as a symbol modem picks its physical layer by it: 4FSK
 * at 4800 symbols/s, +-1944 Hz outer deviation, root raised cosine pulses
 * (ETSI TS 102 361-1 10.2), a slot of 144 symbols */
static constexpr uint32_t DMR_DEVIATION = 1944;
static constexpr uint16_t DMR_SLOT_SYMBOLS = 144;

/* Symbols read at once: a slot */
static constexpr size_t READ_SYMBOLS = DMR_SLOT_SYMBOLS;

/* Longest wait for symbols in one dmr_task(), ms: the rtx thread's pace */
static constexpr uint32_t READ_WAIT_MS = 10;

static const struct dmr_rx_ops *rxOps;
static std::unique_ptr<Demodulator> demod;
static std::unique_ptr<struct softSymbol[]> symbols;
static BurstDecoder decoder;
static const struct symbolModem *modem;
static struct symbolFormat format;
static struct dmrConfig config;
static bool sourceRunning;
static bool following;

static bool repeaterMode()
{
    return config.access == DMR_ACCESS_REPEATER;
}

/**
 * End the call being followed, and tell the layer above.
 */
static void endCall(const enum dmrCallEnd reason)
{
    if (following == false)
        return;

    following = false;
    decoder.reset();
    rxOps->ended(reason);
}

/**
 * Hand a received burst up and do what the layer above asks: a voice payload
 * asked for is handed over from the burst's bits.
 */
static void deliver(const struct dmrBurst &burst, const uint8_t *bits)
{
    // A colour code read right but not ours is another channel
    if ((burst.colorCode != DMR_CC_UNKNOWN)
        && (burst.colorCode != config.colorCode))
        return;

    switch (rxOps->burst(&burst)) {
        case DMR_RX_FOLLOW:
            following = true;
            break;

        case DMR_RX_END:
            following = false;
            decoder.reset();
            rxOps->ended(DMR_END_TERMINATOR);
            break;

        case DMR_RX_PLAY: {
            uint8_t payload[VOICE_BYTES];
            getVoice(bits, payload);
            rxOps->voice(payload);
            break;
        }

        case DMR_RX_NONE:
            break;
    }
}

static void handleEvent(const Demodulator::Event &ev)
{
    if (ev.type == Demodulator::Event::LOST) {
        endCall(DMR_END_CARRIER_LOST);
        decoder.reset();
        return;
    }

    uint8_t slot = DMR_SLOT_UNKNOWN;
    if (repeaterMode() && (ev.slot >= 0)) {
        slot = static_cast<uint8_t>(ev.slot + 1);

        // The other timeslot is someone else's
        if (slot != config.timeslot)
            return;
    }

    const enum dmrSyncSource source = repeaterMode() ? DMR_SYNC_BS :
                                                       DMR_SYNC_MS;
    const bool locked = demod->locked() || following;

    std::array<struct dmrBurst, BurstDecoder::MAX_BURSTS> bursts;
    const size_t count = decoder.decode(ev.burst, ev.sync, source, slot, locked,
                                        bursts);
    for (size_t i = 0; i < count; i++)
        deliver(bursts[i], ev.burst);
}

static void applyLink()
{
    demod->setLink(repeaterMode() ? Demodulator::Link::REPEATER :
                                    Demodulator::Link::DIRECT);
}

void dmr_init(const struct dmrConfig *cfg, const struct dmr_rx_ops *ops)
{
    rxOps = ops;
    config = *cfg;
    following = false;
    sourceRunning = false;

    demod = std::make_unique<Demodulator>();
    demod->invertPhase(CONFIG_BASEBAND_RX_INVERT != 0);
    applyLink();
    symbols = std::make_unique<struct softSymbol[]>(READ_SYMBOLS);
    decoder.reset();

    modem = symbolModem_get();
    if (modem == nullptr)
        return;

    format = {};
    format.symbolRate = SYMBOL_RATE;
    format.deviation = DMR_DEVIATION;
    format.frameSymbols = DMR_SLOT_SYMBOLS;
    format.levels = 4;
    format.pulse = SYMBOL_PULSE_RRC;
    sourceRunning = (modem->source->start(modem->sourcePriv, &format) == 0);
}

void dmr_terminate()
{
    if (sourceRunning)
        modem->source->stop(modem->sourcePriv);

    sourceRunning = false;
    following = false;
    demod.reset();
    symbols.reset();
}

void dmr_configure(const struct dmrConfig *cfg)
{
    const bool changed = (cfg->access != config.access)
                      || (cfg->colorCode != config.colorCode)
                      || (cfg->timeslot != config.timeslot);

    config = *cfg;
    if ((changed == false) || (demod == nullptr))
        return;

    endCall(DMR_END_CHANNEL_CHANGED);
    applyLink();
}

void dmr_task()
{
    if ((sourceRunning == false) || (demod == nullptr)) {
        sleepFor(0, READ_WAIT_MS);
        return;
    }

    const int n = modem->source->read(modem->sourcePriv, symbols.get(),
                                      READ_SYMBOLS, READ_WAIT_MS);
    if (n > 0) {
        demod->symbols(symbols.get(), static_cast<size_t>(n), format.outer);

        Demodulator::Event ev;
        while (demod->popEvent(ev))
            handleEvent(ev);
    }

    if (following && rxOps->expired(getTick()))
        endCall(DMR_END_TIMEOUT);
}

void dmr_startTx(const uint8_t *lc, const struct dmr_tx_ops *ops)
{
    (void)lc;
    (void)ops;
}

void dmr_stopTx()
{
}

void dmr_txTask()
{
}

enum dmrTxReadiness dmr_txReadiness()
{
    return DMR_TX_UNABLE;
}

void dmr_startWakeup(const uint8_t *csbk)
{
    (void)csbk;
}

void dmr_sendCsbk(const uint8_t *csbk)
{
    (void)csbk;
}

int dmr_sendData(const struct dmrDataBurst *bursts, const size_t count)
{
    (void)bursts;
    (void)count;
    return -ENOTSUP;
}

bool dmr_txActive()
{
    return false;
}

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
 * direct mode and through a repeater, and transmits in direct mode (see
 * "Transmission" below).
 *
 * The rtx thread runs it, from dmr_task(): no thread of its own.
 */

#include "interfaces/dmr.h"
#include "interfaces/dmr_codec.h"
#include "core/dmr_audio.h"
#include "interfaces/delays.h"
#include "interfaces/radio.h"
#include "dmr_symbols.h"
#include "interfaces/symbolmodem.h"
#include "protocols/DMR/BurstDecoder.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Demodulator.hpp"
#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/Csbk.h"
#include "protocols/DMR/Fec.hpp"
#include "protocols/DMR/VoiceFrame.h"
#include "protocols/DMR/VoiceSequence.h"
#include "hwconfig.h"
#include <algorithm>
#include <cstring>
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

/*
 * Transmission: the bursts of a call or a block of data, a burst every 60 ms
 * (ETSI TS 102 361-1 5.1), carrier between them, written to the modem's sink
 * as it takes them. The rtx thread runs it from dmr_txTask(), the writes not
 * waiting: a 60 ms frame is 288 symbols, the DSP holds 768.
 *
 * Direct mode only for now: the bursts go out on the radio's own timing,
 * and the PA stays keyed through the other slot (carrier), when the
 * modem's sink only takes symbols and carrier. A sink that times the bursts
 * itself (slotTiming(), burst(): the ID-5100's DSP) places each at the
 * next slot of its schedule, on our own timing in direct mode or on the
 * repeater's timeslot as its source receives it, and keys the PA around
 * each; no carrier goes from here. Through a repeater only such a sink can
 * transmit: one heard in the last DOWNLINK_MS is ready, one not heard is
 * woken up first (a CSBK on our own timing, ETSI TS 102 361-1 5.1.3.1).
 */

/* A repeater's downlink is known for this long after its last sync, ms */
static constexpr long long DOWNLINK_MS = 1000;

/* Voice link control headers opening a call, as the HR_C6000 driver sends */
static constexpr uint8_t TX_HEADERS = 3;

/* The embedded link control of a superframe, coded: four fragments */
static constexpr size_t EMBEDDED_LC_BYTES = 4 * EMBEDDED_BYTES;

/* Carrier before the first burst, and after the last: 5 ms each */
static constexpr size_t TX_LEAD_SYMBOLS = 24;
static constexpr size_t TX_TAIL_SYMBOLS = 24;

/**
 * What is being transmitted.
 */
enum class TxJob : uint8_t {
    NONE,
    CSBK,
    WAKEUP,
    DATA,
    VOICE,
};

/* The state of a transmission, on the heap while DMR runs (dmr_init()) */
struct TxState {
    TxJob job;                    ///< NONE when idle
    bool started;                 ///< The sink was started
    bool stopRequested;           ///< End the call at its superframe's end
    bool sequenceOver;            ///< No more bursts
    bool tailQueued;              ///< The carrier after the last burst
    bool pending;                 ///< burst[] waits for room
    bool slotMode;                ///< The sink times the bursts
    size_t carrierLeft;           ///< Carrier symbols to queue first
    size_t next;                  ///< Next burst of a DATA job
    size_t count;                 ///< Bursts of a DATA job
    const struct dmrDataBurst *bursts;
    const struct dmr_tx_ops *ops; ///< Superframes of a VOICE job
    struct dmrTxSequence seq;
    uint8_t lc[LC_BYTES];         ///< Link control of a VOICE job
    uint8_t csbk[INFO_BYTES];     ///< Content of a CSBK or WAKEUP job
    uint8_t embedded[EMBEDDED_LC_BYTES];
    uint8_t burst[BURST_BYTES];
};

static std::unique_ptr<TxState> txp;
static long long downlinkTick; ///< The downlink's last sync, 0: never
static long long downlinkHoldMs = DOWNLINK_MS;
static uint32_t txSent;        ///< Bursts queued, since the boot
static uint32_t txAborted;     ///< Transmissions the sink cut short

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

    // A repeater's downlink: either timeslot's sync keeps it known
    if (repeaterMode() && (ev.sync != SyncKind::NONE))
        downlinkTick = getTick();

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
    downlinkTick = 0;
    sourceRunning = false;

    demod = std::make_unique<Demodulator>();
    demod->invertPhase(CONFIG_BASEBAND_RX_INVERT != 0);
    applyLink();
    symbols = std::make_unique<struct softSymbol[]>(READ_SYMBOLS);
    txp = std::make_unique<TxState>();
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

static void endTx();

void dmr_terminate()
{
    if ((txp != nullptr) && (txp->job != TxJob::NONE))
        endTx();

    if (sourceRunning)
        modem->source->stop(modem->sourcePriv);

    sourceRunning = false;
    following = false;
    demod.reset();
    symbols.reset();
    txp.reset();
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

/**
 * Whether the modem can send a DMR transmission: a sink taking carrier.
 */
static bool txCapable()
{
    return (txp != nullptr) && (modem != nullptr) && (modem->sink != nullptr)
        && ((modem->sink->carrier != nullptr)
            || ((modem->sink->slotTiming != nullptr)
                && (modem->sink->burst != nullptr)));
}

/**
 * Whether the sink can time bursts on a repeater's timeslot.
 */
static bool slotCapable()
{
    return txCapable() && (modem->sink->slotTiming != nullptr)
        && (modem->sink->burst != nullptr);
}

static bool downlinkKnown()
{
    return (downlinkTick != 0) && ((getTick() - downlinkTick) < downlinkHoldMs);
}

/**
 * Build the payload of the next voice burst: three encoded frames from the
 * microphone, silence for any not encoded yet.
 *
 * @param payload: destination, VOICE_BYTES octets.
 */
static void nextVoicePayload(uint8_t *payload)
{
    for (size_t f = 0; f < DMR_BURST_VOICE_FRAMES; f++) {
        uint8_t *frame = &payload[f * DMR_CODEC_FRAME_BYTES];
        if (dmrAudio_popFrame(frame) == false)
            memcpy(frame, DMR_VOICE_SILENCE_FRAME, DMR_CODEC_FRAME_BYTES);
    }
}

/**
 * Build the job's next burst into tx.burst.
 *
 * @return false when the job has no more.
 */
static bool nextBurst()
{
    TxState &tx = *txp;

    switch (tx.job) {
        case TxJob::VOICE: {
            const struct dmrTxBurst next = dmrTx_nextBurst(&tx.seq,
                                                           tx.stopRequested);
            switch (next.type) {
                case DMR_TX_HEADER:
                    return buildDataBurst(DMR_DATA_VOICE_HEADER, tx.lc,
                                          config.colorCode, MS_DATA_SYNC,
                                          tx.burst)
                        == 0;

                case DMR_TX_TERMINATOR:
                    return buildDataBurst(DMR_DATA_TERMINATOR, tx.lc,
                                          config.colorCode, MS_DATA_SYNC,
                                          tx.burst)
                        == 0;

                case DMR_TX_VOICE: {
                    if (next.frame == 0) {
                        uint8_t lc[LC_BYTES] = { 0 };
                        tx.ops->superframe(lc);
                        embeddedLcEncode(lc, tx.embedded);
                    }

                    uint8_t payload[VOICE_BYTES];
                    nextVoicePayload(payload);
                    buildVoiceBurst(tx.burst, next.frame, config.colorCode,
                                    MS_VOICE_SYNC, tx.embedded, payload);
                    return true;
                }

                default:
                    return false;
            }
        }

        case TxJob::DATA: {
            if (tx.next >= tx.count)
                return false;
            const struct dmrDataBurst &b = tx.bursts[tx.next++];
            return buildDataBurst(b.dataType, b.octets, config.colorCode,
                                  MS_DATA_SYNC, tx.burst)
                == 0;
        }

        case TxJob::CSBK:
        case TxJob::WAKEUP:
            if (tx.next++ > 0)
                return false;
            return buildDataBurst(DMR_DATA_CSBK, tx.csbk, config.colorCode,
                                  MS_DATA_SYNC, tx.burst)
                == 0;

        default:
            return false;
    }
}

/**
 * Back to reception: what the receiver queued while transmitting is the
 * transmission's own, dropped.
 */
static void endTx()
{
    TxState &tx = *txp;

    if (tx.started)
        modem->sink->stop(modem->sinkPriv);

    // After a wake-up, look for the repeater's downlink afresh
    if (tx.job == TxJob::WAKEUP)
        downlinkTick = 0;
    tx.job = TxJob::NONE;
    tx.started = false;

    if (sourceRunning && (symbols != nullptr)) {
        for (int i = 0; i < 16; i++) {
            if (modem->source->read(modem->sourcePriv, symbols.get(),
                                    READ_SYMBOLS, 0)
                <= 0)
                break;
        }
    }
    if (demod != nullptr)
        demod->unlock();
    decoder.reset();
}

/**
 * Start a job: the sink, and the carrier before the first burst.
 */
static bool startJob()
{
    TxState &tx = *txp;

    struct symbolFormat f = format;
    if (modem->sink->start(modem->sinkPriv, &f) != 0)
        return false;

    tx.started = true;
    tx.sequenceOver = false;
    tx.tailQueued = false;
    tx.pending = false;
    tx.next = 0;
    format.chunk = f.chunk;

    // The bursts timed by the sink if it can: on the repeater's timeslot,
    // but for the wake-up, which goes on our own timing
    const uint8_t timeslot = (repeaterMode() && (tx.job != TxJob::WAKEUP)) ?
                                 config.timeslot :
                                 0;
    tx.slotMode = (modem->sink->slotTiming != nullptr)
               && (modem->sink->burst != nullptr)
               && (modem->sink->slotTiming(modem->sinkPriv, timeslot) == 0);
    if (tx.slotMode == false) {
        // Carrier of our own between the bursts: none through a repeater
        if (repeaterMode() || (modem->sink->carrier == nullptr))
            return false;
#ifdef CONFIG_RADIO_PA_KEYING
        // Keyed up with the PA off, for bursts the sink would time
        radio_setPa(true);
#endif
    }
    tx.carrierLeft = tx.slotMode ? 0 : TX_LEAD_SYMBOLS;
    tx.tailQueued = tx.slotMode;
    if (tx.job == TxJob::VOICE)
        dmrTx_start(&tx.seq, TX_HEADERS);

    // A call heard is over for us: we are transmitting
    endCall(DMR_END_TRANSMITTING);
    return true;
}

/**
 * Queue as much of the transmission as the sink takes without waiting.
 */
static void runTx()
{
    TxState &tx = *txp;
    const struct symbol_sink_ops *sink = modem->sink;
    const size_t chunk = (format.chunk != 0) ? format.chunk : BURST_SYMBOLS;

    if ((tx.started == false) && (startJob() == false)) {
        txAborted++;
        endTx();
        return;
    }

    for (;;) {
        int ret;

        if (tx.carrierLeft > 0) {
            const size_t n = std::min(tx.carrierLeft, chunk);
            ret = sink->carrier(modem->sinkPriv, n, 0);
            if (ret == 0)
                tx.carrierLeft -= n;
        } else if (tx.pending) {
            ret = tx.slotMode ?
                      sink->burst(modem->sinkPriv, tx.burst, BURST_SYMBOLS, 0) :
                      sink->write(modem->sinkPriv, tx.burst, BURST_SYMBOLS, 0);
            if (ret == 0) {
                tx.pending = false;
                txSent++;
                if (tx.slotMode == false)
                    tx.carrierLeft = FRAME_SYMBOLS - BURST_SYMBOLS;
            }
        } else if ((tx.sequenceOver == false) && nextBurst()) {
            tx.pending = true;
            continue;
        } else if (tx.tailQueued == false) {
            // The last burst's frame ends with the tail, not a whole slot
            // (the sink's own carrier and PA when it times the bursts)
            tx.sequenceOver = true;
            tx.tailQueued = true;
            tx.carrierLeft = TX_TAIL_SYMBOLS;
            continue;
        } else {
            sink->drain(modem->sinkPriv);
            endTx();
            return;
        }

        if (ret == -EAGAIN)
            return;
        if (ret != 0) {
            txAborted++;
            endTx();
            return;
        }
    }
}

void dmr_startTx(const uint8_t *lc, const struct dmr_tx_ops *ops)
{
    if ((txCapable() == false) || (txp->job != TxJob::NONE)
        || (dmr_codec_available() == false))
        return;

    TxState &tx = *txp;
    memcpy(tx.lc, lc, LC_BYTES);
    tx.ops = ops;
    tx.stopRequested = false;
    tx.job = TxJob::VOICE;
}

void dmr_stopTx()
{
    if (txp != nullptr)
        txp->stopRequested = true;
}

void dmr_txTask()
{
    if ((txp != nullptr) && (txp->job != TxJob::NONE))
        runTx();
}

enum dmrTxReadiness dmr_txReadiness()
{
    if (txCapable() == false)
        return DMR_TX_UNABLE;
    if (repeaterMode() == false)
        return DMR_TX_READY;
    if (slotCapable() == false)
        return DMR_TX_UNABLE;

    return downlinkKnown() ? DMR_TX_READY : DMR_TX_WAKEUP;
}

void dmr_startWakeup(const uint8_t *csbk)
{
    if ((repeaterMode() == false) || (slotCapable() == false)
        || (txp->job != TxJob::NONE))
        return;

    memcpy(txp->csbk, csbk, DMR_CSBK_LENGTH);
    txp->job = TxJob::WAKEUP;
}

void dmrSymbols_setDownlinkHold(uint32_t ms)
{
    downlinkHoldMs = (ms > DOWNLINK_MS) ? (long long)ms : DOWNLINK_MS;
}

void dmr_sendCsbk(const uint8_t *csbk)
{
    if ((dmr_txReadiness() != DMR_TX_READY) || (txp->job != TxJob::NONE))
        return;

    memcpy(txp->csbk, csbk, DMR_CSBK_LENGTH);
    txp->job = TxJob::CSBK;
}

int dmr_sendData(const struct dmrDataBurst *bursts, const size_t count)
{
    if (count == 0)
        return -EINVAL;

    for (size_t i = 0; i < count; i++) {
        switch (bursts[i].dataType) {
            case DMR_DATA_CSBK:
            case DMR_DATA_HEADER:
            case DMR_DATA_RATE_HALF:
            case DMR_DATA_RATE_3_4:
                break;

            default:
                return -ENOTSUP;
        }
    }

    if (dmr_txReadiness() == DMR_TX_UNABLE)
        return -ENOTSUP;
    if ((dmr_txReadiness() != DMR_TX_READY) || (txp->job != TxJob::NONE))
        return -EAGAIN;

    txp->bursts = bursts;
    txp->count = count;
    txp->job = TxJob::DATA;

    return 0;
}

bool dmr_txActive()
{
    return (txp != nullptr) && (txp->job != TxJob::NONE);
}

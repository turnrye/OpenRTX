/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/dmr.h"
#include "interfaces/dmr_codec.h"
#include "core/dmr_audio.h"
#include "interfaces/delays.h"
#include "interfaces/radio.h"
#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstDecoder.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Demodulator.hpp"
#include "protocols/DMR/Modulator.hpp"
#include "protocols/DMR/Fec.hpp"
#include "protocols/DMR/VoiceFrame.h"
#include "protocols/DMR/VoiceSequence.h"
#include "protocols/modem/BasebandInput.hpp"
#include "hwconfig.h"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <pthread.h>

/*
 * The software DMR baseband, for the radios whose transceiver has no DMR
 * chip: the DMR baseband of interfaces/dmr.h on a flat FM baseband path,
 * with the 4FSK modem and the layer 2 coding of protocols/DMR in place of
 * the HR_C6000's silicon. Its thread takes the receiver's samples, hands
 * the bursts up as the HR_C6000 driver does, and sends the transmissions.
 *
 * Voice goes through the vocoder of interfaces/dmr_codec.h when the radio
 * has one, such as a vocoder image the user installed: the received voice
 * payloads go up to be played, and dmr_startTx() sends a voice call of
 * headers, superframes of the microphone's frames and a terminator. Without
 * a vocoder the voice bursts are decoded for their link control and embedded
 * signalling only, their payload dropped, and dmr_startTx() sends nothing,
 * the operating mode refusing the PTT before it gets there.
 *
 * The timing of a repeater's uplink follows the port by Lieven AI5US of
 * MMDVM to the Retevis C62: the receiver's and the transmitter's sample
 * clocks are placed on the system tick, the downlink's bursts on the
 * receiver's clock, and the uplink's bursts a guard time after the downlink
 * burst of the same timeslot. On a radio that can switch its PA off while
 * transmitting, a thread keys it around each burst as its samples reach the
 * antenna.
 */

#ifndef CONFIG_BASEBAND_TX_DELAY_US
#define CONFIG_BASEBAND_TX_DELAY_US 0
#endif

#ifndef CONFIG_BASEBAND_RX_DELAY_US
#define CONFIG_BASEBAND_RX_DELAY_US 0
#endif

#ifndef CONFIG_BASEBAND_TX_INVERT
#define CONFIG_BASEBAND_TX_INVERT 0
#endif

#ifndef CONFIG_BASEBAND_RX_INVERT
#define CONFIG_BASEBAND_RX_INVERT 0
#endif

using namespace DMR;

static constexpr size_t RX_BLOCK_SAMPLES = 480; ///< 20 ms at 24 kHz.
static constexpr size_t THREAD_STKSIZE = 4096;
static constexpr size_t PA_THREAD_STKSIZE = 2048;
static constexpr unsigned int IDLE_SLEEP_MS = 5;

/* Receiver samples per system tick, a millisecond */
static constexpr long long TICK_SAMPLES = Demodulator::SAMPLE_RATE / 1000;
static constexpr long long RX_SPS = Demodulator::SAMPLES_PER_SYMBOL;
static constexpr uint32_t TX_SPS = Modulator::SAMPLES_PER_SYMBOL;

/* A repeater's downlink is known for a second after its last burst */
static constexpr long long DOWNLINK_TIMEOUT_MS = 1000;

/* The uplink burst starts 6 symbols after the downlink one ends (1.25 ms) */
static constexpr long long TX_GUARD_SYMBOLS = 6;

/* The PA goes on 5 symbols before a burst and off 5 symbols after it */
static constexpr uint32_t PA_MARGIN_SYMBOLS = 5;

/*
 * The output clock: the lowest offset between the system tick and the
 * samples, over the last chunks that waited for room in the stream.
 */
static constexpr size_t TX_CLOCK_WINDOW = 16;
static constexpr size_t TX_CLOCK_CHUNKS = 6;
static constexpr size_t TX_CLOCK_MAX_CHUNKS = 20;

/* Both halves of the output hold carrier when the stream stops */
static constexpr size_t TX_TAIL_CHUNKS = 2;

/* Voice link control headers opening a call, as the HR_C6000 driver sends */
static constexpr uint8_t TX_HEADERS = 3;

/* The embedded link control of a superframe, coded: four fragments */
static constexpr size_t EMBEDDED_LC_BYTES = 4 * EMBEDDED_BYTES;

/**
 * What the thread is asked to transmit.
 */
enum class TxJob : uint8_t {
    NONE,
    CSBK,
    WAKEUP,
    DATA,
    VOICE,
};

static const struct dmr_rx_ops *rxOps;
static const struct dmrDataBurst *txBursts; // Bursts of a DATA job
static std::unique_ptr<Demodulator> demod;
static std::unique_ptr<Modulator> mod;
static std::unique_ptr<uint8_t[]> threadStack;
static std::unique_ptr<uint8_t[]> paStack;
static Modem::BasebandInput input;
static BurstDecoder decoder;
static pthread_t thread;
static pthread_t paThreadId;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

static struct dmrConfig config;        // Applied by the thread
static struct dmrConfig newConfig;     // Handed to the thread
static size_t txCount;                 // Bursts of a DATA job
static uint8_t txCsbk[INFO_BYTES];     // Content of a CSBK or WAKEUP job
static uint8_t txLc[LC_BYTES];         // Link control of a VOICE job
static const struct dmr_tx_ops *txOps; // Superframes of a VOICE job

static long long rxClock;              // Receiver sample count to tick samples
static uint32_t rxClockCount;          // Sample count of the last update
static long long downlinkEnd;          // Our downlink burst's end, tick samples
static long long downlinkTick; // When the downlink was last heard, 0: never
static long long txTick;       // When the output started
static long long txPrevTick;   // When the last chunk was taken
static int32_t txClockUs;      // Output clock offset, us
static int32_t txOffsets[TX_CLOCK_WINDOW];
static size_t txClockChunks;   // Chunks that gave the clock
static uint32_t paEdge;        // Output sample of the next PA edge
static bool paNextOn;          // The next edge switches the PA on

static std::atomic<uint32_t> txBurstsSent; // Bursts queued for the PA
static std::atomic<uint32_t> paBursts;     // Bursts the PA was keyed for
static std::atomic<bool> paStop;           // No more bursts coming
static std::atomic<bool> txActive;         // A job is pending or running
static std::atomic<bool> txStopRequested;  // End the VOICE job
static std::atomic<bool> running;          // The thread is to run
static std::atomic<bool> rxClockValid;
static TxJob txJob;                        // Under the mutex
static bool configPending;                 // Under the mutex
static bool following;                     // Following a call
static bool keying;                        // The PA thread runs

static bool repeaterMode()
{
    return config.access == DMR_ACCESS_REPEATER;
}

static bool downlinkKnown()
{
    return (downlinkTick != 0)
        && ((getTick() - downlinkTick) < DOWNLINK_TIMEOUT_MS);
}

/**
 * Start a thread, with its stack from the heap on Zephyr.
 */
static int startThread(pthread_t *id, void *(*func)(void *),
                       std::unique_ptr<uint8_t[]> &stack, const size_t size)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);

#ifdef __ZEPHYR__
    // Above the rtx thread, see threads.c
    stack.reset(new uint8_t[size]);
    pthread_attr_setstack(&attr, stack.get(), size);
    struct sched_param param;
    param.sched_priority = 6;
    pthread_attr_setschedparam(&attr, &param);
#else
    (void)stack;
    pthread_attr_setstacksize(&attr, size);
#endif

    return pthread_create(id, &attr, func, NULL);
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

static void applyConfig()
{
    const bool changed = (newConfig.access != config.access)
                      || (newConfig.colorCode != config.colorCode)
                      || (newConfig.timeslot != config.timeslot);

    config = newConfig;
    if (changed == false)
        return;

    endCall(DMR_END_CHANNEL_CHANGED);
    downlinkTick = 0;
    demod->setLink(repeaterMode() ? Demodulator::Link::REPEATER :
                                    Demodulator::Link::DIRECT);
}

/**
 * Place the receiver's samples on the system tick. The lowest offset is the
 * one with the shortest input latency: let it rise slowly, to follow the
 * drift between the two clocks.
 */
static void trackRxClock()
{
    const uint32_t count = demod->sampleCount();
    if (rxClockValid && (count == rxClockCount))
        return;

    const long long offset = (getTick() * TICK_SAMPLES) - count;
    if ((rxClockValid == false) || (offset < rxClock))
        rxClock = offset;
    else
        rxClock++;

    rxClockCount = count;
    rxClockValid = true;
}

/**
 * Note where the downlink burst of our timeslot ends, from a burst of either
 * timeslot.
 */
static void trackDownlink(const Demodulator::Event &ev)
{
    static constexpr long long RX_DELAY = CONFIG_BASEBAND_RX_DELAY_US
                                        * TICK_SAMPLES / 1000;

    if ((ev.slot < 0) || (rxClockValid == false))
        return;

    // Bursts of the other timeslot end 30 ms before those of ours
    long long end = rxClock + ev.sampleIndex - RX_DELAY;
    if ((ev.slot + 1) != config.timeslot)
        end += Demodulator::SLOT_SAMPLES;

    downlinkEnd = end;
    downlinkTick = getTick();
}

/**
 * Hand a received burst up and do what the layer above asks: a voice payload
 * asked for is handed over from the burst's bits.
 *
 * @param burst: the burst, as decoded.
 * @param bits: the bits of the burst received.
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
        trackDownlink(ev);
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

static void receive()
{
    const dataBlock_t block = input.read();
    if (block.data == NULL) {
        sleepFor(0, IDLE_SLEEP_MS);
        return;
    }

    trackRxClock();
    demod->process(block.data, block.len);

    Demodulator::Event ev;
    while (demod->popEvent(ev))
        handleEvent(ev);

    if (following && rxOps->expired(getTick()))
        endCall(DMR_END_TIMEOUT);
}

/**
 * Follow the output clock from a chunk the output took: only a chunk that
 * waited for room in the stream gives its pace, the first ones go into the
 * empty buffer at once.
 */
static void trackTxClock(void *context, const uint32_t sample)
{
    static constexpr long long CHUNK_MS = (Modulator::CHUNK_SYMBOLS * 1000)
                                        / SYMBOL_RATE;

    (void)context;

    const long long tick = getTick();
    const long long interval = tick - txPrevTick;
    txPrevTick = tick;
    if ((sample == 0) || (interval < (CHUNK_MS / 2)))
        return;

    const long long sampleUs = (static_cast<long long>(sample) * 1000000LL)
                             / Modulator::SAMPLE_RATE;
    txOffsets[txClockChunks % TX_CLOCK_WINDOW] =
        static_cast<int32_t>(((tick - txTick) * 1000LL) - sampleUs);
    txClockChunks++;

    const size_t count = std::min(txClockChunks, TX_CLOCK_WINDOW);
    int32_t lowest = txOffsets[0];
    for (size_t i = 1; i < count; i++)
        lowest = std::min(lowest, txOffsets[i]);

    txClockUs = lowest;
}

/**
 * When an output sample reaches the antenna, from the start of the output.
 *
 * @return the time, us.
 */
static long long outputUs(const uint32_t sample)
{
    return txClockUs
         + ((static_cast<long long>(sample) * 1000000LL)
            / Modulator::SAMPLE_RATE)
         + CONFIG_BASEBAND_TX_DELAY_US;
}

/**
 * Key the PA around each burst queued, as its samples reach the antenna.
 */
static void *paThread(void *arg)
{
    static constexpr uint32_t MARGIN = 2 * PA_MARGIN_SYMBOLS * TX_SPS;
    static constexpr uint32_t ON = (BURST_SYMBOLS * TX_SPS) + MARGIN;
    static constexpr uint32_t OFF = (FRAME_SYMBOLS * TX_SPS) - ON;

    (void)arg;

    while (true) {
        // Switched on only for a burst queued
        if (paNextOn && (paBursts >= txBurstsSent)) {
            if (paStop)
                break;

            sleepFor(0, 1);
            continue;
        }

        const long long us = (txTick * 1000LL) + outputUs(paEdge);
        sleepUntil((us + 500) / 1000);

        radio_setPa(paNextOn);
        if (paNextOn) {
            paEdge += ON;
        } else {
            paEdge += OFF;
            paBursts++;
        }

        paNextOn = !paNextOn;
    }

    return NULL;
}

/**
 * Queue carrier up to the first burst, and key the PA for the bursts.
 *
 * @param symbols: symbols to the first burst, PA_MARGIN_SYMBOLS at least.
 */
static void startKeying(const size_t symbols)
{
    paEdge = mod->samplesSent() + ((symbols - PA_MARGIN_SYMBOLS) * TX_SPS);
    paNextOn = true;
    paBursts = 0;
    txBurstsSent = 0;
    paStop = false;

#ifdef CONFIG_RADIO_PA_KEYING
    keying = (startThread(&paThreadId, paThread, paStack, PA_THREAD_STKSIZE)
              == 0);
#endif

    // No keying: the PA stays on, carrier between the bursts
    if (keying == false) {
#ifdef CONFIG_RADIO_PA_KEYING
        radio_setPa(true);
#endif
    }

    mod->sendCarrier(symbols);
}

/**
 * Symbols of carrier to queue for the first burst to go out where a burst of
 * our timeslot goes on the repeater's timing.
 */
static size_t alignToSlot()
{
    static constexpr long long FRAME = FRAME_SYMBOLS * RX_SPS;

    // When the next sample queued reaches the antenna, on the receiver's
    // time line
    const long long us = outputUs(mod->samplesSent());
    const long long start = (txTick * TICK_SAMPLES)
                          + ((us * TICK_SAMPLES) / 1000);
    const long long target = downlinkEnd + (TX_GUARD_SYMBOLS * RX_SPS);

    long long lead = (target - start) % FRAME;
    if (lead < 0)
        lead += FRAME;

    // Time to switch the PA on before the first burst
    size_t symbols = static_cast<size_t>(lead / RX_SPS);
    if (symbols < PA_MARGIN_SYMBOLS)
        symbols += FRAME_SYMBOLS;

    return symbols;
}

/**
 * Start the output and find its clock, sending carrier with the PA off.
 */
static void startOutput()
{
#ifdef CONFIG_RADIO_PA_KEYING
    radio_setPa(false);
#endif

    txTick = getTick();
    txPrevTick = txTick;
    txClockChunks = 0;
    txClockUs = 0;
    mod->setChunkCallback(trackTxClock, NULL);
    mod->start();

    // An output not pacing its chunks, as the emulator's, gives no clock
    for (size_t i = 0; i < TX_CLOCK_MAX_CHUNKS; i++) {
        if (txClockChunks >= TX_CLOCK_CHUNKS)
            break;

        mod->sendCarrier(Modulator::CHUNK_SYMBOLS);
    }
}

static void stopOutput()
{
    mod->sendCarrier(TX_TAIL_CHUNKS * Modulator::CHUNK_SYMBOLS);

    if (keying) {
        paStop = true;
        pthread_join(paThreadId, NULL);
        keying = false;
    }

    mod->stop();
    mod->setChunkCallback(nullptr, NULL);
}

/**
 * Send a burst in the next frame, a burst every 60 ms.
 *
 * @param burst: the burst, BURST_BYTES octets.
 */
static void sendFrame(const uint8_t *burst)
{
    mod->sendBurst(burst);
    txBurstsSent++;
    mod->sendCarrier(FRAME_SYMBOLS - BURST_SYMBOLS);
}

/**
 * Send a data burst in the next frame.
 */
static void sendSlot(const uint8_t dataType, const uint8_t *content)
{
    uint8_t burst[BURST_BYTES];
    buildDataBurst(dataType, content, config.colorCode, MS_DATA_SYNC, burst);
    sendFrame(burst);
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
 * Send a voice call: its headers, superframes until asked to stop, at a
 * superframe boundary, and its terminator, ETSI TS 102 361-1 clause 5.1.
 */
static void sendVoiceCall()
{
    struct dmrTxSequence seq;
    uint8_t embedded[EMBEDDED_LC_BYTES];
    uint8_t burst[BURST_BYTES];

    dmrTx_start(&seq, TX_HEADERS);

    while (true) {
        const struct dmrTxBurst next = dmrTx_nextBurst(&seq, txStopRequested);

        switch (next.type) {
            case DMR_TX_HEADER:
                sendSlot(DMR_DATA_VOICE_HEADER, txLc);
                break;

            case DMR_TX_TERMINATOR:
                sendSlot(DMR_DATA_TERMINATOR, txLc);
                break;

            case DMR_TX_VOICE: {
                if (next.frame == 0) {
                    uint8_t lc[LC_BYTES] = { 0 };
                    txOps->superframe(lc);
                    embeddedLcEncode(lc, embedded);
                }

                uint8_t payload[VOICE_BYTES];
                nextVoicePayload(payload);
                buildVoiceBurst(burst, next.frame, config.colorCode,
                                MS_VOICE_SYNC, embedded, payload);
                sendFrame(burst);
                break;
            }

            default:
                return;
        }
    }
}

static void transmit(const TxJob job)
{
    endCall(DMR_END_TRANSMITTING);
    input.stop();

    startOutput();

    // The wake-up goes out on our own timing, the repeater not heard yet
    size_t lead = PA_MARGIN_SYMBOLS;
    if (repeaterMode() && (job != TxJob::WAKEUP))
        lead = alignToSlot();

    startKeying(lead);

    switch (job) {
        case TxJob::DATA:
            for (size_t i = 0; i < txCount; i++)
                sendSlot(txBursts[i].dataType, txBursts[i].octets);
            break;

        case TxJob::VOICE:
            sendVoiceCall();
            break;

        default:
            sendSlot(DMR_DATA_CSBK, txCsbk);
            break;
    }

    stopOutput();

    // After a wake-up, look for the repeater's downlink afresh
    if (job == TxJob::WAKEUP) {
        downlinkTick = 0;
        demod->unlock();
    }

    decoder.reset();
    input.start(Demodulator::SAMPLE_RATE);
}

static void *basebandThread(void *arg)
{
    (void)arg;

    input.start(Demodulator::SAMPLE_RATE);

    while (running) {
        pthread_mutex_lock(&mutex);
        const TxJob job = txJob;
        txJob = TxJob::NONE;
        if (configPending) {
            configPending = false;
            applyConfig();
        }
        pthread_mutex_unlock(&mutex);

        if (job != TxJob::NONE) {
            transmit(job);
            txActive = false;
            continue;
        }

        receive();
    }

    // Shutting down: the layer above is going away too
    input.stop();
    following = false;

    return NULL;
}

void dmr_init(const struct dmrConfig *cfg, const struct dmr_rx_ops *ops)
{
    rxOps = ops;
    config = *cfg;
    newConfig = *cfg;
    configPending = false;
    txJob = TxJob::NONE;
    txActive = false;
    following = false;
    keying = false;
    downlinkTick = 0;
    rxClockValid = false;

    demod = std::make_unique<Demodulator>();
    demod->invertPhase(CONFIG_BASEBAND_RX_INVERT != 0);
    demod->setLink(repeaterMode() ? Demodulator::Link::REPEATER :
                                    Demodulator::Link::DIRECT);
    mod = std::make_unique<Modulator>();
    mod->init();
    mod->invertPhase(CONFIG_BASEBAND_TX_INVERT != 0);
    input.init(RX_BLOCK_SAMPLES);
    decoder.reset();

    running = true;
    if (startThread(&thread, basebandThread, threadStack, THREAD_STKSIZE) != 0)
        running = false;
}

void dmr_terminate()
{
    if (running) {
        running = false;
        pthread_join(thread, NULL);
    }

    input.terminate();
    mod->terminate();
    mod.reset();
    demod.reset();
    threadStack.reset();
    paStack.reset();
    txActive = false;
}

void dmr_configure(const struct dmrConfig *cfg)
{
    pthread_mutex_lock(&mutex);
    newConfig = *cfg;
    configPending = true;
    pthread_mutex_unlock(&mutex);
}

void dmr_task()
{
    // The baseband's thread follows the calls and their expiry by itself
}

/**
 * Hand a transmission to the thread.
 */
static void requestTx(const TxJob job)
{
    pthread_mutex_lock(&mutex);
    txActive = true;
    txJob = job;
    pthread_mutex_unlock(&mutex);
}

void dmr_startTx(const uint8_t *lc, const struct dmr_tx_ops *ops)
{
    // Without a vocoder no voice call goes out, see the top of this file
    if (dmr_codec_available() == false)
        return;

    memcpy(txLc, lc, LC_BYTES);
    txOps = ops;
    txStopRequested = false;
    requestTx(TxJob::VOICE);
}

void dmr_stopTx()
{
    txStopRequested = true;
}

void dmr_txTask()
{
}

enum dmrTxReadiness dmr_txReadiness()
{
    if (config.access != DMR_ACCESS_REPEATER)
        return DMR_TX_READY;

    return downlinkKnown() ? DMR_TX_READY : DMR_TX_WAKEUP;
}

void dmr_startWakeup(const uint8_t *csbk)
{
    if (config.access != DMR_ACCESS_REPEATER)
        return;

    memcpy(txCsbk, csbk, DMR_CSBK_LENGTH);
    requestTx(TxJob::WAKEUP);
}

void dmr_sendCsbk(const uint8_t *csbk)
{
    if (dmr_txReadiness() != DMR_TX_READY)
        return;

    memcpy(txCsbk, csbk, DMR_CSBK_LENGTH);
    requestTx(TxJob::CSBK);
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

    if (dmr_txReadiness() != DMR_TX_READY)
        return -EAGAIN;

    txBursts = bursts;
    txCount = count;
    requestTx(TxJob::DATA);

    return 0;
}

bool dmr_txActive()
{
    return txActive;
}

/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: the direct-carrier FSK engine and the discriminator
 * stream, see fsk.h.
 */
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <pthread.h>
#include "fsk.h"
#include "hwconfig.h"
#include "core/threads.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "adc_rx610.h"
#include "dac_rx610.h"
#include "sci_rx610.h"
#include "Id5100Fsk.hpp"
#include "Id5100Radio.hpp"
#include "Id5100Sub.hpp"

using namespace id5100;

/// What the engine's thread is doing
enum class State : uint8_t {
    IDLE,
    CAL,   ///< Keyed, REFC and DA0 set by fsk_calSet()
    ARMED, ///< Keying, or keyed and holding the first tone until its time
    PLAY,  ///< Playing the table
    RX,    ///< Streaming the discriminator
};

/// One band's values (fsk_setParam())
struct BandParams {
    FskCal cal;        ///< Its centre is filled in at key-up
    int16_t centre;    ///< REFC centre, -1 for the stock calibration's
    int16_t deviation; ///< SC-1445 reg 6 while keyed, -1 for the stock's
};

static constexpr uint32_t GRID_HZ = 5000; // the PLL's 5 kHz grid
static constexpr uint32_t MAX_KEY_DEFAULT_MS = 30000;
static constexpr uint32_t MAX_KEY_LIMIT_S = 120;
static constexpr uint32_t SETTLE_MS = 20;        // after the lock, at least
static constexpr int32_t MAX_OFFSET_HZ = 100000; // keeps mHz in 32 bits
static constexpr int32_t MAX_MHZ_PER_COUNT = 1000000;
static constexpr int32_t MAX_DA_MHZ = 10000000;
static constexpr uint16_t MAX_TAU_MS = 60000;
static constexpr size_t STACK_SIZE = 2048;

// The tone lines: L_DTCSIN AN12 (band A), R_DTCSIN AN1 (band B)
// (rx610-radio-control.md, analog inputs)
static constexpr unsigned AN_TONE[2] = { 12, 1 };
static constexpr unsigned RX_READS = 4; // A/D readings per 1 ms tick
static constexpr unsigned RX_TICKS = 4; // ticks per sample: 250 S/s
static constexpr unsigned RX_LINE = 25; // samples per line: 10 lines/s
static constexpr size_t OUT_RING = 512; // stream bytes waiting for SCI5

static const char *const END_NAMES[] = {
    "none",    "done",   "stop",    "byte",  "ptt",
    "timeout", "nolock", "unkeyed", "power",
};
static const char *const STATE_NAMES[] = {
    "idle", "cal", "armed", "play", "rx",
};

static BandParams params[2] = {
    { { 0, 0, 0, 0 }, -1, -1 },
    { { 0, 0, 0, 0 }, -1, -1 },
};

static FskSequencer seq;
static char modeName[8] = "-";
static pthread_mutex_t mutex;
static pthread_cond_t wake;
static volatile State state = State::IDLE;
static volatile bool stopAsked;
static volatile FskEnd stopWhy = FskEnd::NONE;
static uint32_t maxKeyMs = MAX_KEY_DEFAULT_MS;

// The run being set up or played
static uint32_t txHz;
static Band txBand;
static int32_t txOffsetMilliHz;
static long long startAt;             // first symbol's tick
static volatile int32_t calTrim;      // fsk_calSet()'s REFC
static volatile int32_t calDa;        // fsk_calSet()'s DA0
static volatile int16_t outRefc = -1; // REFC written, -1 none
static volatile int16_t outDa;        // DA0 written, from mid-scale
static uint8_t rxBand;

// The last run's end, for the console
static volatile bool endPending;
static FskEnd endWhy;
static uint32_t endSymbols;
static uint32_t endMs;
static uint32_t endLateMs;
static bool endRx;       // the last run was the stream
static uint32_t rxLines; // lines the stream sent

/** The band's calibration with its centre resolved. */
static FskCal bandCal(Band band)
{
    const BandParams &p = params[static_cast<unsigned>(band)];
    FskCal cal = p.cal;
    cal.centre = (p.centre >= 0) ? static_cast<uint8_t>(p.centre) :
                                   Radio::instance().calRefTrim(band);
    return cal;
}

static Band bandOf(uint32_t hz)
{
    // TX below 400 MHz runs PLL A on X200, from 400 MHz PLL B on X201
    // (Radio::transmit(), alt-modulation-options.md 2.1)
    return (hz < 400000000) ? Band::A : Band::B;
}

/** Write REFC and DA0, each only when it changes. */
static void writeLevers(uint8_t refc, int16_t da)
{
    if (outRefc != refc) {
        Radio::instance().setRefTrim(txBand, refc);
        outRefc = refc;
    }

    if (outDa != da) {
        dacRx610_write(0, static_cast<uint16_t>(DAC_RX610_MID + da));
        outDa = da;
    }
}

/** What ends a key-up, checked every tick. */
static FskEnd keyedCheck(long long keyedAt, long long now)
{
    if (stopAsked)
        return stopWhy;
    if (platform_getPttStatus())
        return FskEnd::PTT;
    if (!Radio::instance().dataKeyed())
        return FskEnd::UNKEYED;
    if ((now - keyedAt) >= maxKeyMs)
        return FskEnd::TIMEOUT;

    return FskEnd::NONE;
}

/** A key-up: the calibration carrier, or the table. */
static FskEnd runTx(bool play)
{
    Radio &radio = Radio::instance();
    const int16_t dev = params[static_cast<unsigned>(txBand)].deviation;

    outRefc = -1;
    outDa = INT16_MIN;
    if (play) {
        // The carrier holds the first tone until the first symbol's time
        const FskSequencer::Output o = seq.update(0);
        writeLevers(o.refc, o.da);
    } else {
        writeLevers(static_cast<uint8_t>(calTrim), static_cast<int16_t>(calDa));
    }

    if (!radio.transmitData(txHz, dev))
        return FskEnd::NOLOCK;

    const long long keyedAt = getTick();
    if (play && (startAt < (keyedAt + SETTLE_MS))) {
        // Keyed late: the table starts late rather than short
        endLateMs = static_cast<uint32_t>(keyedAt + SETTLE_MS - startAt);
        startAt = keyedAt + SETTLE_MS;
    }

    FskEnd why = FskEnd::NONE;
    long long now = keyedAt;
    while (why == FskEnd::NONE) {
        sleepUntil(now + 1);
        now = getTick();
        why = keyedCheck(keyedAt, now);
        if (why != FskEnd::NONE)
            break;

        if (!play) {
            writeLevers(static_cast<uint8_t>(calTrim),
                        static_cast<int16_t>(calDa));
            continue;
        }

        if (now < startAt)
            continue;

        state = State::PLAY;
        const uint64_t us = static_cast<uint64_t>(now - startAt) * 1000;
        const FskSequencer::Output o = seq.update(static_cast<uint32_t>(us));
        if (o.done)
            why = FskEnd::DONE;
        else
            writeLevers(o.refc, o.da);
    }

    return why;
}

/** Append a value as four hex digits. */
static char *hex4(char *p, uint16_t v)
{
    static const char digits[] = "0123456789ABCDEF";
    for (int shift = 12; shift >= 0; shift -= 4)
        *p++ = digits[(v >> shift) & 0x0F];

    return p;
}

/** The discriminator stream, written without blocking the 1 ms tick. */
static FskEnd runRx()
{
    static char ring[OUT_RING];
    size_t head = 0;
    size_t tail = 0;
    char line[2 + 5 + (4 * RX_LINE) + 2];
    char *p = line;
    uint16_t lineNo = 0;
    rxLines = 0;
    uint32_t acc = 0;
    unsigned ticks = 0;
    unsigned samples = 0;
    const unsigned an = AN_TONE[rxBand];

    long long now = getTick();
    while (!stopAsked) {
        sleepUntil(now + 1);
        now = getTick();

        for (unsigned i = 0; i < RX_READS; i++)
            acc += adc_rx610_read(an);

        if (++ticks == RX_TICKS) {
            if (samples == 0) {
                *p++ = 'R';
                *p++ = ' ';
                p = hex4(p, lineNo++);
                *p++ = ' ';
            }
            p = hex4(p, static_cast<uint16_t>(acc));
            acc = 0;
            ticks = 0;
            if (++samples == RX_LINE) {
                *p++ = '\r';
                *p++ = '\n';
                // A line that does not fit is dropped whole; the host sees
                // the gap in the line numbers
                const size_t len = static_cast<size_t>(p - line);
                const size_t used = (head + OUT_RING - tail) % OUT_RING;
                if ((OUT_RING - 1 - used) >= len) {
                    for (size_t i = 0; i < len; i++) {
                        ring[head] = line[i];
                        head = (head + 1) % OUT_RING;
                    }
                    rxLines++;
                }
                p = line;
                samples = 0;
            }
        }

        while (
            (tail != head)
            && (sci_tryPutc(UPDATE_SCI, static_cast<uint8_t>(ring[tail])) == 0))
            tail = (tail + 1) % OUT_RING;
    }

    // The rest of the stream, so the next reply starts on its own line
    while (tail != head) {
        sci_putc(UPDATE_SCI, static_cast<uint8_t>(ring[tail]));
        tail = (tail + 1) % OUT_RING;
    }

    return stopWhy;
}

static void *engine(void *arg)
{
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&mutex);
        while (state == State::IDLE)
            pthread_cond_wait(&wake, &mutex);
        const State run = state;
        pthread_mutex_unlock(&mutex);

        const long long t0 = getTick();
        endLateMs = 0;
        FskEnd why;
        if (run == State::RX) {
            why = runRx();
        } else {
            why = runTx(run == State::ARMED);
            // Unkey first, then the levers back: no jump while keyed. Only
            // our own carrier: PTT may have keyed the FM one since
            if (Radio::instance().dataKeyed())
                Radio::instance().transmit(0);
            Radio::instance().setRefTrim(txBand, -1);
            dacRx610_write(0, DAC_RX610_MID);
            outRefc = -1;
            outDa = 0;
        }

        endWhy = why;
        endRx = (run == State::RX);
        endSymbols = endRx ? rxLines : static_cast<uint32_t>(seq.position());
        endMs = static_cast<uint32_t>(getTick() - t0);
        endPending = true;

        pthread_mutex_lock(&mutex);
        stopAsked = false;
        stopWhy = FskEnd::NONE;
        state = State::IDLE;
        pthread_mutex_unlock(&mutex);
    }

    return nullptr;
}

/** Hand a run to the engine. */
static void begin(State run)
{
    pthread_mutex_lock(&mutex);
    stopAsked = false;
    stopWhy = FskEnd::NONE;
    endPending = false;
    state = run;
    pthread_cond_signal(&wake);
    pthread_mutex_unlock(&mutex);
}

/** The checks every key-up passes before it is handed over. */
static int txAllowedNow(uint32_t hz)
{
#ifndef CONFIG_ID5100_TX
    (void)hz;
    return -ENOTSUP;
#else
    if (state != State::IDLE)
        return -EBUSY;
    if (Radio::instance().transmitting() || platform_getPttStatus())
        return -EBUSY;
    if ((hz % GRID_HZ) != 0)
        return -EINVAL;

    return 0;
#endif
}

void fsk_init()
{
    pthread_mutex_init(&mutex, nullptr);
    pthread_cond_init(&wake, nullptr);

    pthread_attr_t attr;
    pthread_t t;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, STACK_SIZE);
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&attr, &param);
    pthread_create(&t, &attr, engine, nullptr);
}

int fsk_setParam(uint8_t band, char key, int32_t value)
{
    if (band > 1)
        return -EINVAL;
    if (state != State::IDLE)
        return -EBUSY;

    BandParams &p = params[band];
    switch (key) {
        case 'k':
            if ((value < -MAX_MHZ_PER_COUNT) || (value > MAX_MHZ_PER_COUNT))
                return -EINVAL;
            p.cal.mHzPerCount = value;
            break;
        case 'c':
            if ((value < -1) || (value > 255))
                return -EINVAL;
            p.centre = static_cast<int16_t>(value);
            break;
        case 'd':
            if ((value < -MAX_DA_MHZ) || (value > MAX_DA_MHZ))
                return -EINVAL;
            p.cal.daMilliHz = value;
            break;
        case 't':
            if ((value < 0) || (value > MAX_TAU_MS))
                return -EINVAL;
            p.cal.tauMs = static_cast<uint16_t>(value);
            break;
        case 'g':
            if ((value < -1) || (value > 255))
                return -EINVAL;
            p.deviation = static_cast<int16_t>(value);
            break;
        default:
            return -EINVAL;
    }

    return 0;
}

void fsk_params(uint8_t band, char *out, size_t n)
{
    const Band b = (band == 0) ? Band::A : Band::B;
    const BandParams &p = params[band];
    const FskCal cal = bandCal(b);
    std::snprintf(out, n, "fsk par %c k %ld c %u%s d %ld t %u g %d\r\n",
                  (band == 0) ? 'a' : 'b', static_cast<long>(cal.mHzPerCount),
                  cal.centre, (p.centre < 0) ? " (stock)" : "",
                  static_cast<long>(cal.daMilliHz), cal.tauMs, p.deviation);
}

int fsk_setMaxKey(uint32_t seconds)
{
    if ((seconds < 1) || (seconds > MAX_KEY_LIMIT_S))
        return -EINVAL;
    if (state != State::IDLE)
        return -EBUSY;

    maxKeyMs = seconds * 1000;
    return 0;
}

int fsk_cal(uint32_t hz)
{
    const int ret = txAllowedNow(hz);
    if (ret < 0)
        return ret;
    if (!fskBandAllowed(hz, hz))
        return -EPERM;

    txHz = hz;
    txBand = bandOf(hz);
    // Set here, so an fsk trim right behind this command is not undone
    calTrim = bandCal(txBand).centre;
    calDa = 0;
    begin(State::CAL);
    return 0;
}

int fsk_calSet(int32_t trim, int32_t da)
{
    if (state != State::CAL)
        return -ENOTCONN;
    if ((trim < -1) || (trim > 255))
        return -EINVAL;
    if ((da != INT32_MIN)
        && ((da < -FskSequencer::DA_MAX) || (da > FskSequencer::DA_MAX)))
        return -EINVAL;

    if (trim >= 0)
        calTrim = trim;
    if (da != INT32_MIN)
        calDa = da;

    return 0;
}

int fsk_load(const char *mode, uint32_t unitUs, int32_t spacingMilliHz,
             size_t count, uint32_t rampMs)
{
    if (state != State::IDLE)
        return -EBUSY;

    const int ret = seq.load(unitUs, spacingMilliHz, count, rampMs * 1000);
    if (ret < 0)
        return ret;

    std::strncpy(modeName, mode, sizeof(modeName) - 1);
    modeName[sizeof(modeName) - 1] = '\0';
    return 0;
}

static int hexDigit(char c)
{
    if ((c >= '0') && (c <= '9'))
        return c - '0';
    if ((c >= 'A') && (c <= 'F'))
        return c - 'A' + 10;
    if ((c >= 'a') && (c <= 'f'))
        return c - 'a' + 10;

    return -1;
}

int fsk_symbols(const char *hex)
{
    if (state != State::IDLE)
        return -EBUSY;

    const size_t len = std::strlen(hex);
    if ((len == 0) || ((len % 4) != 0))
        return -EINVAL;

    // Check the whole line before taking any of it
    for (size_t i = 0; i < len; i++) {
        if (hexDigit(hex[i]) < 0)
            return -EINVAL;
    }

    if ((seq.size() + (len / 4)) > seq.expected())
        return -ENOSPC;

    for (size_t i = 0; i < len; i += 4) {
        const uint8_t tone = static_cast<uint8_t>((hexDigit(hex[i]) << 4)
                                                  | hexDigit(hex[i + 1]));
        const uint8_t units = static_cast<uint8_t>((hexDigit(hex[i + 2]) << 4)
                                                   | hexDigit(hex[i + 3]));
        const int ret = seq.append(tone, units);
        if (ret < 0)
            return ret;
    }

    return static_cast<int>(seq.size());
}

uint16_t fsk_checksum(size_t *count, size_t *expected)
{
    *count = seq.size();
    *expected = seq.expected();
    return seq.checksum();
}

int fsk_go(uint32_t hz, int32_t offsetHz, uint32_t delayMs)
{
    int ret = txAllowedNow(hz);
    if (ret < 0)
        return ret;
    if ((offsetHz < -MAX_OFFSET_HZ) || (offsetHz > MAX_OFFSET_HZ))
        return -EINVAL;
    if (!fskBandAllowed(hz, hz))
        return -EPERM;

    const Band band = bandOf(hz);
    const FskCal cal = bandCal(band);
    const int32_t offset = offsetHz * 1000;
    ret = seq.start(cal, offset);
    if (ret < 0)
        return ret;

    // The whole excursion, one REFC count of rounding either side
    int32_t lo, hi;
    seq.offsetRange(offset, lo, hi);
    const int32_t k = (cal.mHzPerCount < 0) ? -cal.mHzPerCount :
                                              cal.mHzPerCount;
    const int64_t loHz = hz + ((static_cast<int64_t>(lo) - k) / 1000) - 1;
    const int64_t hiHz = hz + ((static_cast<int64_t>(hi) + k) / 1000) + 1;
    if ((loHz < 0) || (hiHz > UINT32_MAX)
        || !fskBandAllowed(static_cast<uint32_t>(loHz),
                           static_cast<uint32_t>(hiHz)))
        return -EPERM;

    const uint64_t ms = (seq.durationUs() + 999) / 1000;
    if ((delayMs + ms + SETTLE_MS) > maxKeyMs)
        return -E2BIG;

    txHz = hz;
    txBand = band;
    txOffsetMilliHz = offset;
    startAt = getTick() + delayMs;
    begin(State::ARMED);
    return static_cast<int>(ms);
}

int fsk_rx(uint8_t band)
{
    if ((band > 1) || (state != State::IDLE))
        return (band > 1) ? -EINVAL : -EBUSY;

    rxBand = band;
    begin(State::RX);
    return 0;
}

void fsk_stop(FskEnd why)
{
    pthread_mutex_lock(&mutex);
    if ((state != State::IDLE) && !stopAsked) {
        stopWhy = why;
        stopAsked = true;
    }
    pthread_mutex_unlock(&mutex);
}

bool fsk_consoleByte(uint8_t c)
{
    // A lone LF is the tail of the CR LF that sent the command itself
    if (c == '\n')
        return false;

    // Only the byte that stops the run: what follows is the next command
    const State s = state;
    if (((s != State::ARMED) && (s != State::PLAY) && (s != State::RX))
        || stopAsked)
        return false;

    fsk_stop(FskEnd::BYTE);
    return true;
}

bool fsk_busy()
{
    return state != State::IDLE;
}

bool fsk_takesCommands()
{
    const State s = state;
    return (s == State::IDLE) || (s == State::CAL);
}

void fsk_status(char *out, size_t n)
{
    const State s = state;
    const unsigned si = static_cast<unsigned>(s);
    if (s == State::RX) {
        std::snprintf(out, n, "fsk rx %c\r\n", (rxBand == 0) ? 'a' : 'b');
        return;
    }

    std::snprintf(out, n,
                  "fsk %s %s sym %u/%u hz %lu off %ld refc %d da %d max %lu s "
                  "lvl %d\r\n",
                  STATE_NAMES[si], modeName,
                  static_cast<unsigned>(seq.position()),
                  static_cast<unsigned>(seq.expected()),
                  static_cast<unsigned long>((s == State::IDLE) ? 0 : txHz),
                  static_cast<long>(txOffsetMilliHz / 1000),
                  static_cast<int>(outRefc),
                  (outDa == INT16_MIN) ? 0 : static_cast<int>(outDa),
                  static_cast<unsigned long>(maxKeyMs / 1000),
                  Radio::instance().txLevel());
}

bool fsk_takeEnd(char *out, size_t n)
{
    if (!endPending || (state != State::IDLE))
        return false;

    endPending = false;
    if (endRx) {
        std::snprintf(out, n, "FSK END %s rx lines %lu ms %lu\r\n",
                      END_NAMES[static_cast<unsigned>(endWhy)],
                      static_cast<unsigned long>(endSymbols),
                      static_cast<unsigned long>(endMs));
        return true;
    }

    std::snprintf(out, n, "FSK END %s sym %lu/%u ms %lu late %lu\r\n",
                  END_NAMES[static_cast<unsigned>(endWhy)],
                  static_cast<unsigned long>(endSymbols),
                  static_cast<unsigned>(seq.expected()),
                  static_cast<unsigned long>(endMs),
                  static_cast<unsigned long>(endLateMs));
    return true;
}

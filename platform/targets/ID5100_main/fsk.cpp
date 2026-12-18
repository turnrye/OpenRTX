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
#include "dsp_fsk.h"
#include "dsp_host.h"

using namespace id5100;

/// What the engine's thread is doing
enum class State : uint8_t {
    IDLE,
    CAL,    ///< Keyed, REFC and DA0 set by fsk_calSet()
    ARMED,  ///< Keying, or keyed and holding the first tone until its time
    PLAY,   ///< Playing the table
    RX,     ///< Streaming the discriminator
    DARMED, ///< DSP path: keying, or keyed and waiting for the start
    DPLAY,  ///< DSP path: the DSP plays its table
    DRX,    ///< Streaming the DSP's narrow discriminator
};

/// One band's values (fsk_setParam())
struct BandParams {
    FskCal cal;          ///< Its centre is filled in at key-up
    int16_t centre;      ///< REFC centre, -1 for the stock calibration's
    int16_t deviation;   ///< SC-1445 reg 6 while keyed, -1 for the stock's
    int32_t dspMilliHz;  ///< DSP TX DAC: carrier mHz per count, 0 = unknown
    int16_t dvDeviation; ///< reg 6 on the DV path, -1 for the DV cal's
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
static constexpr int32_t MAX_DSP_MHZ = 1000000; // 1 kHz per DAC count
static constexpr int32_t DAC_MAX = 32767;
static constexpr uint32_t DSP_INFO_MS = 300;
static constexpr uint32_t DSP_END_MARGIN_MS = 500; // the DSP's end report
static constexpr uint16_t DRX_MIN_DECIM = 32; // 750 S/s: the console's rate
static constexpr unsigned DRX_LINE = 25;

// The tone lines: L_DTCSIN AN12 (band A), R_DTCSIN AN1 (band B)
// (rx610-radio-control.md, analog inputs)
static constexpr unsigned AN_TONE[2] = { 12, 1 };
static constexpr unsigned RX_READS = 4; // A/D readings per 1 ms tick
static constexpr unsigned RX_TICKS = 4; // ticks per sample: 250 S/s
static constexpr unsigned RX_LINE = 25; // samples per line: 10 lines/s
static constexpr size_t OUT_RING = 512; // stream bytes waiting for SCI5

static const char *const END_NAMES[] = {
    "none",    "done",   "stop",    "byte",  "ptt",
    "timeout", "nolock", "unkeyed", "power", "dsp",
};
static const char *const STATE_NAMES[] = {
    "idle", "cal", "armed", "play", "rx", "darmed", "dplay", "drx",
};
static const char *const DSP_REASONS[] = {
    "none", "done", "stopped", "maxtime", "mode", "norate",
};

static BandParams params[2] = {
    { { 0, 0, 0, 0 }, -1, -1, 0, -1 },
    { { 0, 0, 0, 0 }, -1, -1, 0, -1 },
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
static bool endDsp;      // the last run was a DSP play
static uint32_t rxLines; // lines the stream sent

// The DSP path: the table lives on the DSP (dsp_fsk.h), the main keeps
// what it needs to check and report it
static bool dReady;         // fsk dload took the DSP, the table is ours
static uint16_t dEpoch;     // dspHost_modeEpoch() when it was taken
static char dMode[8] = "-"; // its mode's name
static uint16_t dCount;     // symbols declared
static uint16_t dLoaded;    // symbols sent
static uint16_t dBytesSent; // whole bytes sent (two symbols each)
static int dDangling = -1;  // a symbol waiting for its pair
static uint16_t dCrc;       // CRC of the whole bytes, as FS_CRC
static uint8_t dMaxSym;     // highest symbol value loaded
static uint32_t dPeriodNs;  // symbol period
static uint32_t dRampNs;    // transition
static int32_t dLevels[DSPFSK_MAX_LEVELS2]; // mHz from the carrier
static uint8_t dWidth = 4; // symbol bits: 4 (two a byte) or 8 (feature 2)
static uint8_t dFeature;   // the DSP's FSK feature level at the load
static uint32_t dDspMaxMs; // the ceiling the DSP was given
static uint8_t dNLevels;
static uint16_t dRepeat;
static int32_t dRefc;      // REFC counts from the centre while keyed
static uint32_t dDurMs;    // the play's duration
static uint8_t dEndReason; // the DSP's reason for the last play's end
static uint32_t dPlayed;   // symbols it played
static uint8_t drxBand;
static uint16_t drxDecim;
static uint16_t drxGaps;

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

/** Divide, rounding half away from zero. */
static int32_t divRound(int64_t a, int64_t b)
{
    const bool neg = (a < 0) != (b < 0);
    const int64_t ua = (a < 0) ? -a : a;
    const int64_t ub = (b < 0) ? -b : b;
    const int64_t q = (ua + (ub / 2)) / ub;
    return static_cast<int32_t>(neg ? -q : q);
}

/**
 * A DSP-path key-up: REFC holds the carrier's mean, the DSP's TX DAC on the
 * DV path carries the symbols; the DSP plays its table on its own clock.
 */
static FskEnd runDsp()
{
    Radio &radio = Radio::instance();
    const BandParams &bp = params[static_cast<unsigned>(txBand)];
    const FskCal cal = bandCal(txBand);

    outRefc = -1;
    outDa = INT16_MIN;
    writeLevers(static_cast<uint8_t>(cal.centre + dRefc), 0);

    if (!radio.transmitData(txHz, bp.dvDeviation, true))
        return FskEnd::NOLOCK;

    const long long keyedAt = getTick();
    if (startAt < (keyedAt + SETTLE_MS)) {
        endLateMs = static_cast<uint32_t>(keyedAt + SETTLE_MS - startAt);
        startAt = keyedAt + SETTLE_MS;
    }

    struct dspFskState st;
    uint16_t mark = dspFsk_lastState(&st);
    const uint16_t nakMark = dspFsk_naks(nullptr);
    bool started = false;
    long long deadline = 0;
    FskEnd why = FskEnd::NONE;
    long long now = keyedAt;
    while (why == FskEnd::NONE) {
        sleepUntil(now + 1);
        now = getTick();
        why = keyedCheck(keyedAt, now);
        if (why != FskEnd::NONE)
            break;

        if (!started) {
            if (now < startAt)
                continue;
            state = State::DPLAY;
            started = true;
            deadline = now + dDurMs + DSP_END_MARGIN_MS;
            if (dspFsk_go(dCount, dRepeat) < 0)
                why = FskEnd::DSP;
            continue;
        }

        // The DSP reports the start (playing) and the end (idle, a reason)
        const uint16_t c = dspFsk_lastState(&st);
        if (c != mark) {
            mark = c;
            dPlayed = st.played;
            if ((st.state == 0) && (st.reason != DSPFSK_NONE)) {
                dEndReason = st.reason;
                why = (st.reason == DSPFSK_DONE) ? FskEnd::DONE : FskEnd::DSP;
            }
        }
        if ((why == FskEnd::NONE)
            && ((dspFsk_naks(nullptr) != nakMark) || (now > deadline)))
            why = FskEnd::DSP; // refused, or no end reported
    }

    // The DAC back to zero before the carrier goes: the DSP ramps it
    if (started && (why != FskEnd::DONE)) {
        (void)dspFsk_stop();
        sleepFor(0, 5 + (dRampNs / 1000000u));
    }

    return why;
}

/** Queue a line for SCI5 without blocking; false if it did not fit. */
static bool ringPut(char *ring, size_t &head, size_t tail, const char *line,
                    size_t len)
{
    const size_t used = (head + OUT_RING - tail) % OUT_RING;
    if ((OUT_RING - 1 - used) < len)
        return false;
    for (size_t i = 0; i < len; i++) {
        ring[head] = line[i];
        head = (head + 1) % OUT_RING;
    }
    return true;
}

/** The DSP's narrow discriminator stream: "D <line> <25 samples>". */
static FskEnd runDrx()
{
    static char ring[OUT_RING];
    size_t head = 0;
    size_t tail = 0;
    char line[2 + 5 + (4 * DRX_LINE) + 2];
    int16_t buf[DRX_LINE];
    size_t have = 0;
    uint16_t lineNo = 0;
    uint16_t gaps = 0;
    rxLines = 0;

    long long now = getTick();
    while (!stopAsked) {
        sleepUntil(now + 1);
        now = getTick();

        uint16_t g = 0;
        have += dspFsk_rxRead(&buf[have], DRX_LINE - have, &g);
        if (g != gaps) {
            // Samples lost on the DSP side: say so where it happened
            gaps = g;
            char gl[16];
            const int n = std::snprintf(gl, sizeof(gl), "G %u\r\n", g);
            (void)ringPut(ring, head, tail, gl, static_cast<size_t>(n));
        }
        if (have == DRX_LINE) {
            char *p = line;
            *p++ = 'D';
            *p++ = ' ';
            p = hex4(p, lineNo++);
            *p++ = ' ';
            for (unsigned i = 0; i < DRX_LINE; i++)
                p = hex4(p, static_cast<uint16_t>(buf[i]));
            *p++ = '\r';
            *p++ = '\n';
            // A line that does not fit is dropped whole: a gap in the
            // line numbers
            if (ringPut(ring, head, tail, line, static_cast<size_t>(p - line)))
                rxLines++;
            have = 0;
        }

        while (
            (tail != head)
            && (sci_tryPutc(UPDATE_SCI, static_cast<uint8_t>(ring[tail])) == 0))
            tail = (tail + 1) % OUT_RING;
    }

    while (tail != head) {
        sci_putc(UPDATE_SCI, static_cast<uint8_t>(ring[tail]));
        tail = (tail + 1) % OUT_RING;
    }
    drxGaps = gaps;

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
        dEndReason = DSPFSK_NONE;
        dPlayed = 0;
        if (run == State::RX) {
            why = runRx();
        } else if (run == State::DRX) {
            why = runDrx();
            dspFsk_release();
        } else if (run == State::DARMED) {
            why = runDsp();
            if (Radio::instance().dataKeyed())
                Radio::instance().transmit(0);
            Radio::instance().setRefTrim(txBand, -1);
            dacRx610_write(0, DAC_RX610_MID);
            outRefc = -1;
            outDa = 0;
            // The table stays loaded on the DSP for another fsk dgo; the
            // DSP goes back to M17 (or idle) at fsk drel or the next load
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
        endRx = (run == State::RX) || (run == State::DRX);
        endDsp = (run == State::DARMED);
        endSymbols = endRx  ? rxLines :
                     endDsp ? dPlayed :
                              static_cast<uint32_t>(seq.position());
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
        case 'h':
            if ((value < -MAX_DSP_MHZ) || (value > MAX_DSP_MHZ))
                return -EINVAL;
            p.dspMilliHz = value;
            break;
        case 'v':
            if ((value < -1) || (value > 255))
                return -EINVAL;
            p.dvDeviation = static_cast<int16_t>(value);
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
    std::snprintf(out, n,
                  "fsk par %c k %ld c %u%s d %ld t %u g %d h %ld v %d\r\n",
                  (band == 0) ? 'a' : 'b', static_cast<long>(cal.mHzPerCount),
                  cal.centre, (p.centre < 0) ? " (stock)" : "",
                  static_cast<long>(cal.daMilliHz), cal.tauMs, p.deviation,
                  static_cast<long>(p.dspMilliHz), p.dvDeviation);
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
    if ((s == State::IDLE) || (s == State::CAL) || stopAsked)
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
    if (s == State::DRX) {
        std::snprintf(out, n, "fsk drx %c decim %u\r\n",
                      (drxBand == 0) ? 'a' : 'b', drxDecim);
        return;
    }
    if ((s == State::DARMED) || (s == State::DPLAY)) {
        std::snprintf(
            out, n, "fsk %s %s sym %u x%u hz %lu refc %d max %lu s lvl %d\r\n",
            STATE_NAMES[si], dMode, dCount, dRepeat,
            static_cast<unsigned long>(txHz), static_cast<int>(outRefc),
            static_cast<unsigned long>(maxKeyMs / 1000),
            Radio::instance().txLevel());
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

    if (endDsp) {
        std::snprintf(
            out, n, "FSK END %s sym %lu/%lu ms %lu late %lu dsp %s\r\n",
            END_NAMES[static_cast<unsigned>(endWhy)],
            static_cast<unsigned long>(endSymbols),
            static_cast<unsigned long>(dCount)
                * static_cast<unsigned long>(dRepeat),
            static_cast<unsigned long>(endMs),
            static_cast<unsigned long>(endLateMs),
            DSP_REASONS[(dEndReason <= DSPFSK_NORATE) ? dEndReason : 0]);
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

// ---- the DSP path (dsp_fsk.h) ----------------------------------------------

int fsk_unitId(uint32_t *crc, bool *factory)
{
    const Calibration &cal = Radio::instance().calibration();
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < Calibration::SIZE; i++) {
        c ^= cal.raw[i];
        for (int b = 0; b < 8; b++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    *crc = ~c;
    *factory = cal.valid;
    return 0;
}

int fsk_dspInfo(char *out, size_t n)
{
    struct dspFskState st;
    const int ret = dspFsk_info(&st, DSP_INFO_MS);
    if (ret < 0)
        return ret;

    std::snprintf(out, n,
                  "fsk dsp %s f %u rate %u loaded %u crc %04X cap %u end %s "
                  "played %lu lv %u rx %u drops %u clamps %u und %u%s\r\n",
                  st.state ? "playing" : "idle", st.feature, st.txHz, st.loaded,
                  st.crc, st.capacity,
                  DSP_REASONS[(st.reason <= DSPFSK_NORATE) ? st.reason : 0],
                  static_cast<unsigned long>(st.played), st.nlevels, st.rxRate,
                  st.rxDrops, st.clamps, st.underruns,
                  dspHost_borrowed() ? " held" : "");
    // A line cut short still ends as every console line does
    if ((n >= 3) && (std::strlen(out) == (n - 1))) {
        out[n - 3] = '\r';
        out[n - 2] = '\n';
    }
    return 0;
}

int fsk_dload(const char *mode, uint32_t periodNs, uint32_t rampNs,
              uint32_t count, uint32_t tauMs, uint32_t bits)
{
    if (state != State::IDLE)
        return -EBUSY;
    if ((count == 0) || (tauMs > UINT16_MAX) || (rampNs > periodNs)
        || ((bits != 4) && (bits != 8)))
        return -EINVAL;

    struct dspFskState st;
    int ret = dspFsk_info(&st, DSP_INFO_MS);
    if (ret == -ENOTSUP)
        ret = -ENODEV; // no FSK feature: the same to the host
    if (ret < 0)
        return ret;
    if (count > st.capacity)
        return -ENOSPC;
    // 8-bit symbols (65 tones and more) need the DSP's feature 2
    if ((bits == 8) && (st.feature < DSPFSK_FEATURE_WIDE))
        return -EPROTO;

    // The DSP's ceiling, a little past the main's own: past 65.5 s only
    // with feature 2 (its high half)
    uint32_t maxMs = maxKeyMs + 1000;
    if ((maxMs > UINT16_MAX) && (st.feature < DSPFSK_FEATURE_WIDE))
        maxMs = UINT16_MAX;
    dReady = false;
    ret = dspFsk_txSetup(periodNs, rampNs, static_cast<uint16_t>(tauMs), maxMs,
                         st.feature >= DSPFSK_FEATURE_WIDE);
    if (ret < 0) {
        dspFsk_release();
        return ret;
    }

    std::strncpy(dMode, mode, sizeof(dMode) - 1);
    dMode[sizeof(dMode) - 1] = '\0';
    dCount = static_cast<uint16_t>(count);
    dLoaded = 0;
    dBytesSent = 0;
    dDangling = -1;
    dCrc = 0xFFFF;
    dMaxSym = 0;
    dPeriodNs = periodNs;
    dRampNs = rampNs;
    dWidth = static_cast<uint8_t>(bits);
    dFeature = st.feature;
    dDspMaxMs = maxMs;
    dEpoch = dspHost_modeEpoch();
    dReady = true;
    return 0;
}

/** 8-bit symbols: two hex digits each (0-127), straight to the DSP. */
static int dsym8(const char *hex, size_t len)
{
    if ((len % 2) != 0)
        return -EINVAL;
    const size_t n = len / 2;
    if ((dLoaded + n) > dCount)
        return -ENOSPC;

    uint8_t syms[DSPFSK_LOAD8_MAX];
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        const int v = (hexDigit(hex[2 * i]) << 4) | hexDigit(hex[2 * i + 1]);
        if (v >= DSPFSK_MAX_LEVELS2)
            return -EINVAL;
        syms[k++] = static_cast<uint8_t>(v);
        if (v > dMaxSym)
            dMaxSym = static_cast<uint8_t>(v);
        dCrc = dspFsk_crcByte(dCrc, static_cast<uint8_t>(v));
        if ((k == sizeof(syms)) || (i + 1 == n)) {
            const int ret = dspFsk_load8(dLoaded, syms,
                                         static_cast<uint16_t>(k));
            if (ret < 0)
                return ret;
            dLoaded = static_cast<uint16_t>(dLoaded + k);
            k = 0;
        }
    }
    return dLoaded;
}

int fsk_dsym(const char *hex)
{
    if (state != State::IDLE)
        return -EBUSY;
    if (!dReady)
        return -ENODATA;

    const size_t len = std::strlen(hex);
    if (len == 0)
        return -EINVAL;
    for (size_t i = 0; i < len; i++) {
        if (hexDigit(hex[i]) < 0)
            return -EINVAL;
    }
    if (dWidth == 8)
        return dsym8(hex, len);
    if ((dLoaded + len) > dCount)
        return -ENOSPC;

    // Whole bytes go to the DSP; an odd symbol waits for its pair
    uint8_t packed[DSPFSK_LOAD_MAX / 2];
    size_t nb = 0;
    for (size_t i = 0; i < len; i++) {
        const int d = hexDigit(hex[i]);
        if (d > dMaxSym)
            dMaxSym = static_cast<uint8_t>(d);
        dLoaded++;
        if (dDangling < 0) {
            dDangling = d;
            continue;
        }
        const uint8_t b = static_cast<uint8_t>((dDangling << 4) | d);
        dDangling = -1;
        dCrc = dspFsk_crcByte(dCrc, b);
        packed[nb++] = b;
        if (nb == sizeof(packed)) {
            const int ret = dspFsk_load(static_cast<uint16_t>(dBytesSent * 2),
                                        packed, static_cast<uint16_t>(nb * 2));
            if (ret < 0)
                return ret;
            dBytesSent = static_cast<uint16_t>(dBytesSent + nb);
            nb = 0;
        }
    }
    if (nb != 0) {
        const int ret = dspFsk_load(static_cast<uint16_t>(dBytesSent * 2),
                                    packed, static_cast<uint16_t>(nb * 2));
        if (ret < 0)
            return ret;
        dBytesSent = static_cast<uint16_t>(dBytesSent + nb);
    }

    return dLoaded;
}

/** Send a dangling last symbol, alone in its byte; a later pair resends
 *  that byte whole. */
static int dFlush(uint16_t *crc)
{
    *crc = dCrc;
    if (dDangling < 0)
        return 0;

    const uint8_t b = static_cast<uint8_t>(dDangling << 4);
    *crc = dspFsk_crcByte(dCrc, b);
    return dspFsk_load(static_cast<uint16_t>(dBytesSent * 2), &b, 1);
}

int fsk_dsum(char *out, size_t n)
{
    if (!dReady)
        return -ENODATA;

    uint16_t crc;
    int ret = (dWidth == 8) ? (crc = dCrc, 0) : dFlush(&crc);
    struct dspFskState st;
    if (ret == 0)
        ret = dspFsk_info(&st, DSP_INFO_MS);
    if (ret < 0)
        return ret;

    std::snprintf(out, n, " %u/%u %04X dsp %u %04X", dLoaded, dCount, crc,
                  st.loaded, st.crc);
    return ((st.loaded == dLoaded) && (st.crc == crc)) ? 0 : -EIO;
}

int fsk_dlev(const int32_t *mhz, size_t count, size_t first)
{
    if (state != State::IDLE)
        return -EBUSY;
    // From level 0 (the count starts again), or on from the last one: the
    // table is filled a console line at a time
    if ((count == 0) || ((first + count) > DSPFSK_MAX_LEVELS2)
        || ((first != 0) && (first != dNLevels)))
        return -EINVAL;

    for (size_t i = 0; i < count; i++) {
        if ((mhz[i] < -MAX_OFFSET_HZ * 1000) || (mhz[i] > MAX_OFFSET_HZ * 1000))
            return -EINVAL;
        dLevels[first + i] = mhz[i];
    }
    dNLevels = static_cast<uint8_t>(first + count);
    return dNLevels;
}

int fsk_dgo(uint32_t hz, int32_t refc, uint32_t delayMs, uint32_t repeat)
{
    int ret = txAllowedNow(hz);
    if (ret < 0)
        return ret;
    if (!fskBandAllowed(hz, hz))
        return -EPERM;
    // A digital mode, a PHY self-test or a DSP restart since the load
    // emptied the DSP's table (it shares RAM with the PHY): load it again
    if (dReady && (dEpoch != dspHost_modeEpoch()))
        dReady = false;
    if (!dReady || (dLoaded != dCount) || !dspHost_borrowed())
        return -ENODATA;
    if ((dNLevels == 0) || (dMaxSym >= dNLevels) || (repeat == 0)
        || (repeat > UINT16_MAX))
        return -EINVAL;
    if ((dNLevels > DSPFSK_MAX_LEVELS) && (dFeature < DSPFSK_FEATURE_WIDE))
        return -EPROTO;

    const Band band = bandOf(hz);
    const BandParams &bp = params[static_cast<unsigned>(band)];
    const FskCal cal = bandCal(band);
    if ((bp.dspMilliHz == 0) || ((refc != 0) && (cal.mHzPerCount == 0)))
        return -EDOM; // not calibrated
    if (((cal.centre + refc) < 0) || ((cal.centre + refc) > 255))
        return -ERANGE;

    // Each level as a DAC value; the whole excursion inside the band, a
    // REFC count and a DAC count of rounding either side
    int16_t dac[DSPFSK_MAX_LEVELS2];
    int64_t lo = INT64_MAX;
    int64_t hi = INT64_MIN;
    for (uint8_t i = 0; i < dNLevels; i++) {
        const int32_t v = divRound(dLevels[i], bp.dspMilliHz);
        if ((v < -DAC_MAX) || (v > DAC_MAX))
            return -ERANGE;
        dac[i] = static_cast<int16_t>(v);
        lo = (dLevels[i] < lo) ? dLevels[i] : lo;
        hi = (dLevels[i] > hi) ? dLevels[i] : hi;
    }
    const int64_t k = (cal.mHzPerCount < 0) ? -cal.mHzPerCount :
                                              cal.mHzPerCount;
    const int64_t h = (bp.dspMilliHz < 0) ? -bp.dspMilliHz : bp.dspMilliHz;
    const int64_t centreMhz = static_cast<int64_t>(refc) * cal.mHzPerCount;
    const int64_t loHz = hz + ((centreMhz + lo - k - h) / 1000) - 1;
    const int64_t hiHz = hz + ((centreMhz + hi + k + h) / 1000) + 1;
    if ((loHz < 0) || (hiHz > UINT32_MAX)
        || !fskBandAllowed(static_cast<uint32_t>(loHz),
                           static_cast<uint32_t>(hiHz)))
        return -EPERM;

    const uint64_t us = ((static_cast<uint64_t>(dCount) * repeat * dPeriodNs)
                         + (2 * static_cast<uint64_t>(dRampNs)))
                      / 1000;
    const uint64_t ms = (us + 999) / 1000;
    if (((delayMs + ms + SETTLE_MS) > maxKeyMs) || ((delayMs + ms) > dDspMaxMs))
        return -E2BIG;

    uint16_t crc;
    ret = (dWidth == 8) ? 0 : dFlush(&crc);
    if (ret == 0)
        ret = dspFsk_levels(dac, dNLevels);
    if (ret < 0)
        return ret;

    txHz = hz;
    txBand = band;
    txOffsetMilliHz = static_cast<int32_t>(centreMhz);
    dRefc = refc;
    dRepeat = static_cast<uint16_t>(repeat);
    dDurMs = static_cast<uint32_t>(ms);
    startAt = getTick() + delayMs;
    begin(State::DARMED);
    return static_cast<int>(ms);
}

int fsk_drx(uint8_t band, uint32_t decim)
{
    if (band > 1)
        return -EINVAL;
    if (state != State::IDLE)
        return -EBUSY;
    if ((decim < DRX_MIN_DECIM) || (decim > UINT16_MAX))
        return -EINVAL;

    struct dspFskState st;
    int ret = dspFsk_info(&st, DSP_INFO_MS);
    if (ret == -ENOTSUP)
        ret = -ENODEV;
    if (ret < 0)
        return ret;

    dReady = false; // the table's mode is left
    ret = dspFsk_rxStart(band, static_cast<uint16_t>(decim), false);
    if (ret < 0) {
        dspFsk_release();
        return ret;
    }

    drxBand = band;
    drxDecim = static_cast<uint16_t>(decim);
    begin(State::DRX);
    return static_cast<int>(24000 / decim);
}

int fsk_drel()
{
    if (state != State::IDLE)
        return -EBUSY;

    dReady = false;
    dspFsk_release();
    return 0;
}

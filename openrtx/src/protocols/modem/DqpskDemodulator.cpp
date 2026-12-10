/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/DqpskDemodulator.hpp"
#include <cmath>
#include <cstring>

using namespace Modem;

constexpr uint32_t DqpskDemodulator::SAMPLE_RATE;
constexpr uint32_t DqpskDemodulator::SYMBOL_RATE;
constexpr size_t DqpskDemodulator::SYMBOL_SAMPLES;
constexpr size_t DqpskDemodulator::HALF_SAMPLES;
constexpr size_t DqpskDemodulator::RING;
constexpr size_t DqpskDemodulator::CHUNK;
constexpr size_t DqpskDemodulator::ACQ_SYMBOLS;
constexpr unsigned DqpskDemodulator::MEAN_SHIFT;
constexpr uint32_t DqpskDemodulator::ACQ_RESIDUAL_MAX;
constexpr size_t DqpskDemodulator::ACQ_LOOK;
constexpr uint32_t DqpskDemodulator::ACQ_LOOK_STEP;
constexpr uint32_t DqpskDemodulator::ACQ_LOOK_MAX;
constexpr uint32_t DqpskDemodulator::LOSS_RESIDUAL;
constexpr uint32_t DqpskDemodulator::TIMING_WINDOW;
constexpr uint32_t DqpskDemodulator::OFFSET_WINDOW;
constexpr int64_t DqpskDemodulator::OFFSET_GAIN_ONE;
constexpr uint32_t DqpskDemodulator::LOSS_SYMBOLS;
constexpr uint32_t DqpskDemodulator::QUIET_SYMBOLS;
constexpr size_t DqpskDemodulator::BURST_SUM;
constexpr size_t DqpskDemodulator::BURST_LENGTH;
constexpr size_t DqpskDemodulator::BURST_MARGIN;
constexpr size_t DqpskDemodulator::BURST_SLACK;
constexpr size_t DqpskDemodulator::BURST_BEFORE;
constexpr size_t DqpskDemodulator::BURST_PERIOD;
constexpr uint8_t DqpskDemodulator::BURST_SLOTS;
constexpr size_t DqpskDemodulator::BURST_EDGE;
constexpr size_t DqpskDemodulator::BURST_WINDOW;
constexpr size_t DqpskDemodulator::BURST_WAIT;
constexpr int32_t DqpskDemodulator::BURST_THRESHOLD;
constexpr uint32_t DqpskDemodulator::BURST_RESIDUAL_MAX;
constexpr uint32_t DqpskDemodulator::BURST_RESIDUAL_GOOD;
constexpr uint32_t DqpskDemodulator::BURST_RESIDUAL_FAR;
constexpr uint32_t DqpskDemodulator::BURST_RESIDUAL_NONE;
constexpr uint32_t DqpskDemodulator::BURST_PART_MAX;
constexpr size_t DqpskDemodulator::BURST_PARTS;
constexpr uint16_t DqpskDemodulator::BURST_OUTER_MIN;
constexpr uint8_t DqpskDemodulator::BURST_UNPROVEN;
constexpr size_t DqpskDemodulator::BURST_HOLD;
constexpr size_t DqpskDemodulator::BURST_BACKLOG;

/* Phase units of the front end per turn */
static constexpr int64_t TURN = 1 << 24;

/* Symbols at the start of a stretch left out of its score */
static constexpr size_t SCORE_SKIP = 8;

/* The long-run mean of the burst watch moves by 2^-n a sample */
static constexpr unsigned PRIOR_SHIFT = 16;
static constexpr uint8_t PRIOR_SHIFT_FIRST = 10;

/* The weights of the burst watch: their number and their fixed point */
static constexpr size_t BURST_TAPS = 6;
static constexpr unsigned TAP_SHIFT = 12;

DqpskDemodulator::DqpskDemodulator() :
    cal(nullptr), timingSum{ 0, 0, 0 }, offsetSum{ 0, 0, 0 }, offsetCount(0),
    offsetHz(0), written(0), nextSymbol(0), symbols(0), acquired(0), poor(0),
    timingCount(0), meanHalf(0), timing(Timing::CONTINUOUS),
    state(State::ACQUIRE), offsetNew(false)
{
}

DqpskDemodulator::~DqpskDemodulator()
{
}

void DqpskDemodulator::init(const struct dqpskCalibration &calibration,
                            const Timing timing)
{
    cal = &calibration;
    biasHalf = static_cast<int32_t>((static_cast<int64_t>(cal->biasHz) * TURN)
                                    / (2 * SYMBOL_RATE));
    this->timing = timing;
    phase = std::make_unique<int32_t[]>(RING);
    if (timing == Timing::BURST) {
        watch = std::make_unique<struct burstWatch>();
        for (size_t i = 0; i < watch->cosine.size(); i++) {
            float turn = static_cast<float>(i) / watch->cosine.size();
            watch->cosine[i] = static_cast<int8_t>(
                lrintf(127.0f * cosf(2.0f * 3.14159265f * turn)));
        }
        watch->prior = biasHalf;
        watch->priorShift = PRIOR_SHIFT_FIRST;
    }
    frontEnd.init(cal->hzPerLsbQ16, SAMPLE_RATE);
    detector.init(cal->table);
    acquired = 0;
    reset();
}

void DqpskDemodulator::terminate()
{
    detector.terminate();
    watch.reset();
    phase.reset();
}

void DqpskDemodulator::reset()
{
    frontEnd.reset();
    detector.reload();
    detector.reset();
    written = 0;
    nextSymbol = 0;
    symbols = 0;
    poor = 0;
    quiet = 0;
    timingCount = 0;
    timingSum[0] = timingSum[1] = timingSum[2] = 0;
    offsetCount = 0;
    offsetSum[0] = offsetSum[1] = offsetSum[2] = 0;
    offsetHz = 0;
    offsetNew = false;
    meanHalf = biasHalf;
    state = State::ACQUIRE;

    if (watch) {
        watch->used.fill(0);
        watch->kept.fill(0);
        watch->sumCos.fill(0);
        watch->sumSin.fill(0);
        watch->scanned = (BURST_TAPS + 1) * HALF_SAMPLES;
        watch->emitted = 0;
        watch->triggerAt = 0;
        watch->timing = 0;
        watch->bestTiming = 0;
        watch->bestSize = 0;
        watch->pending = false;
        watch->again = false;
        watch->slots = 0;
        watch->slotAt = 0;
        watch->slotMean = 0;
        watch->unproven = 0;
    }
}

int32_t DqpskDemodulator::meanHz() const
{
    return static_cast<int32_t>(
        (static_cast<int64_t>(meanHalf) * 2 * SYMBOL_RATE) / TURN);
}

int32_t DqpskDemodulator::lag(const int32_t bits) const
{
    const int32_t ratio = DiffPhaseFrontEnd::INTERPOLATION;
    int32_t symbols = bits / 2;
    int32_t fine;

    if (watch != nullptr) {
        // The soft bits given so far reach a sample that is kept
        fine = static_cast<int32_t>(written - watch->emitted);
    } else {
        // The detector gives a symbol when it has seen those that follow
        symbols += static_cast<int32_t>(MlseDetector::LATENCY);
        fine = static_cast<int32_t>(written - nextSymbol);
    }
    fine += symbols * static_cast<int32_t>(SYMBOL_SAMPLES);

    return (fine + (ratio / 2)) / ratio;
}

bool DqpskDemodulator::carrierOffset(int32_t &hz)
{
    bool fresh = offsetNew;
    hz = offsetHz;
    offsetNew = false;
    return fresh;
}

void DqpskDemodulator::signalOk()
{
    poor = 0;
    quiet = 0;

    if (watch)
        watch->unproven = 0;
}

size_t DqpskDemodulator::silence(int8_t *soft, const uint32_t samples)
{
    const size_t bits = 2 * (samples / SYMBOL_SAMPLES);
    memset(soft, 0, bits);
    return bits;
}

int16_t DqpskDemodulator::observe(const uint32_t start,
                                  const unsigned half) const
{
    uint32_t a = start + half * HALF_SAMPLES;
    uint32_t from = static_cast<uint32_t>(phase[a % RING]);
    uint32_t to = static_cast<uint32_t>(phase[(a + HALF_SAMPLES) % RING]);
    int32_t change = static_cast<int32_t>(to - from) - meanHalf;
    return static_cast<int16_t>(change >> DiffPhaseFrontEnd::PHASE_SHIFT);
}

size_t DqpskDemodulator::detectWindow(const uint32_t start, const size_t count,
                                      int8_t *soft, const size_t skip)
{
    struct mlseSymbol symbol;
    size_t bits = 0;
    size_t given = 0;

    detector.reset();
    symbols = 0;
    for (size_t i = 0; i < count; i++) {
        uint32_t at = start + i * SYMBOL_SAMPLES;
        starts[symbols % starts.size()] = at;
        symbols++;
        if (!detector.step(observe(at, 0), observe(at, 1), symbol))
            continue;

        if (given >= skip) {
            soft[bits++] = symbol.soft[0];
            soft[bits++] = symbol.soft[1];
        }
        given++;
    }

    return bits;
}

uint32_t DqpskDemodulator::scoreWindow(const uint32_t start, const size_t count,
                                       const size_t from, int32_t *meanError)
{
    struct mlseSymbol symbol;
    uint32_t sum = 0;
    int32_t error = 0;
    int32_t scored = 0;
    size_t given = 0;

    detector.setAdaptation(false);
    detector.reset();
    for (size_t i = 0; i < count; i++) {
        uint32_t at = start + i * SYMBOL_SAMPLES;
        if (!detector.step(observe(at, 0), observe(at, 1), symbol))
            continue;

        if (given >= from) {
            sum += symbol.residual >> 4;
            error += symbol.error[0] + symbol.error[1];
            scored++;
        }
        given++;
    }
    detector.setAdaptation(true);

    if (scored == 0)
        return UINT32_MAX;

    if (meanError != nullptr)
        *meanError = (error * (1 << DiffPhaseFrontEnd::PHASE_SHIFT))
                   / (2 * scored);

    return (sum / scored) << 4;
}

size_t DqpskDemodulator::acquire(int8_t *soft)
{
    const uint32_t span = ACQ_SYMBOLS * SYMBOL_SAMPLES;

    /* The mean over the window, the phase it starts at left aside */
    uint32_t from = static_cast<uint32_t>(phase[nextSymbol % RING]);
    uint32_t to = static_cast<uint32_t>(phase[(nextSymbol + span) % RING]);
    meanHalf = static_cast<int32_t>(to - from)
             / static_cast<int32_t>(2 * ACQ_SYMBOLS);

    /*
     * A short look at every other timing tells noise from a signal, at a
     * fraction of what the whole search costs, and where a signal is worth
     * the search. Most of the time there is no signal.
     */
    uint32_t look = UINT32_MAX;
    uint32_t lookAt = 0;
    for (uint32_t tau = 0; tau < SYMBOL_SAMPLES; tau += ACQ_LOOK_STEP) {
        uint32_t r = scoreWindow(nextSymbol + tau, ACQ_LOOK, SCORE_SKIP,
                                 nullptr);
        if (r < look) {
            look = r;
            lookAt = tau;
        }
    }
    if (look > ACQ_LOOK_MAX) {
        nextSymbol += span;
        detector.reset();
        return silence(soft, span);
    }

    /* The whole window, at that timing and at the ones next to it */
    uint32_t best = UINT32_MAX;
    uint32_t bestAt = 0;
    for (uint32_t i = 0; i < (2 * ACQ_LOOK_STEP) - 1; i++) {
        uint32_t tau = (lookAt + SYMBOL_SAMPLES + i + 1 - ACQ_LOOK_STEP)
                     % SYMBOL_SAMPLES;
        uint32_t r = scoreWindow(nextSymbol + tau, ACQ_SYMBOLS, SCORE_SKIP,
                                 nullptr);
        if (r < best) {
            best = r;
            bestAt = tau;
        }
    }

    /* Too far from anything in the table: this is not a signal */
    if (best > ACQ_RESIDUAL_MAX) {
        nextSymbol += span / 2;
        detector.reset();
        return silence(soft, span / 2);
    }

    size_t bits = detectWindow(nextSymbol + bestAt, ACQ_SYMBOLS, soft, 0);
    nextSymbol += bestAt + span;
    state = State::TRACK;
    acquired++;
    poor = 0;
    quiet = 0;
    timingCount = 0;
    timingSum[0] = timingSum[1] = timingSum[2] = 0;
    return bits;
}

void DqpskDemodulator::supervise(const struct mlseSymbol &symbol)
{
    /* The mean follows the error left by the detected symbols */
    meanHalf += (symbol.error[0] + symbol.error[1])
             >> (MEAN_SHIFT + 1 - DiffPhaseFrontEnd::PHASE_SHIFT);

    /*
     * Timing: the same symbol, observed a sample early and a sample late,
     * against the calibration, see MlseDetector::referenceError().
     */
    uint32_t at = starts[(symbols - 1 - MlseDetector::LATENCY) % starts.size()];
    uint16_t pattern = detector.lastPattern();
    for (int d = -1; d <= 1; d++)
        timingSum[d + 1] += MlseDetector::referenceError(
            cal->table, pattern, observe(at + d, 0), observe(at + d, 1));

    if (++timingCount >= TIMING_WINDOW) {
        uint64_t margin = timingSum[1] - (timingSum[1] >> 5);
        if ((timingSum[0] < margin) && (timingSum[0] <= timingSum[2]))
            nextSymbol -= 1;
        else if (timingSum[2] < margin)
            nextSymbol += 1;
        timingCount = 0;
        timingSum[0] = timingSum[1] = timingSum[2] = 0;
    }

    estimateOffset(pattern, at);

    if (detector.meanResidual() > LOSS_RESIDUAL)
        poor++;
    else
        poor = 0;
}

void DqpskDemodulator::estimateOffset(const uint16_t pattern, const uint32_t at)
{
    if (cal->below == nullptr)
        return;

    const int16_t first = observe(at, 0);
    const int16_t second = observe(at, 1);
    const int16_t *tables[3] = { cal->below, cal->table, cal->above };
    for (size_t i = 0; i < 3; i++)
        offsetSum[i] += MlseDetector::referenceError(tables[i], pattern, first,
                                                     second);

    if (++offsetCount < OFFSET_WINDOW)
        return;

    /* The lowest point of the parabola through the three errors */
    int64_t below = static_cast<int64_t>(offsetSum[0]);
    int64_t centre = static_cast<int64_t>(offsetSum[1]);
    int64_t above = static_cast<int64_t>(offsetSum[2]);
    int64_t bend = below - 2 * centre + above;
    int64_t hz;
    if (bend > 0)
        hz = (cal->offsetStepHz * (below - above)) / (2 * bend);
    else
        hz = (below < above) ? -cal->offsetStepHz : cal->offsetStepHz;
    if (hz > cal->offsetStepHz)
        hz = cal->offsetStepHz;
    if (hz < -cal->offsetStepHz)
        hz = -cal->offsetStepHz;
    hz = (hz * cal->offsetGainQ8) / OFFSET_GAIN_ONE;

    offsetHz = static_cast<int32_t>(hz);
    offsetNew = true;
    offsetCount = 0;
    offsetSum[0] = offsetSum[1] = offsetSum[2] = 0;
}

size_t DqpskDemodulator::track(int8_t *soft)
{
    struct mlseSymbol symbol;
    size_t bits = 0;

    /* A symbol and the sample after it, for the late observation */
    while ((written - nextSymbol) > (SYMBOL_SAMPLES + 1)) {
        uint32_t at = nextSymbol;
        starts[symbols % starts.size()] = at;
        symbols++;
        nextSymbol += SYMBOL_SAMPLES;
        if (!detector.step(observe(at, 0), observe(at, 1), symbol))
            continue;

        soft[bits++] = symbol.soft[0];
        soft[bits++] = symbol.soft[1];
        supervise(symbol);
        quiet++;
        if ((poor > LOSS_SYMBOLS) || (quiet > QUIET_SYMBOLS)) {
            // What the table learnt of a signal that is gone, or of one
            // followed at a wrong timing, is not for the next search
            detector.reload();
            state = State::ACQUIRE;
            break;
        }
    }

    return bits;
}

size_t DqpskDemodulator::fillGap(const uint32_t upTo, int8_t *soft)
{
    size_t gap = (upTo - watch->emitted) / SYMBOL_SAMPLES;
    for (size_t i = 0; i < 2 * gap; i++)
        soft[i] = 0;
    watch->emitted += gap * SYMBOL_SAMPLES;
    return 2 * gap;
}

void DqpskDemodulator::profileWindow(const uint32_t start, const size_t count,
                                     struct symbolFit *fit)
{
    struct mlseSymbol symbol;
    size_t given = 0;

    detector.setAdaptation(false);
    detector.reset();
    for (size_t i = 0; i < count + MlseDetector::LATENCY; i++) {
        uint32_t at = start + i * SYMBOL_SAMPLES;
        if (!detector.step(observe(at, 0), observe(at, 1), symbol))
            continue;

        uint32_t r = symbol.residual >> 4;
        fit[given].residual = static_cast<uint16_t>((r > 0xFFFF) ? 0xFFFF : r);
        fit[given].error =
            static_cast<int16_t>((symbol.error[0] + symbol.error[1]) / 2);
        fit[given].outer = (symbol.symbol == 0) || (symbol.symbol == 3);
        given++;
    }
    detector.setAdaptation(true);
}

struct DqpskDemodulator::burstFit
DqpskDemodulator::fitBurst(const uint32_t first, const size_t count)
{
    const size_t core = BURST_LENGTH - 2 * BURST_EDGE;
    struct symbolFit *fit = watch->fit.data();

    struct burstFit found = { UINT32_MAX, UINT32_MAX, first, 0, 0, 0 };

    profileWindow(first, count, fit);

    /* The lowest sum over a run as long as a burst less its ramps */
    uint32_t lowest = UINT32_MAX;
    uint32_t sum = 0;
    for (size_t i = 0; i < count; i++) {
        sum += fit[i].residual;
        if (i < (core - 1))
            continue;
        if (sum < lowest)
            lowest = sum;
        sum -= fit[i - (core - 1)].residual;
    }

    /*
     * Of two bursts in the stretch, the earlier one: the first run that is
     * nearly as good, moved on to where it fits best.
     */
    const uint32_t limit = lowest + (lowest >> 1);
    uint32_t chosen = UINT32_MAX;
    size_t chosenAt = 0;
    int32_t error = 0;
    sum = 0;
    for (size_t i = 0; i < count; i++) {
        sum += fit[i].residual;
        error += fit[i].error;
        if (i < (core - 1))
            continue;
        if (sum > limit) {
            if (chosen != UINT32_MAX)
                break;
        } else if (sum < chosen) {
            size_t from = i - (core - 1);
            size_t lead = BURST_EDGE + BURST_MARGIN;
            if (from < lead)
                from = lead;
            chosen = sum;
            chosenAt = i - (core - 1);
            found.start = first + (from - lead) * SYMBOL_SAMPLES;
            found.correction = (error * (1 << DiffPhaseFrontEnd::PHASE_SHIFT))
                             / static_cast<int32_t>(core);
        }
        sum -= fit[i - (core - 1)].residual;
        error -= fit[i - (core - 1)].error;
    }

    /*
     * A stretch that is part burst and part noise can fit as well overall
     * as a whole burst in noise does. Its worst part gives it away.
     */
    const size_t part = core / BURST_PARTS;
    uint32_t worst = 0;
    for (size_t k = 0; k < BURST_PARTS; k++) {
        sum = 0;
        for (size_t i = 0; i < part; i++) {
            sum += fit[chosenAt + k * part + i].residual;
            found.outer += fit[chosenAt + k * part + i].outer;
        }
        if (sum > worst)
            worst = sum;
    }

    found.residual = (lowest / core) << 4;
    found.worst = (worst / part) << 4;
    return found;
}

size_t DqpskDemodulator::searchBurst(const uint32_t first, const size_t count,
                                     const bool anyTiming, int8_t *soft)
{
    struct burstWatch &w = *watch;
    const uint32_t grid = first - (first % SYMBOL_SAMPLES) + SYMBOL_SAMPLES;
    const size_t tries = anyTiming ? (2 + SYMBOL_SAMPLES) : 1;
    struct burstFit best = { UINT32_MAX, UINT32_MAX, first, 0, 0, 0 };
    uint8_t tried = 0;

    /*
     * The timing of the last burst, or with any timing: what the watch
     * points at, the last burst's, then all the others, until one fits.
     */
    for (size_t i = 0; i < tries; i++) {
        uint8_t tau = w.timing;
        if (anyTiming && (i == 0))
            tau = w.bestTiming;
        else if (i > 1)
            tau = static_cast<uint8_t>(i - 2);
        if (tried & (1 << tau))
            continue;
        tried |= static_cast<uint8_t>(1 << tau);

        struct burstFit fit = fitBurst(grid + tau, count - 2);
        fit.tau = tau;
        if (fit.residual < best.residual)
            best = fit;
        if (best.residual <= BURST_RESIDUAL_GOOD)
            break;

        /*
         * The first timing tried is within a sample of a burst's: the
         * transmitter's own in one of its slots, else where the sum was
         * largest. What fits nothing there is no burst, and what fits badly
         * gets no better far from there: the timings next to it are enough.
         * Most searches end here, and most of the time goes into them.
         */
        if (i == 0) {
            const uint32_t none = anyTiming ? BURST_RESIDUAL_NONE :
                                              BURST_RESIDUAL_FAR;
            if (fit.residual > none)
                return 0;
            if (fit.residual > BURST_RESIDUAL_FAR)
                break;
        }
    }

    /*
     * A bad fit there is a burst only if its transmitter is off frequency,
     * by what the fit says: if taking that out does not help, nothing will.
     */
    if (best.residual > BURST_RESIDUAL_FAR) {
        meanHalf += best.correction;
        struct burstFit fit = fitBurst(grid + best.tau, count - 2);
        fit.tau = best.tau;
        if (fit.residual > BURST_RESIDUAL_FAR) {
            meanHalf -= best.correction;
            return 0;
        }
        best = fit;
    }

    /* The timings next to it, as long as they fit better */
    for (int step = -1; step <= 1; step += 2) {
        for (;;) {
            uint8_t tau = static_cast<uint8_t>(
                (best.tau + SYMBOL_SAMPLES + step) % SYMBOL_SAMPLES);
            if (tried & (1 << tau))
                break;
            tried |= static_cast<uint8_t>(1 << tau);

            struct burstFit fit = fitBurst(grid + tau, count - 2);
            fit.tau = tau;
            if (fit.residual >= best.residual)
                break;
            best = fit;
        }
    }

    /*
     * A transmitter off frequency fits badly until its offset is taken out:
     * what the first fit found of it is enough for a second to tell.
     */
    if (best.residual > BURST_RESIDUAL_GOOD) {
        meanHalf += best.correction;
        struct burstFit fit = fitBurst(grid + best.tau, count - 2);
        fit.tau = best.tau;
        if (fit.residual < best.residual)
            best = fit;
        else
            meanHalf -= best.correction;
    }
    if ((best.residual > BURST_RESIDUAL_MAX) || (best.worst > BURST_PART_MAX))
        return 0;

    /*
     * Half the symbols of a burst are the larger phase changes. A carrier
     * without modulation fits as small ones, back and forth.
     */
    if (best.outer < BURST_OUTER_MIN)
        return 0;
    meanHalf += best.correction;
    w.timing = best.tau;
    const uint32_t start = best.start;

    /* Onto the bit clock: erasures up to the burst, or drop what overlaps */
    const size_t length = BURST_LENGTH + 2 * BURST_MARGIN;
    size_t bits = 0;
    size_t skip = 0;
    if (static_cast<int32_t>(start - w.emitted) >= 0) {
        bits = fillGap(start + SYMBOL_SAMPLES / 2, soft);
    } else {
        skip = (w.emitted - start + SYMBOL_SAMPLES / 2) / SYMBOL_SAMPLES;
        if (skip >= length)
            return 0;
    }

    /*
     * The table goes on learning from burst to burst: it takes many bursts
     * to learn a transmitter, and the first ones after a pause, which set
     * up a call or carry a message, cannot wait for it. Bursts that go on
     * not decoding, of another station or of noise taken for bursts, have
     * it start from the calibration again.
     */
    if (++w.unproven > BURST_UNPROVEN) {
        w.unproven = 0;
        detector.reload();
    }
    bits += detectWindow(start, length + MlseDetector::LATENCY, &soft[bits],
                         skip);
    w.emitted = start + length * SYMBOL_SAMPLES;
    state = State::TRACK;
    nextSymbol = start;
    acquired++;

    /* The transmitter's next slots are where to look without being told */
    w.slotAt = start + BURST_PERIOD * SYMBOL_SAMPLES;
    w.slotMean = meanHalf;
    w.slots = BURST_SLOTS;
    forgetBurst(w.emitted);
    return bits;
}

size_t DqpskDemodulator::detectBurst(int8_t *soft)
{
    struct burstWatch &w = *watch;

    /*
     * The burst that set the watch off ends at most its own length after.
     * It may have ended some time before, when the watch was busy with
     * something else. Nothing that was detected already is looked at again.
     */
    uint32_t first = w.triggerAt - BURST_BEFORE * SYMBOL_SAMPLES;
    if (static_cast<int32_t>(w.emitted - first) > 0)
        first = w.emitted;
    size_t count = (w.triggerAt - first) / SYMBOL_SAMPLES + BURST_LENGTH
                 + BURST_SLACK;

    /*
     * Start from the long-run mean, which is the receiver's own bias: the
     * transmitter's carrier offset adds to it, and the error the detected
     * symbols leave tells by how much.
     */
    meanHalf = w.prior;
    return searchBurst(first, count, true, soft);
}

size_t DqpskDemodulator::detectSlot(int8_t *soft)
{
    struct burstWatch &w = *watch;

    /* A burst, with its margins, where the slots found so far put one */
    uint32_t first = w.slotAt - BURST_SLACK * SYMBOL_SAMPLES;
    size_t count = BURST_LENGTH + 2 * (BURST_MARGIN + BURST_SLACK);
    if (static_cast<int32_t>(w.emitted - first) > 0) {
        uint32_t late = (w.emitted - first) / SYMBOL_SAMPLES + 1;
        if (late > (2 * BURST_SLACK))
            return 0;
        first += late * SYMBOL_SAMPLES;
        count -= late;
    }

    meanHalf = w.slotMean;
    return searchBurst(first, count, false, soft);
}

void DqpskDemodulator::forgetBurst(const uint32_t end)
{
    struct burstWatch &w = *watch;

    /* Every symbol in the sums that ended by then: all those not after */
    for (size_t tau = 0; tau < SYMBOL_SAMPLES; tau++) {
        w.sumCos[tau] = 0;
        w.sumSin[tau] = 0;
    }
    for (uint32_t n = w.scanned; static_cast<int32_t>(n - end) > 0; n--) {
        size_t tau = n % SYMBOL_SAMPLES;
        size_t slot = ((n / SYMBOL_SAMPLES) % BURST_SUM) * SYMBOL_SAMPLES + tau;
        w.sumCos[tau] += w.cosine[w.angle[slot]];
        w.sumSin[tau] += w.cosine[static_cast<uint8_t>(w.angle[slot] - 64)];
        w.kept[slot / 8] |= static_cast<uint8_t>(1 << (slot % 8));
    }
    for (size_t i = 0; i < w.kept.size(); i++) {
        w.used[i] &= w.kept[i];
        w.kept[i] = 0;
    }
}

size_t DqpskDemodulator::scanBursts(int8_t *soft)
{
    struct burstWatch &w = *watch;
    const int64_t threshold = static_cast<int64_t>(BURST_THRESHOLD)
                            * BURST_THRESHOLD;
    size_t bits = 0;

    for (; w.scanned < written; w.scanned++) {
        const uint32_t n = w.scanned;
        const size_t tau = n % SYMBOL_SAMPLES;

        /*
         * The long-run mean, then the phase change of the symbol that ended
         * a symbol ago, guessed from the half symbols around it.
         */
        uint32_t d = static_cast<uint32_t>(phase[n % RING])
                   - static_cast<uint32_t>(phase[(n - HALF_SAMPLES) % RING]);
        w.prior += (static_cast<int32_t>(d) - w.prior) >> w.priorShift;
        if ((w.priorShift < PRIOR_SHIFT)
            && ((n & ((2u << w.priorShift) - 1)) == 0))
            w.priorShift++;

        int64_t guess = 0;
        for (size_t i = 0; i < BURST_TAPS; i++) {
            uint32_t to = n - (BURST_TAPS - 1 - i) * HALF_SAMPLES;
            uint32_t half =
                static_cast<uint32_t>(phase[to % RING])
                - static_cast<uint32_t>(phase[(to - HALF_SAMPLES) % RING]);
            guess += static_cast<int64_t>(static_cast<int32_t>(half) - w.prior)
                   * cal->burstTaps[i];
        }
        int16_t symbol = static_cast<int16_t>(
            guess >> (TAP_SHIFT + DiffPhaseFrontEnd::PHASE_SHIFT));

        /* Its fourfold angle replaces the oldest one in the sum */
        uint8_t now = static_cast<uint8_t>(static_cast<uint16_t>(symbol * 4)
                                           >> 8);
        size_t slot = ((n / SYMBOL_SAMPLES) % BURST_SUM) * SYMBOL_SAMPLES + tau;
        uint8_t mask = static_cast<uint8_t>(1 << (slot % 8));
        if (w.used[slot / 8] & mask) {
            uint8_t old = w.angle[slot];
            w.sumCos[tau] -= w.cosine[old];
            w.sumSin[tau] -= w.cosine[static_cast<uint8_t>(old - 64)];
        }
        w.used[slot / 8] |= mask;
        w.angle[slot] = now;
        w.sumCos[tau] += w.cosine[now];
        w.sumSin[tau] += w.cosine[static_cast<uint8_t>(now - 64)];

        int64_t c = w.sumCos[tau];
        int64_t s = w.sumSin[tau];
        int64_t size = c * c + s * s;
        if (!w.pending && (size > threshold)) {
            w.pending = true;
            w.triggerAt = n;
            w.bestSize = 0;
        }
        if (w.pending && (size > w.bestSize)) {
            w.bestSize = size;
            w.bestTiming = static_cast<uint8_t>(tau);
        }

        /* No search goes further back than this: the bit clock moves on */
        if ((n - w.emitted) > (BURST_BACKLOG * SYMBOL_SAMPLES))
            bits += fillGap(n - BURST_HOLD * SYMBOL_SAMPLES, &soft[bits]);

        /* A slot of a transmitter heard before is over: look into it */
        if ((w.slots > 0)
            && (static_cast<int32_t>(n - w.slotAt)
                >= static_cast<int32_t>(BURST_WAIT * SYMBOL_SAMPLES))) {
            uint32_t before = acquired;
            bits += detectSlot(&soft[bits]);
            if (acquired == before) {
                w.slotAt += BURST_PERIOD * SYMBOL_SAMPLES;
                w.slots--;
            } else if (static_cast<int32_t>(w.emitted - w.triggerAt) > 0) {
                w.pending = false;
                w.again = false;
            }
        }

        if (w.pending) {
            /* Wait until the burst has ended and the detector is past it */
            if ((n - w.triggerAt) < (BURST_WAIT * SYMBOL_SAMPLES))
                continue;
            uint32_t before = acquired;
            bits += detectBurst(&soft[bits]);
            if (acquired != before) {
                w.pending = false;
                w.again = false;
            } else if (!w.again) {
                /*
                 * No burst lies whole in the stretch searched. One that
                 * began in it does in the stretch after: search that too.
                 */
                w.triggerAt += BURST_LENGTH * SYMBOL_SAMPLES;
                w.again = true;
            } else {
                w.pending = false;
                w.again = false;
            }
        }
    }

    return bits;
}

size_t DqpskDemodulator::process(const int16_t *in, const size_t len,
                                 int8_t *soft)
{
    const uint32_t window = (ACQ_SYMBOLS + 2) * SYMBOL_SAMPLES;
    size_t bits = 0;
    size_t done = 0;

    while (done < len) {
        /* Into the ring, a part at a time and up to where it wraps */
        size_t at = written % RING;
        size_t n = (RING - at) / DiffPhaseFrontEnd::INTERPOLATION;
        if (n > CHUNK)
            n = CHUNK;
        if (n > (len - done))
            n = len - done;
        if (n == 0) {
            /* Less than an input sample to the end: go through a spare */
            int32_t spare[DiffPhaseFrontEnd::INTERPOLATION];
            frontEnd.process(&in[done], 1, spare);
            for (size_t i = 0; i < DiffPhaseFrontEnd::INTERPOLATION; i++)
                phase[(written + i) % RING] = spare[i];
            n = 1;
        } else {
            frontEnd.process(&in[done], n, &phase[at]);
        }
        written += n * DiffPhaseFrontEnd::INTERPOLATION;
        done += n;

        if (timing == Timing::BURST) {
            bits += scanBursts(&soft[bits]);
            continue;
        }

        for (;;) {
            if (state == State::TRACK) {
                bits += track(&soft[bits]);
                if (state == State::TRACK)
                    break;
            }
            if ((written - nextSymbol) < window)
                break;
            bits += acquire(&soft[bits]);
        }
    }

    return bits;
}

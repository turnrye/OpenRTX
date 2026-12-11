/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Build the calibration of the pi/4-DQPSK demodulator for a receiver, from
 * a capture of its discriminator output while it received a known signal:
 * the gain of the discriminator, its mean, and the table of what the
 * receiver gives for every run of five symbols.
 *
 * The known signal is one that repeats, and its bits are given as a file of
 * one bit per byte holding one period, as libtetra's tetra_tmo_gen -b writes
 * it.
 */

#include <getopt.h>

#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "protocols/modem/DiffPhaseFrontEnd.hpp"
#include "protocols/modem/MlseDetector.hpp"

using namespace Modem;

static constexpr size_t SYMBOL_SAMPLES = 8;
static constexpr size_t HALF_SAMPLES = 4;
static constexpr double SAMPLE_RATE = 48000.0;
static constexpr double SYMBOL_RATE = 18000.0;
static constexpr double TURN = 16777216.0;
static constexpr double PI = 3.14159265358979323846;
static constexpr size_t SPAN = 2;
static constexpr size_t ALIGN_SYMBOLS = 2000;
static constexpr size_t GAIN_RUN = 8;

/* Phase change of each symbol index, in units of pi/4 */
static constexpr int VALUE[4] = { -3, -1, 1, 3 };

/* Symbol index of each dibit: 00 +1, 01 +3, 10 -1, 11 -3 */
static constexpr uint8_t DIBIT_INDEX[4] = { 2, 3, 1, 0 };

struct capture {
    std::vector<int32_t> phase; ///< Front end output.
    std::vector<uint8_t> ref;   ///< Known symbols, one period.
    double radPerUnit;          ///< Radians per phase unit, gain included.
    double meanHalf;            ///< Mean per half symbol, phase units.
};

struct fit {
    std::vector<double> table; ///< Radians, 2 per pattern.
    double residual;           ///< Mean squared error per symbol, rad^2.
    size_t unseen;             ///< Patterns the capture never showed.
};

static double wrap(double p)
{
    return p - 2.0 * PI * std::floor((p + PI) / (2.0 * PI));
}

static void printHelp()
{
    puts("Usage: dqpsk_caltable [options] capture.s16 bits");
    puts("  capture.s16  discriminator samples, 48 kHz, 16 bit");
    puts("  bits         one period of the known signal, one bit per byte");
    puts("Options:");
    puts("  -g hz    deviation of one LSB, first guess (default 0.61)");
    puts("  -G       keep the gain given by -g: do not measure it");
    puts("  -s sec   skip at the start of the capture (default 0.5)");
    puts("  -r file  centre table (binary): build a table for a carrier");
    puts("           offset, at the timing a receiver with it would take");
    puts("  -o file  write the table, 2048 little endian 16 bit values");
    puts("  -c name  write the table as a C++ array of that name to stdout");
}

static bool readFile(const char *path, std::vector<uint8_t> &data)
{
    FILE *f = fopen(path, "rb");
    if (f == nullptr)
        return false;
    uint8_t block[65536];
    size_t n;
    while ((n = fread(block, 1, sizeof(block), f)) > 0)
        data.insert(data.end(), block, block + n);
    fclose(f);
    return true;
}

/**
 * Phase change over half a symbol, in radians, mean removed.
 */
static double observe(const struct capture &c, size_t start, unsigned half)
{
    size_t a = start + half * HALF_SAMPLES;
    uint32_t diff = static_cast<uint32_t>(c.phase[a + HALF_SAMPLES])
                  - static_cast<uint32_t>(c.phase[a]);
    return (static_cast<int32_t>(diff) - c.meanHalf) * c.radPerUnit;
}

/**
 * Find where in the known period the capture starts, for one timing.
 *
 * @return correlation of the plain decisions with the known symbols.
 */
static double align(const struct capture &c, size_t start, size_t &lag)
{
    std::vector<int8_t> seen(ALIGN_SYMBOLS);
    for (size_t k = 0; k < ALIGN_SYMBOLS; k++) {
        size_t at = start + k * SYMBOL_SAMPLES;
        double p = wrap(observe(c, at, 0) + observe(c, at, 1));
        int q = static_cast<int>(std::floor(p / (PI / 2.0))) + 2;
        seen[k] = static_cast<int8_t>(VALUE[(q < 0) ? 0 : ((q > 3) ? 3 : q)]);
    }

    const size_t period = c.ref.size();
    std::vector<int8_t> twice(2 * period);
    for (size_t i = 0; i < 2 * period; i++)
        twice[i] = static_cast<int8_t>(VALUE[c.ref[i % period]]);

    long best = -1;
    for (size_t l = 0; l < period; l++) {
        long sum = 0;
        const int8_t *r = &twice[l];
        size_t n = (ALIGN_SYMBOLS < period) ? ALIGN_SYMBOLS : period;
        for (size_t k = 0; k < n; k++)
            sum += seen[k] * r[k];
        if (sum > best) {
            best = sum;
            lag = l;
        }
    }

    return static_cast<double>(best) / (5.0 * ALIGN_SYMBOLS);
}

static size_t patternAt(const struct capture &c, size_t lag, size_t k)
{
    const size_t period = c.ref.size();
    size_t pattern = 0;
    for (size_t o = 0; o <= 2 * SPAN; o++)
        pattern = (pattern << 2)
                | c.ref[(lag + k + period - SPAN + o) % period];
    return pattern;
}

/**
 * Measure the discriminator gain and mean. Over a run of symbols the phase
 * must advance by what was sent, whatever the IF filter does to each symbol:
 * a straight line fit of the one against the other gives the gain, and what
 * is left over is the mean. Runs where the discriminator went the other way
 * round a null are a whole turn off and are left out. The first passes fit
 * single symbols, which is cruder but needs no good first guess.
 */
static void measureGain(struct capture &c, size_t start, size_t lag,
                        size_t count, bool keepGain)
{
    static constexpr size_t RUN[6] = { 1, 1, 1, GAIN_RUN, GAIN_RUN, GAIN_RUN };
    const size_t period = c.ref.size();

    for (size_t pass = 0; pass < 6; pass++) {
        const size_t run = RUN[pass];
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        size_t n = 0;
        for (size_t k = 0; (k + run) <= count; k += run) {
            double x = 0;
            double y = 0;
            for (size_t i = k; i < k + run; i++) {
                size_t at = start + i * SYMBOL_SAMPLES;
                x += VALUE[c.ref[(lag + i) % period]] * PI / 4.0;
                y += observe(c, at, 0) + observe(c, at, 1);
            }
            if ((pass > 0) && (std::fabs(y - x) > PI / 2.0))
                continue;
            sx += x;
            sy += y;
            sxx += x * x;
            sxy += x * y;
            n++;
        }
        double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
        double offset = (sy - slope * sx) / n;
        c.meanHalf += offset / c.radPerUnit / (2.0 * run);
        if (!keepGain)
            c.radPerUnit /= slope;
    }
}

/**
 * Learn the table at one timing: the circular mean of what was seen for
 * each pattern.
 */
static struct fit learn(const struct capture &c, size_t start, size_t lag,
                        size_t count)
{
    std::vector<std::complex<double>> sum(MlseDetector::TABLE_SIZE);
    for (size_t k = SPAN; k < count - SPAN; k++) {
        size_t pattern = patternAt(c, lag, k);
        size_t at = start + k * SYMBOL_SAMPLES;
        for (unsigned h = 0; h < 2; h++)
            sum[2 * pattern + h] += std::polar(1.0, observe(c, at, h));
    }

    struct fit f;
    f.table.resize(MlseDetector::TABLE_SIZE);
    f.unseen = 0;
    for (size_t p = 0; p < MlseDetector::PATTERNS; p++) {
        bool seen = std::abs(sum[2 * p]) > 0.0;
        if (!seen)
            f.unseen++;
        for (unsigned h = 0; h < 2; h++) {
            double ideal = VALUE[(p >> (2 * SPAN)) & 3] * PI / 8.0;
            f.table[2 * p + h] = seen ? std::arg(sum[2 * p + h]) : ideal;
        }
    }

    return f;
}

/**
 * Mean squared error of the capture against a table at one timing.
 */
static double residual(const struct capture &c, size_t start, size_t lag,
                       size_t count, const std::vector<double> &table)
{
    double sum = 0;
    for (size_t k = SPAN; k < count - SPAN; k++) {
        size_t pattern = patternAt(c, lag, k);
        size_t at = start + k * SYMBOL_SAMPLES;
        for (unsigned h = 0; h < 2; h++) {
            double e = wrap(observe(c, at, h) - table[2 * pattern + h]);
            sum += e * e;
        }
    }
    return sum / (count - 2 * SPAN);
}

/**
 * Weights for the burst watch: the least squares guess of the phase change
 * of a symbol from the six half symbols around it.
 */
static void burstTaps(const struct capture &c, size_t start, size_t lag,
                      size_t count, double taps[6])
{
    const size_t period = c.ref.size();
    double ata[6][7] = {};

    for (size_t k = 1; k + 1 < count; k++) {
        double row[6];
        for (size_t i = 0; i < 6; i++)
            row[i] = observe(
                c, start + (k - 1) * SYMBOL_SAMPLES + (i / 2) * SYMBOL_SAMPLES,
                i % 2);
        double x = VALUE[c.ref[(lag + k) % period]] * PI / 4.0;
        for (size_t i = 0; i < 6; i++) {
            for (size_t j = 0; j < 6; j++)
                ata[i][j] += row[i] * row[j];
            ata[i][6] += row[i] * x;
        }
    }

    /* Gaussian elimination of the normal equations */
    for (size_t i = 0; i < 6; i++) {
        for (size_t r = i + 1; r < 6; r++) {
            double f = ata[r][i] / ata[i][i];
            for (size_t j = i; j < 7; j++)
                ata[r][j] -= f * ata[i][j];
        }
    }
    for (size_t i = 6; i-- > 0;) {
        double v = ata[i][6];
        for (size_t j = i + 1; j < 6; j++)
            v -= ata[i][j] * taps[j];
        taps[i] = v / ata[i][i];
    }
}

static int16_t toAngle(double rad)
{
    return static_cast<int16_t>(
        static_cast<uint16_t>(std::lround(rad * 65536.0 / (2.0 * PI))));
}

int main(int argc, char **argv)
{
    double hzPerLsb = 20000.0 / 32768.0;
    double skip = 0.5;
    bool keepGain = false;
    const char *refPath = nullptr;
    const char *outPath = nullptr;
    const char *arrayName = nullptr;
    int opt;

    while ((opt = getopt(argc, argv, "g:Gs:r:o:c:h")) != -1) {
        switch (opt) {
            case 'g':
                hzPerLsb = atof(optarg);
                break;
            case 'G':
                keepGain = true;
                break;
            case 's':
                skip = atof(optarg);
                break;
            case 'r':
                refPath = optarg;
                break;
            case 'o':
                outPath = optarg;
                break;
            case 'c':
                arrayName = optarg;
                break;
            default:
                printHelp();
                return (opt == 'h') ? 0 : -1;
        }
    }
    if ((optind + 2) != argc) {
        printHelp();
        return -1;
    }

    std::vector<uint8_t> raw;
    std::vector<uint8_t> bits;
    if (!readFile(argv[optind], raw) || !readFile(argv[optind + 1], bits)) {
        puts("Error: cannot read the capture or the bits");
        return -1;
    }

    struct capture c;
    for (size_t i = 0; i + 1 < bits.size(); i += 2)
        c.ref.push_back(DIBIT_INDEX[((bits[i] & 1) << 1) | (bits[i + 1] & 1)]);

    size_t drop = static_cast<size_t>(skip * SAMPLE_RATE);
    if ((raw.size() / 2) < (drop + 2 * SAMPLE_RATE)) {
        puts("Error: the capture is shorter than 2 s after the skip");
        return -1;
    }
    std::vector<int16_t> samples(raw.size() / 2 - drop);
    for (size_t i = 0; i < samples.size(); i++) {
        size_t at = 2 * (i + drop);
        samples[i] = static_cast<int16_t>(raw[at] | (raw[at + 1] << 8));
    }

    DiffPhaseFrontEnd frontEnd;
    uint32_t hzQ16 = static_cast<uint32_t>(std::lround(hzPerLsb * 65536.0));
    frontEnd.init(hzQ16, static_cast<uint32_t>(SAMPLE_RATE));
    c.phase.resize(samples.size() * DiffPhaseFrontEnd::INTERPOLATION);
    frontEnd.process(samples.data(), samples.size(), c.phase.data());
    c.radPerUnit = 2.0 * PI / TURN;

    /* Whole symbols, less one for the late timings */
    size_t count = c.phase.size() / SYMBOL_SAMPLES - 2;
    double total = 0;
    for (size_t i = 1; i <= count * SYMBOL_SAMPLES; i++) {
        uint32_t step = static_cast<uint32_t>(c.phase[i])
                      - static_cast<uint32_t>(c.phase[i - 1]);
        total += static_cast<int32_t>(step);
    }
    c.meanHalf = total / (2.0 * count);

    /* Where the capture starts in the period, at the best plain timing */
    size_t lag = 0;
    size_t tau = 0;
    double score = -1;
    for (size_t t = 0; t < SYMBOL_SAMPLES; t++) {
        size_t l = 0;
        double s = align(c, t, l);
        if (s > score) {
            score = s;
            tau = t;
            lag = l;
        }
    }
    if (score < 0.3) {
        printf("Error: the capture does not hold the known signal "
               "(correlation %.2f)\n",
               score);
        return -1;
    }

    measureGain(c, tau, lag, count, keepGain);

    /* The reference table, when building one for a carrier offset */
    std::vector<double> reference;
    if (refPath != nullptr) {
        std::vector<uint8_t> r;
        if (!readFile(refPath, r)
            || (r.size() != 2 * MlseDetector::TABLE_SIZE)) {
            puts("Error: cannot read the centre table");
            return -1;
        }
        for (size_t i = 0; i < MlseDetector::TABLE_SIZE; i++) {
            int16_t v = static_cast<int16_t>(r[2 * i] | (r[2 * i + 1] << 8));
            reference.push_back(v * 2.0 * PI / 65536.0);
        }
    }

    /*
     * The timing: the one the table fits best, or with a centre table the
     * one a receiver would take, where the centre table fits best. The
     * symbol the alignment found may be one off at a neighbouring timing.
     */
    struct fit best;
    best.residual = 1e9;
    double bestScore = 1e9;
    size_t bestTau = 0;
    long bestShift = 0;
    for (size_t t = 0; t < SYMBOL_SAMPLES; t++) {
        for (long shift = -1; shift <= 1; shift++) {
            size_t l = (lag + c.ref.size() + shift) % c.ref.size();
            struct fit f = learn(c, t, l, count);
            f.residual = residual(c, t, l, count, f.table);
            double s = f.residual;
            if (!reference.empty())
                s = residual(c, t, l, count, reference);
            if (s < bestScore) {
                bestScore = s;
                best = f;
                bestTau = t;
                bestShift = shift;
            }
        }
    }

    double gainHz = c.radPerUnit * TURN / (2.0 * PI) * hzPerLsb;
    double meanHz = c.meanHalf * c.radPerUnit / (2.0 * PI) * 2.0 * SYMBOL_RATE;
    fprintf(stderr,
            "symbols %zu, timing %zu (plain %zu, shift %ld), correlation "
            "%.2f\n",
            count, bestTau, tau, bestShift, score);
    fprintf(stderr, "gain %.5f Hz/LSB (Q16 %ld), mean %.0f Hz\n", gainHz,
            std::lround(gainHz * 65536.0), meanHz);
    fprintf(stderr, "fit %.4f rad rms per half symbol, %zu patterns unseen\n",
            std::sqrt(best.residual / 2.0), best.unseen);
    if (!reference.empty())
        fprintf(stderr, "against the centre table %.4f rad rms\n",
                std::sqrt(bestScore / 2.0));

    size_t bestLag = (lag + c.ref.size() + bestShift) % c.ref.size();
    double taps[6];
    burstTaps(c, bestTau, bestLag, count, taps);
    fprintf(stderr, "burst taps Q12:");
    for (double t : taps)
        fprintf(stderr, " %ld,", std::lround(t * 4096.0));
    fprintf(stderr, "\n");

    if (outPath != nullptr) {
        FILE *f = fopen(outPath, "wb");
        if (f == nullptr) {
            puts("Error: cannot write the table");
            return -1;
        }
        for (double v : best.table) {
            uint16_t a = static_cast<uint16_t>(toAngle(v));
            fputc(a & 0xFF, f);
            fputc(a >> 8, f);
        }
        fclose(f);
    }

    if (arrayName != nullptr) {
        printf("const int16_t %s[%zu] = {", arrayName,
               MlseDetector::TABLE_SIZE);
        for (size_t i = 0; i < best.table.size(); i++)
            printf("%s%d,", ((i % 10) == 0) ? "\n    " : " ",
                   toAngle(best.table[i]));
        puts("\n};");
    }

    return 0;
}

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The channel between Linux emulators in TETRA direct mode, in step with
 * them. Each emulator keeps the bursts it transmits, with the time of each,
 * in its /tmp/tetra_uplink.raw; this tool gives each one the baseband a
 * CS7000-PLUS would make of the bursts of the others, into the FIFO it
 * reads as /tmp/baseband.raw.
 *
 * All the emulators live on one time: sample n of every FIFO is the same
 * instant, and a burst is on the air from the sample its emulator gave.
 * An emulator decides what it sends three slots ahead of what it received
 * and tells how far it got, so the tool never writes a sample before every
 * burst that could be in it is known. Bursts sent at the same time
 * collide, as on the air.
 *
 * With a single emulator the tool gives it a silent channel, in step.
 */

#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "DqpskChannel.hpp"
#include "TetraRecords.hpp"

static constexpr size_t SLOT_SAMPLES = 680;
static constexpr size_t STEP = 136;    // samples written at a time
static constexpr size_t MARGIN = 48;   // of signal either side of them: more
                                       // than the filter of the receiver spans
static constexpr size_t SILENCES = 32; // stretches of an empty channel kept
static constexpr size_t MAX_STATIONS = 4;
static constexpr size_t LENGTH = STEP + (2 * MARGIN);
static constexpr int FIFO_BYTES = 4096;
static constexpr unsigned WAIT_US = 500;
static constexpr unsigned STALL_US = 20000000; // an emulator stopped
static constexpr int16_t TOP = 16384;          // of a lone symbol, as sent
static constexpr int16_t HEADROOM = 4;         // room for bursts to collide
static constexpr double PI = 3.14159265358979323846;

/**
 * A burst on the air.
 */
struct onAir {
    uint32_t start;                          ///< Sample it starts at.
    std::vector<std::complex<float>> signal; ///< Its samples.
};

/**
 * An emulator.
 */
struct station {
    station(const char *fifoPath, const char *recordsPath) :
        records(recordsPath), fifoPath(fifoPath), fifo(-1), count(0)
    {
    }

    TetraRecords records;      ///< What it transmits.
    std::vector<onAir> bursts; ///< Its bursts still of use.
    const char *fifoPath;      ///< FIFO it receives from.
    int fifo;                  ///< The same, open.
    uint32_t count;            ///< Bursts it sent.
};

struct air {
    std::vector<std::unique_ptr<struct station>> stations;
    std::vector<std::vector<int16_t>> silence; ///< An empty channel.
    FILE *log;
    double esN0;
    unsigned seconds;
    uint32_t now;      ///< Samples written to every emulator.
    uint32_t grid;     ///< Start of the last burst heard.
    uint32_t regrids;  ///< Bursts off the slots of the one before.
    uint32_t collided; ///< Bursts sent while another was on the air.
    bool haveGrid;
};

static volatile sig_atomic_t stopped = 0;

static void onSignal(int number)
{
    (void)number;
    stopped = 1;
}

static void printHelp()
{
    puts("Usage: tetra_air [options]");
    puts("  -r <fifo>    FIFO an emulator reads as /tmp/baseband.raw");
    puts("  -u <file>    the /tmp/tetra_uplink.raw of the same emulator;");
    puts("               -r and -u are given once for each emulator, up to");
    puts("               four, in the same order");
    puts("  -l <file>    log of the bursts");
    puts("  -e <dB>      Es/N0 of the channel, default 25");
    puts("  -s <s>       how long to run, default 300");
}

/**
 * Put the new bursts of a station on the air.
 */
static void hear(struct air &a, const size_t index)
{
    struct station &s = *a.stations[index];
    std::vector<TetraRecords::Burst> bursts;

    if (s.records.read(bursts) == false)
        fprintf(a.log, "station %zu: bad record\n", index);

    for (const TetraRecords::Burst &burst : bursts) {
        struct onAir sent;
        sent.start = burst.start;
        double phase = 0.0;
        for (size_t i = 0; i < burst.hertz.size(); i++) {
            phase += 2.0 * PI * burst.hertz[i] / 48000.0;
            sent.signal.push_back(std::polar<float>(
                static_cast<float>(burst.amplitude[i]) / HEADROOM,
                static_cast<float>(phase)));
        }

        // Where it lies in the slots of the burst sent before it
        long off = 0;
        if (a.haveGrid) {
            const long slot = static_cast<long>(SLOT_SAMPLES);
            off = static_cast<long>(burst.start - a.grid) % slot;
            if (off > (slot / 2))
                off -= slot;
            if (std::labs(off) > 1)
                a.regrids++;
        }
        a.grid = burst.start;
        a.haveGrid = true;

        // Another station's burst in the same slot
        bool collision = false;
        for (size_t other = 0; other < a.stations.size(); other++) {
            if (other == index)
                continue;
            for (const struct onAir &theirs : a.stations[other]->bursts) {
                const long gap = static_cast<long>(theirs.start - burst.start);
                if (std::labs(gap) < static_cast<long>(SLOT_SAMPLES / 2))
                    collision = true;
            }
        }
        if (collision)
            a.collided++;

        const bool late = (static_cast<int32_t>(burst.start - a.now) < 0);
        fprintf(a.log, "burst station %zu slot %u/%u at %u off %+ld%s%s\n",
                index, burst.fn, burst.tn, burst.start, off,
                collision ? " COLLISION" : "", late ? " LATE" : "");
        s.count++;
        s.bursts.push_back(std::move(sent));
    }
    fflush(a.log);

    // What is wholly in the past is of no use any more
    while ((s.bursts.empty() == false)
           && (static_cast<int32_t>(
                   s.bursts.front().start
                   + static_cast<uint32_t>(s.bursts.front().signal.size())
                   + MARGIN - a.now)
               < 0))
        s.bursts.erase(s.bursts.begin());
}

/**
 * A signal through the model of the receiver, with some of it either side
 * of the samples wanted, which the filters of the channel reach into.
 *
 * @param signal: the signal, of LENGTH samples.
 * @param esN0: Es/N0 of the channel.
 * @param seed: of its noise.
 * @return the STEP samples in its middle, as the receiver gets them.
 */
static std::vector<int16_t>
receive(const std::vector<std::complex<float>> &signal, const double esN0,
        const uint32_t seed)
{
    std::vector<int16_t> inPhase(LENGTH);
    std::vector<int16_t> quadrature(LENGTH);
    for (size_t n = 0; n < LENGTH; n++) {
        inPhase[n] = static_cast<int16_t>(std::lround(signal[n].real()));
        quadrature[n] = static_cast<int16_t>(std::lround(signal[n].imag()));
    }

    struct dqpskChannelSetup setup = DqpskChannel::clean();
    setup.esN0 = esN0;
    setup.noise = true;
    setup.seed = seed;

    DqpskChannel channel(setup);
    channel.inject(inPhase.data(), quadrature.data(), LENGTH, TOP / HEADROOM,
                   DqpskChannel::OUTPUT_RATE);
    const std::vector<int16_t> all = channel.samples();

    return std::vector<int16_t>(all.begin() + MARGIN,
                                all.begin() + MARGIN + STEP);
}

/**
 * The baseband a station receives for the next samples: the bursts of the
 * others, or a stretch of an empty channel made beforehand, which costs
 * nothing: its noise does not depend on the one before.
 */
static std::vector<int16_t> render(const struct air &a, const size_t index)
{
    std::vector<std::complex<float>> sum(LENGTH);
    const int64_t from = static_cast<int64_t>(a.now) - MARGIN;
    bool empty = true;

    for (size_t other = 0; other < a.stations.size(); other++) {
        if (other == index)
            continue;

        for (const struct onAir &burst : a.stations[other]->bursts) {
            const int64_t at = static_cast<int64_t>(burst.start) - from;
            for (size_t i = 0; i < burst.signal.size(); i++) {
                const int64_t n = at + static_cast<int64_t>(i);
                if ((n >= 0) && (n < static_cast<int64_t>(LENGTH))) {
                    sum[static_cast<size_t>(n)] += burst.signal[i];
                    empty = false;
                }
            }
        }
    }

    const uint32_t seed =
        static_cast<uint32_t>((a.now * MAX_STATIONS) + index + 1);
    if (empty)
        return a.silence[(seed * 2654435761u >> 16) % SILENCES];

    return receive(sum, a.esN0, seed + SILENCES);
}

/**
 * Write samples to a station.
 *
 * @return false if its emulator is gone.
 */
static bool give(const struct station &s, const std::vector<int16_t> &samples)
{
    const char *data = reinterpret_cast<const char *>(samples.data());
    size_t left = samples.size() * sizeof(int16_t);

    while (left > 0) {
        const ssize_t n = write(s.fifo, data, left);
        if (n <= 0)
            return false;

        data += n;
        left -= static_cast<size_t>(n);
    }

    return true;
}

static void stats(struct air &a)
{
    fprintf(a.log, "stats samples %u", a.now);
    for (const auto &s : a.stations)
        fprintf(a.log, " bursts %u", s->count);
    fprintf(a.log, " offgrid %u collided %u\n", a.regrids, a.collided);
    fflush(a.log);
}

static int run(struct air &a)
{
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, onSignal);
    signal(SIGINT, onSignal);

    const std::vector<std::complex<float>> nothing(LENGTH);
    for (size_t i = 0; i < SILENCES; i++)
        a.silence.push_back(
            receive(nothing, a.esN0, static_cast<uint32_t>(i + 1)));

    // An emulator opens its end when the TETRA mode starts to receive
    for (auto &s : a.stations) {
        s->fifo = open(s->fifoPath, O_WRONLY);
        if (s->fifo < 0) {
            puts("Error: cannot open a FIFO");
            return -1;
        }
        fcntl(s->fifo, F_SETPIPE_SZ, FIFO_BYTES);
    }
    fprintf(a.log, "emulators listening\n");
    fflush(a.log);

    const uint32_t lead = TetraRecords::LEAD_SLOTS * SLOT_SAMPLES;
    const uint64_t limit = a.seconds * 48000ull;
    unsigned waited = 0;
    bool gone = false;
    while ((gone == false) && (stopped == 0) && (a.now < limit)) {
        // Known: what starts before the least any emulator decided up to
        uint32_t known = UINT32_MAX;
        for (size_t i = 0; i < a.stations.size(); i++) {
            hear(a, i);
            known = std::min(known, a.stations[i]->records.received() + lead);
        }

        if ((a.now + STEP + MARGIN) > known) {
            usleep(WAIT_US);
            waited += WAIT_US;
            if (waited > STALL_US) {
                fprintf(a.log, "an emulator stopped\n");
                break;
            }
            continue;
        }
        waited = 0;

        for (size_t i = 0; i < a.stations.size(); i++) {
            if (give(*a.stations[i], render(a, i)) == false) {
                fprintf(a.log, "emulator %zu gone\n", i);
                gone = true;
            }
        }
        a.now += STEP;
    }

    stats(a);
    for (auto &s : a.stations)
        close(s->fifo);

    return 0;
}

int main(int argc, char *argv[])
{
    std::vector<const char *> fifos;
    std::vector<const char *> records;
    const char *log = nullptr;
    struct air a = {};
    a.esN0 = 25.0;
    a.seconds = 300;

    int opt;
    while ((opt = getopt(argc, argv, "r:u:l:e:s:h")) != -1) {
        switch (opt) {
            case 'r':
                fifos.push_back(optarg);
                break;
            case 'u':
                records.push_back(optarg);
                break;
            case 'l':
                log = optarg;
                break;
            case 'e':
                a.esN0 = atof(optarg);
                break;
            case 's':
                a.seconds = static_cast<unsigned>(atoi(optarg));
                break;
            case 'h':
                printHelp();
                return 0;
            default:
                printHelp();
                return -1;
        }
    }

    if (fifos.empty() || (fifos.size() != records.size())
        || (fifos.size() > MAX_STATIONS) || (log == nullptr)) {
        puts("Error: -l and one to four pairs of -r and -u are needed");
        printHelp();
        return -1;
    }

    a.log = fopen(log, "w");
    if (a.log == nullptr) {
        puts("Error: cannot write the log");
        return -1;
    }

    for (size_t i = 0; i < fifos.size(); i++)
        a.stations.push_back(
            std::make_unique<struct station>(fifos[i], records[i]));

    const int ret = run(a);
    fclose(a.log);
    return ret;
}

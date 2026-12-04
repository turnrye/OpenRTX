/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Replay a P25 trunked site through the demodulator and the trunk tracker,
 * a single receiver following grants the way OpMode_P25 does: a control
 * channel capture, and voice channel captures each starting some time into
 * it, all 24 kHz s16le discriminator audio. The receiver hears the capture
 * of the frequency it is tuned to at the current time, silence where there
 * is none, and loses the given settling time at each retune.
 *
 * Only aggregate figures are printed: data units, follows and how the calls
 * ended, never a unit or a talkgroup.
 *
 * usage: p25_trunk_replay [-p policy] [-s settle_ms] cc.s16
 *        voice.s16@start_s@frequency_hz ...
 *   -p  m (Monitor, the default), n (Normal) or s (Selective)
 */

#include "protocols/P25/LinkControl.hpp"
#include "protocols/P25/TrunkTracker.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/modem/Trellis.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <getopt.h>
#include <vector>

using namespace P25;

/// Sample rate of the captures.
static constexpr uint32_t RATE = 24000;
/// Samples per millisecond.
static constexpr uint32_t PER_MS = RATE / 1000;
/// Most voice channel captures.
static constexpr size_t MAX_VOICE = 8;

/**
 * A capture read a second at a time from a sample index on.
 */
struct Capture {
    FILE *file;                       ///< The capture.
    std::array<int16_t, RATE> buffer; ///< A second of it.
    uint64_t first;                   ///< Index of buffer[0], in the file.
    uint64_t start;                   ///< Start, in control channel samples.
    uint64_t length;                  ///< Samples in the file.
    size_t valid;                     ///< Samples in the buffer.
    freq_t frequency;                 ///< Frequency, in Hz.
};

static void printHelp()
{
    puts("usage: p25_trunk_replay [-p policy] [-s settle_ms] cc.s16 "
         "voice.s16@start_s@frequency_hz ...");
    puts("  -p  m (Monitor, the default), n (Normal) or s (Selective)");
    puts("  -s  samples lost at each retune, in milliseconds");
}

/**
 * Read a sample of a capture.
 *
 * @param c: the capture.
 * @param at: index in the capture.
 * @param sample: the sample.
 * @return true if the capture holds it.
 */
static bool readSample(Capture &c, const uint64_t at, int16_t &sample)
{
    if (at >= c.length)
        return false;

    if ((at < c.first) || (at >= (c.first + c.valid))) {
        if (fseek(c.file, static_cast<long>(at * sizeof(int16_t)), SEEK_SET)
            != 0)
            return false;

        c.first = at;
        c.valid = fread(c.buffer.data(), sizeof(int16_t), c.buffer.size(),
                        c.file);
        if (c.valid == 0)
            return false;
    }

    sample = c.buffer[at - c.first];
    return true;
}

static bool openCapture(Capture &c, const char *path)
{
    c.file = fopen(path, "rb");
    c.first = 0;
    c.valid = 0;
    if (c.file == NULL) {
        printf("Error: cannot open %s\n", path);
        return false;
    }

    fseek(c.file, 0, SEEK_END);
    c.length = static_cast<uint64_t>(ftell(c.file)) / sizeof(int16_t);
    return true;
}

static int parseVoice(char *arg, Capture &c)
{
    char *start = strchr(arg, '@');
    char *freq = (start != NULL) ? strchr(start + 1, '@') : NULL;
    if (freq == NULL) {
        puts("Error: voice captures are given as file@start_s@frequency_hz");
        return -1;
    }

    *start = '\0';
    *freq = '\0';
    c.start = static_cast<uint64_t>(atof(start + 1) * RATE);
    c.frequency = static_cast<freq_t>(atoll(freq + 1));
    return openCapture(c, arg) ? 0 : -1;
}

int main(int argc, char **argv)
{
    TrunkTracker::Config cfg = {};
    cfg.follow = true;
    cfg.policy = TrunkTracker::Policy::MONITOR;
    uint32_t settleMs = 0;

    int opt;
    while ((opt = getopt(argc, argv, "p:s:h")) != -1) {
        switch (opt) {
            case 'p':
                if (optarg[0] == 'n')
                    cfg.policy = TrunkTracker::Policy::NORMAL;
                else if (optarg[0] == 's')
                    cfg.policy = TrunkTracker::Policy::SELECTIVE;
                break;
            case 's':
                settleMs = static_cast<uint32_t>(atoi(optarg));
                break;
            default:
                printHelp();
                return -1;
        }
    }

    if ((argc - optind) < 1) {
        printHelp();
        return -1;
    }

    static Capture cc;
    static std::array<Capture, MAX_VOICE> voice;
    size_t voices = 0;
    if (openCapture(cc, argv[optind]) == false)
        return -1;
    for (int i = optind + 1; (i < argc) && (voices < MAX_VOICE); i++) {
        if (parseVoice(argv[i], voice[voices]) < 0)
            return -1;
        voices += 1;
    }

    // The control channel is wherever the tracker comes back to
    cfg.control = 1;
    TrunkTracker trunk;
    trunk.configure(cfg);

    Demodulator dem;
    dem.init();

    freq_t tuned = cfg.control;
    uint64_t settleUntil = 0;
    uint32_t voiceUnits = 0;
    uint32_t controlUnits = 0;
    uint64_t voiceSamples = 0;
    uint32_t retunes = 0;
    uint32_t lcs = 0;
    uint32_t covered = 0;

    for (uint64_t i = 0;; i++) {
        int16_t sample = 0;
        bool onControl = (tuned == cfg.control);
        if (onControl) {
            if (readSample(cc, i, sample) == false)
                break;
        } else {
            int16_t s;
            if (readSample(cc, i, s) == false)
                break;
            voiceSamples += 1;
            for (size_t v = 0; v < voices; v++) {
                Capture &c = voice[v];
                if ((c.frequency == tuned) && (i >= c.start)
                    && readSample(c, i - c.start, s)) {
                    sample = s;
                    break;
                }
            }
        }

        if (i < settleUntil)
            sample = 0;

        const uint32_t now = static_cast<uint32_t>(i / PER_MS);
        if (dem.sample(sample, false)) {
            // Reading the frame takes the unit
            const frame_t &frame = dem.getFrame();
            const uint8_t duid = dem.getDuid();
            if (duid == Nid::DUID_TSDU) {
                controlUnits += 1;
                const uint8_t *unit = dem.getRawUnit();
                for (size_t b = 0; b < DataUnit::MAX_TSBK; b++) {
                    if ((DataUnit::symbols(b + 1) / 4) > dem.getFrameLength())
                        break;
                    uint8_t octets[Trellis::DATA_BYTES];
                    if (DataUnit::readBlock(unit, b, octets) == false)
                        break;
                    trunk.controlBlock(octets, dem.getNac(), now);
                    if (DataUnit::lastBlock(octets))
                        break;
                }
            } else if (onControl == false) {
                voiceUnits += 1;
                trunk.voiceUnit(duid, now);
                uint8_t octets[LinkControl::BYTES];
                LinkControl lc;
                if ((duid == Nid::DUID_TDULC)
                    && LinkControl::fromTdulc(frame.data(), octets)
                    && lc.decode(octets)) {
                    lcs += 1;
                    trunk.linkControl(lc, now);
                }
            }
        }

        trunk.tick(now);
        freq_t to;
        if (trunk.retune(to)) {
            tuned = to;
            retunes += 1;
            for (size_t v = 0; v < voices; v++) {
                const Capture &c = voice[v];
                if ((c.frequency == tuned) && (i >= c.start)
                    && (i < (c.start + c.length)))
                    covered += 1;
            }
            settleUntil = i + (settleMs * PER_MS);
        }
    }

    const TrunkTracker::Counters &c = trunk.counters();
    printf("control channel units %u, grants %u\n", controlUnits, c.grants);
    printf("retunes %u, voice channel units %u, TDULC link controls %u, "
           "%.1f s on voice channels\n",
           retunes, voiceUnits, lcs, voiceSamples / static_cast<double>(RATE));
    printf("follows %u, %u into a voice capture: acquired %u, timed out %u\n",
           c.follows, covered, c.acquired, c.timeouts);
    printf("ended by call termination %u, silence %u, between overs %u, "
           "pre-empted %u, encrypted %u, unplanned %u\n",
           c.terminated, c.lost, c.overs, c.preempted, c.encrypted,
           c.unplanned);

    fclose(cc.file);
    for (size_t v = 0; v < voices; v++)
        fclose(voice[v].file);

    return 0;
}

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Replay a 24 kHz s16le discriminator capture through the o25 demodulator
 * and report what it framed: data units by type, NACs seen, link control
 * (source, destination, LCF) from the LDU1s, and the IMBE FEC error count
 * per LDU, which measures symbol-decision quality on a real signal. A
 * summary line gives the rates the receive work is measured with: units
 * and lock events per minute, the units with the all-ones NID (NAC $FFF,
 * click artefacts) counted apart.
 *
 * The capture is streamed one second at a time, so hour-long dumps take no
 * more memory than short ones.
 *
 * Captures come from HackRF IQ via
 * ham-digital-modes/scripts/cs8_to_discriminator.py.
 */

#include <getopt.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <array>
#include <map>
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/P25Data.h"
#include "protocols/P25/P25Audio.h"

using namespace P25;

static constexpr size_t SAMPLE_RATE = 24000;
static constexpr size_t CHUNK_SAMPLES = SAMPLE_RATE;
static constexpr uint16_t NAC_ALL_ONES = 0xFFF;

static bool softHist = false;
static bool noSoft = false;
static bool quiet = false;
static unsigned long softHistB[32];
static unsigned good20 = 0, good24 = 0, good28 = 0, good32 = 0;

static void printHelp()
{
    puts("Replay a 24 kHz s16le P25 discriminator capture through the o25");
    puts("demodulator and report the data units it frames.");
    puts("Usage: p25_o25_replay [OPTIONS] <baseband.s16>");
    puts("Options:");
    puts("--invert\t Invert the baseband polarity");
    puts("--mod <m>\t Modulation received, c4fm (default) or cqpsk");
    puts("--quiet\t\t Print the summary only");
    puts("--softhist\t Print soft decision statistics");
    puts("--nosoft\t Decode with hard decisions only");
}

static const char *duidName(uint8_t duid)
{
    switch (duid) {
        case Nid::DUID_HDU:
            return "HDU";
        case Nid::DUID_TDU:
            return "TDU";
        case Nid::DUID_LDU1:
            return "LDU1";
        case Nid::DUID_TSDU:
            return "TSDU";
        case Nid::DUID_LDU2:
            return "LDU2";
        case Nid::DUID_PDU:
            return "PDU";
        case Nid::DUID_TDULC:
            return "TDULC";
        default:
            return "?";
    }
}

int main(int argc, char **argv)
{
    static const struct option options[] = {
        { "invert", no_argument, nullptr, 'i' },
        { "mod", required_argument, nullptr, 'm' },
        { "quiet", no_argument, nullptr, 'q' },
        { "softhist", no_argument, nullptr, 's' },
        { "nosoft", no_argument, nullptr, 'n' },
        { "help", no_argument, nullptr, 'h' },
        { nullptr, 0, nullptr, 0 },
    };

    bool invert = false;
    const char *mod = "c4fm";
    int opt;
    while ((opt = getopt_long(argc, argv, "im:qsnh", options, nullptr)) != -1) {
        switch (opt) {
            case 'i':
                invert = true;
                break;
            case 'm':
                mod = optarg;
                break;
            case 'q':
                quiet = true;
                break;
            case 's':
                softHist = true;
                break;
            case 'n':
                noSoft = true;
                break;
            default:
                printHelp();
                return -1;
        }
    }

    if ((strcmp(mod, "c4fm") != 0) && (strcmp(mod, "cqpsk") != 0)) {
        puts("Error: unknown modulation");
        return -1;
    }

    if (optind >= argc) {
        printHelp();
        return -1;
    }

    FILE *f = fopen(argv[optind], "rb");
    if (f == NULL) {
        puts("Error: cannot open the capture");
        return -1;
    }

    Demodulator dem;
    dem.init();
    if (strcmp(mod, "cqpsk") == 0)
        dem.setModulation(Demodulator::Modulation::CQPSK);
    CP25Data data;
    CP25Audio audio;

    std::map<uint8_t, unsigned> units;
    std::map<uint16_t, unsigned> nacs;
    unsigned ldus = 0;
    unsigned fecErrors = 0;
    unsigned worstLdu = 0;
    unsigned lcOk = 0;
    unsigned lcBad = 0;
    unsigned lastSrc = 0, lastDst = 0;
    unsigned lastLcf = 0;
    unsigned totalUnits = 0;
    unsigned allOnes = 0;
    unsigned locks = 0;
    bool wasLocked = false;

    std::array<int16_t, CHUNK_SAMPLES> chunk;
    size_t total = 0;
    size_t n;
    while ((n = fread(chunk.data(), sizeof(int16_t), chunk.size(), f)) > 0) {
        for (size_t c = 0; c < n; c++) {
            const size_t i = total + c;
            const bool got = dem.sample(chunk[c], invert);

            if (dem.isLocked() != wasLocked) {
                wasLocked = dem.isLocked();
                if (wasLocked)
                    locks += 1;
            }

            if (got == false)
                continue;

            uint8_t duid = dem.getDuid();
            units[duid] += 1;
            nacs[dem.getNac()] += 1;
            totalUnits += 1;
            if (dem.getNac() == NAC_ALL_ONES)
                allOnes += 1;

            const frame_t &frame = dem.getFrame();
            if ((duid != Nid::DUID_LDU1) && (duid != Nid::DUID_LDU2)) {
                if (quiet == false)
                    printf("  t=%7.3f s  %-5s nac $%03X\n",
                           i / static_cast<double>(SAMPLE_RATE), duidName(duid),
                           dem.getNac());
                continue;
            }

            if (softHist) {
                const soft_t &sf = dem.getFrameSoft();
                for (unsigned q = 0; q < 1728; q++)
                    softHistB[sf[q] / 8]++;
            }
            uint8_t copy[216];
            memcpy(copy, frame.data(), 216);
            unsigned errs = audio.process(
                copy, noSoft ? nullptr : dem.getFrameSoft().data());
            if (errs <= 20)
                good20++;
            if (errs <= 24)
                good24++;
            if (errs <= 28)
                good28++;
            if (errs <= 32)
                good32++;
            fecErrors += errs;
            if (errs > worstLdu)
                worstLdu = errs;
            ldus += 1;

            if (duid == Nid::DUID_LDU1) {
                if (data.decodeLDU1(copy, noSoft ? nullptr :
                                                   dem.getFrameSoft().data())) {
                    lcOk += 1;
                    lastSrc = data.getSrcId();
                    lastDst = data.getDstId();
                    lastLcf = data.getLCF();
                } else {
                    lcBad += 1;
                }
            }

            if (quiet == false)
                printf("  t=%7.3f s  %-5s nac $%03X  imbe fec errs %3u%s\n",
                       i / static_cast<double>(SAMPLE_RATE), duidName(duid),
                       dem.getNac(), errs,
                       (duid == Nid::DUID_LDU1) ?
                           (data.getSrcId() ? "  LC ok" : "  LC ?") :
                           "");
        }
        total += n;
    }
    fclose(f);

    const double seconds = total / static_cast<double>(SAMPLE_RATE);
    const double minutes = (seconds > 0.0) ? (seconds / 60.0) : 1.0;

    printf("\n%zu samples (%.2f s at 24 kHz), polarity %s, modulation %s\n",
           total, seconds, invert ? "inverted" : "normal", mod);
    printf("units:");
    for (auto &u : units)
        printf(" %s x%u", duidName(u.first), u.second);
    printf("\nNACs:");
    for (auto &k : nacs)
        printf(" $%03X x%u", k.first, k.second);
    printf("\nLDUs %u, IMBE FEC errors total %u (%.2f per LDU, worst %u of "
           "%u bits)\n",
           ldus, fecErrors, ldus ? (double)fecErrors / ldus : 0.0, worstLdu,
           9 * 144);
    printf("LDU1 link control: %u decoded, %u failed; last src %u dst %u "
           "lcf 0x%02X\n",
           lcOk, lcBad, lastSrc, lastDst, lastLcf);
    printf("rate: %.1f units/min, %.1f locks/min, plus %.1f NAC $FFF "
           "units/min\n",
           (totalUnits - allOnes) / minutes, locks / minutes,
           allOnes / minutes);

    if (softHist) {
        extern unsigned long softStats[8];
        printf("Golay words %lu, with-mask %lu, erasure rescues %lu, "
               "no-match %lu\n",
               softStats[0], softStats[1], softStats[2], softStats[3]);
        printf("Hamming words %lu, erasure-vs-hard differ %lu\n", softStats[4],
               softStats[5]);
        printf("LDUs delivered below concealment threshold: <=20: %u, "
               "<=24: %u, <=28: %u, <=32: %u\n",
               good20, good24, good28, good32);

        unsigned long tot = 0;
        for (int q = 0; q < 32; q++)
            tot += softHistB[q];
        printf("soft confidence histogram (LDU bits, bucket of 8):\n");
        for (int q = 0; q < 32; q++)
            if (softHistB[q])
                printf("  %3d-%3d : %8lu (%.2f%%)\n", q * 8, q * 8 + 7,
                       softHistB[q], 100.0 * softHistB[q] / tot);
    }

    return (totalUnits > 0) ? 0 : 2;
}

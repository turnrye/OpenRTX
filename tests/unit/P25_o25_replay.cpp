/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Replay a 24 kHz s16le discriminator capture through the o25 demodulator
 * and report what it framed: data units by type, NACs seen, link control
 * (source, destination, LCF) from the LDU1s, and the IMBE FEC error count
 * per LDU, which measures symbol-decision quality on a real signal.
 *
 * Captures come from HackRF IQ via
 * ham-digital-modes/scripts/cs8_to_discriminator.py.
 *
 * With --tsbk the TSDUs go to the trunk tracker instead, and only aggregate
 * figures are printed: signalling blocks by opcode, grants by frequency and
 * what the site broadcasts, without any unit or talkgroup.
 *
 * usage: p25_o25_replay <baseband.s16> [--invert] [--tsbk]
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <vector>
#include <map>
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/P25Data.h"
#include "protocols/P25/P25Audio.h"
#include "protocols/P25/LinkControl.hpp"
#include "protocols/P25/TrunkTracker.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Trellis.hpp"

using namespace P25;

static const char *duidName(uint8_t duid)
{
    switch (duid) {
        case Nid::DUID_HDU:
            return "HDU";
        case Nid::DUID_TDU:
            return "TDU";
        case Nid::DUID_LDU1:
            return "LDU1";
        case Nid::DUID_LDU2:
            return "LDU2";
        case Nid::DUID_TDULC:
            return "TDULC";
        case Nid::DUID_TSDU:
            return "TSDU";
        default:
            return "?";
    }
}

static bool softHist = false;
static bool tsbkMode = false;
static bool noSoft = false;
static unsigned long softHistB[32];
static unsigned good20 = 0, good24 = 0, good28 = 0, good32 = 0;

int main(int argc, char **argv)
{
    for (int ai = 1; ai < argc; ai++) {
        if (strcmp(argv[ai], "--softhist") == 0)
            softHist = true;
        if (strcmp(argv[ai], "--nosoft") == 0)
            noSoft = true;
        if (strcmp(argv[ai], "--tsbk") == 0)
            tsbkMode = true;
    }
    if (argc < 2) {
        fprintf(stderr, "usage: %s <baseband.s16> [--invert]\n", argv[0]);
        return 1;
    }

    bool invert = (argc > 2) && (strcmp(argv[2], "--invert") == 0);

    FILE *f = fopen(argv[1], "rb");
    if (f == NULL) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 1;
    }

    std::vector<int16_t> bb;
    int16_t buf[4096];
    size_t n;
    while ((n = fread(buf, sizeof(int16_t), 4096, f)) > 0)
        bb.insert(bb.end(), buf, buf + n);
    fclose(f);
    printf("%zu samples (%.2f s at 24 kHz), polarity %s\n", bb.size(),
           bb.size() / 24000.0, invert ? "inverted" : "normal");

    Demodulator dem;
    dem.init();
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
    TrunkTracker trunk;
    std::map<uint16_t, unsigned> opcodes;
    std::map<uint8_t, unsigned> tdulcLcf;
    unsigned tdulcBad = 0;
    std::map<uint32_t, unsigned> grantFreqs;
    uint32_t lastGrants = 0;
    int32_t offsetMin = 0, offsetMax = 0;
    bool offsetSeen = false;

    for (size_t i = 0; i < bb.size(); i++) {
        if (dem.sample(bb[i], invert) == false)
            continue;

        uint8_t duid = dem.getDuid();
        units[duid] += 1;
        nacs[dem.getNac()] += 1;

        const frame_t &frame = dem.getFrame();
        if (tsbkMode) {
            if (duid != Nid::DUID_TSDU)
                continue;

            const uint8_t *unit = dem.getRawUnit();
            for (size_t b = 0; b < DataUnit::MAX_TSBK; b++) {
                if ((DataUnit::symbols(b + 1) / 4) > dem.getFrameLength())
                    break;
                uint8_t octets[Trellis::DATA_BYTES];
                if (DataUnit::readBlock(unit, b, octets) == false)
                    break;
                opcodes[(octets[1] << 8) | (octets[0] & 0x3F)] += 1;
                trunk.controlBlock(octets, dem.getNac(), i / 24);
                if (trunk.counters().grants != lastGrants) {
                    lastGrants = trunk.counters().grants;
                    grantFreqs[trunk.lastGrant().frequency] += 1;
                }
                if (DataUnit::lastBlock(octets))
                    break;
            }

            const int32_t off = dem.frequencyOffset();
            offsetMin = offsetSeen ? std::min(offsetMin, off) : off;
            offsetMax = offsetSeen ? std::max(offsetMax, off) : off;
            offsetSeen = true;
            continue;
        }

        if ((duid == Nid::DUID_LDU1) || (duid == Nid::DUID_LDU2)) {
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

            printf("  t=%7.3f s  %-5s nac $%03X  imbe fec errs %3u%s\n",
                   i / 24000.0, duidName(duid), dem.getNac(), errs,
                   (duid == Nid::DUID_LDU1) ?
                       (data.getSrcId() ? "  LC ok" : "  LC ?") :
                       "");
        } else {
            printf("  t=%7.3f s  %-5s nac $%03X\n", i / 24000.0, duidName(duid),
                   dem.getNac());
        }

        // The link control of the terminators: its LCF only, no address
        if (duid == Nid::DUID_TDULC) {
            uint8_t lc[LinkControl::BYTES];
            if (LinkControl::fromTdulc(frame.data(), lc))
                tdulcLcf[lc[0]] += 1;
            else
                tdulcBad += 1;
        }
    }

    if (tsbkMode) {
        const double secs = bb.size() / 24000.0;
        const TrunkTracker::Counters &c = trunk.counters();
        const SiteInfo &site = trunk.site();
        const unsigned tsdus = units[static_cast<uint8_t>(Nid::DUID_TSDU)];
        printf("\nTSDUs %u (%.1f/min), blocks %u, decoded %u, grants %u\n",
               tsdus, tsdus * 60.0 / secs, c.blocks, c.decoded, c.grants);
        printf("site identity known: %s, identifiers %zu, alternates %u, "
               "network time %s\n",
               (site.networkKnown && site.siteKnown) ? "yes" : "no",
               trunk.plan().count(), site.alternateCount,
               site.time.valid ? "yes" : "no");
        printf("frequency offset %d to %d Hz\n", offsetMin, offsetMax);
        printf("blocks by MFID:opcode:");
        for (auto &o : opcodes)
            printf(" %02X:%02X x%u", o.first >> 8, o.first & 0x3F, o.second);
        printf("\ngrants by frequency:");
        for (auto &g : grantFreqs)
            printf(" %.5f MHz x%u", g.first / 1e6, g.second);
        printf("\n");
        return (c.blocks > 0) ? 0 : 2;
    }

    printf("\nunits:");
    for (auto &u : units)
        printf(" %s x%u", duidName(u.first), u.second);
    printf("\nNACs:");
    for (auto &k : nacs)
        printf(" $%03X x%u", k.first, k.second);
    printf("\nLDUs %u, IMBE FEC errors total %u (%.2f per LDU, worst %u of "
           "%u bits)\n",
           ldus, fecErrors, ldus ? (double)fecErrors / ldus : 0.0, worstLdu,
           9 * 144);
    printf("TDULC link control: %u failed, LCF", tdulcBad);
    for (auto &l : tdulcLcf)
        printf(" $%02X x%u", l.first, l.second);
    printf("\n");
    printf("LDU1 link control: %u decoded, %u failed; last src %u dst %u "
           "lcf 0x%02X\n",
           lcOk, lcBad, lastSrc, lastDst, lastLcf);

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

    return (ldus > 0) ? 0 : 2;
}

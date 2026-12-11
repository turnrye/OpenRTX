/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Host tool that gives a recording of a radio's baseband, as
 * scripts/tetra_capture.py reads it back, to the TETRA receiver of the
 * firmware, and prints what the receiver makes of it: the same code, table
 * and gain the radio runs, on what the radio was given. With -o the speech
 * of the traffic it heard is written as OpenACELP decodes it, the frames
 * with bad parity concealed, as the radio plays them once they all came.
 */

#include <openacelp.h>
#include <tetra/tetra.h>
#include <tetra/tetra_speech.h>
#include <unistd.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include "drivers/baseband/dqpsk_cal_AK2365A.h"
#include "drivers/baseband/dqpsk_cal_BK4819.h"
#include "protocols/TETRA/Receiver.hpp"

static constexpr uint32_t MNI_MCC_SHIFT = 14;
static constexpr double Q16 = 65536.0;
static constexpr uint32_t BLOCKS_PER_SECOND = TETRA::Receiver::SAMPLE_RATE
                                            / TETRA::Receiver::BLOCK_MAX;

struct replay {
    struct tetra_speech_ws speech; ///< Speech channel decoder.
    oa_dec_t decoder;              ///< Speech decoder, for -o.
    FILE *pcm;                     ///< Speech decoded, or nullptr.
    uint32_t events[16];           ///< Events of each type.
    uint32_t frames;               ///< Speech frames.
    uint32_t badFrames;            ///< Of which with bad parity.
    uint32_t retunes;              ///< Changes of carrier asked.
    bool verbose;                  ///< Print every event.
};

static void printHelp()
{
    puts("Usage: tetra_replay [options] capture.s16");
    puts("  capture.s16  baseband of the receiver, 48 kHz, 16 bit");
    puts("Options:");
    puts("  -R radio receive path: cs7000p (default) or c62");
    puts("  -t file  table of the receive path, as dqpsk_caltable -o writes");
    puts("           it, in place of the one of the firmware");
    puts("  -B file  table for a carrier below the centre (default: -t)");
    puts("  -A file  table for a carrier above the centre (default: -t)");
    puts("  -g hz    deviation of one LSB, in place of the firmware's");
    puts("  -n count times the capture is played in a row (default 1)");
    puts("  -i issi  our identity (default 1001)");
    puts("  -G gssi  our group (default 5000)");
    puts("  -m mcc   country code of our network (default 901)");
    puts("  -c mnc   network code of our network (default 9999)");
    puts("  -a       take every call, not only ours");
    puts("  -d       direct mode");
    puts("  -v       print every event");
    puts("  -s       print the counters after every second of the capture");
    puts("  -o file  write the speech heard, 16 bit mono at 8 kHz");
}

static void onEvent(void *user, const struct tetra_event *ev)
{
    struct replay *r = static_cast<struct replay *>(user);

    if (static_cast<size_t>(ev->type) < 16)
        r->events[ev->type] += 1;

    switch (ev->type) {
        case TETRA_EV_SYNC:
            printf("sync %s\n", ev->u.sync.locked ? "locked" : "lost");
            break;

        case TETRA_EV_CALL:
            printf("call what %d id %u %u>%u %s%s%s\n", ev->u.call.what,
                   ev->u.call.call_id, ev->u.call.src_ssi, ev->u.call.dst_ssi,
                   ev->u.call.group ? "group" : "unit",
                   ev->u.call.addressed ? " ours" : "",
                   ev->u.call.encrypted ? " encrypted" : "");
            break;

        case TETRA_EV_TRAFFIC: {
            struct tetra_speech out;
            tetra_speech_decode(&r->speech, &ev->u.traffic, &out);
            for (size_t i = 0; i < 2; i++) {
                r->frames += 1;
                if (out.bfi[i])
                    r->badFrames += 1;
                if (r->pcm != nullptr) {
                    int16_t pcm[OA_FRAME_SAMPLES];
                    oa_dec_frame(&r->decoder, out.bits[i], out.bfi[i] ? 1 : 0,
                                 pcm);
                    fwrite(pcm, sizeof(int16_t), OA_FRAME_SAMPLES, r->pcm);
                }
            }
            break;
        }

        case TETRA_EV_PDU:
            if (r->verbose)
                printf("pdu protocol %d type %u to %u, %u bits\n",
                       ev->u.pdu.proto, ev->u.pdu.type, ev->u.pdu.addr,
                       ev->u.pdu.nbits);
            break;

        default:
            if (r->verbose)
                printf("event %d\n", ev->type);
            break;
    }
}

static bool onRetune(void *user, const struct tetra_retune *retune)
{
    struct replay *r = static_cast<struct replay *>(user);

    r->retunes += 1;
    printf("retune reason %d to %u Hz, slots %x%s\n", retune->reason,
           retune->freq_hz, retune->timeslots,
           retune->addressed ? " ours" : "");

    // The recording is of one carrier: the receiver stays where it is
    return false;
}

static bool readFile(const char *path, std::vector<int16_t> &data)
{
    FILE *f = fopen(path, "rb");
    if (f == nullptr)
        return false;

    int16_t block[4096];
    size_t n;
    while ((n = fread(block, sizeof(int16_t), 4096, f)) > 0)
        data.insert(data.end(), block, block + n);
    fclose(f);

    return true;
}

static bool readTable(const char *path, std::vector<int16_t> &table)
{
    if (readFile(path, table) && (table.size() == DQPSK_TABLE_SIZE))
        return true;

    puts("Error: cannot read the table");
    return false;
}

int main(int argc, char *argv[])
{
    const char *tablePath = nullptr;
    const char *belowPath = nullptr;
    const char *abovePath = nullptr;
    double gain = 0.0;
    unsigned count = 1;
    uint32_t issi = 1001;
    uint32_t group = 5000;
    uint32_t mcc = 901;
    uint32_t mnc = 9999;
    bool all = false;
    bool direct = false;
    bool verbose = false;
    bool seconds = false;
    bool c62 = false;
    const char *pcmPath = nullptr;

    int opt;
    while ((opt = getopt(argc, argv, "R:t:B:A:g:n:i:G:m:c:advso:h")) != -1) {
        switch (opt) {
            case 'R':
                if (strcmp(optarg, "c62") == 0) {
                    c62 = true;
                } else if (strcmp(optarg, "cs7000p") != 0) {
                    puts("Error: the receive path is cs7000p or c62");
                    return -1;
                }
                break;
            case 't':
                tablePath = optarg;
                break;
            case 'B':
                belowPath = optarg;
                break;
            case 'A':
                abovePath = optarg;
                break;
            case 'g':
                gain = atof(optarg);
                break;
            case 'n':
                count = static_cast<unsigned>(atoi(optarg));
                break;
            case 'i':
                issi = static_cast<uint32_t>(atoi(optarg));
                break;
            case 'G':
                group = static_cast<uint32_t>(atoi(optarg));
                break;
            case 'm':
                mcc = static_cast<uint32_t>(atoi(optarg));
                break;
            case 'c':
                mnc = static_cast<uint32_t>(atoi(optarg));
                break;
            case 'a':
                all = true;
                break;
            case 'd':
                direct = true;
                break;
            case 'v':
                verbose = true;
                break;
            case 's':
                seconds = true;
                break;
            case 'o':
                pcmPath = optarg;
                break;
            case 'h':
                printHelp();
                return 0;
            default:
                printHelp();
                return -1;
        }
    }

    if ((optind + 1) != argc) {
        printHelp();
        return -1;
    }

    std::vector<int16_t> capture;
    if ((readFile(argv[optind], capture) == false) || capture.empty()) {
        puts("Error: cannot read the capture");
        return -1;
    }

#ifdef TETRA_REPLAY_MODEL
    struct dqpskCalibration calibration = c62 ? dqpskCal_BK4819_model :
                                                dqpskCal_AK2365A_model;
#else
    struct dqpskCalibration calibration = c62 ? dqpskCal_BK4819 :
                                                dqpskCal_AK2365A;
#endif
    std::vector<int16_t> table;
    std::vector<int16_t> below;
    std::vector<int16_t> above;
    if (tablePath != nullptr) {
        if (readTable(tablePath, table) == false)
            return -1;

        // With one table for every carrier offset the receiver cannot
        // tell an offset: give all three when the carrier is off
        calibration.table = table.data();
        calibration.below = table.data();
        calibration.above = table.data();
    }
    if (belowPath != nullptr) {
        if (readTable(belowPath, below) == false)
            return -1;
        calibration.below = below.data();
    }
    if (abovePath != nullptr) {
        if (readTable(abovePath, above) == false)
            return -1;
        calibration.above = above.data();
    }
    if (gain > 0.0)
        calibration.hzPerLsbQ16 = static_cast<uint32_t>((gain * Q16) + 0.5);

    auto r = std::make_unique<struct replay>();
    memset(r.get(), 0, sizeof(struct replay));
    r->verbose = verbose;
    oa_dec_init(&r->decoder, &oa_tables_tetra);
    if (pcmPath != nullptr) {
        r->pcm = fopen(pcmPath, "wb");
        if (r->pcm == nullptr) {
            puts("Error: cannot open the speech file");
            return -1;
        }
    }

    struct tetra_rx_config config = {};
    config.cb = onEvent;
    config.user = r.get();
    config.issi = issi;
    config.mni = (mcc << MNI_MCC_SHIFT) | mnc;
    config.groups = &group;
    config.ngroups = 1;
    config.promiscuous = all;
    config.retune = onRetune;

    auto rx = std::make_unique<TETRA::Receiver>();
    rx->init(direct ? TETRA::Mode::DMO : TETRA::Mode::TMO, config, calibration);

    uint32_t lockedBlocks = 0;
    uint32_t blocks = 0;
    int32_t offset = 0;
    bool haveOffset = false;
    int64_t offsetSum = 0;
    uint32_t offsets = 0;
    for (unsigned pass = 0; pass < count; pass++) {
        for (size_t pos = 0; pos < capture.size();
             pos += TETRA::Receiver::BLOCK_MAX) {
            const size_t len = std::min(capture.size() - pos,
                                        TETRA::Receiver::BLOCK_MAX + 0);
            rx->process(&capture[pos], len);
            blocks += 1;
            int32_t estimate;
            if (rx->carrierOffset(estimate)) {
                offset = estimate;
                haveOffset = true;
                offsetSum += estimate;
                offsets += 1;
            }
            if (rx->locked())
                lockedBlocks += 1;
            if (seconds && ((blocks % BLOCKS_PER_SECOND) == 0))
                printf("%u s: %s, good blocks %u, acquisitions %u, "
                       "residual %u, mean %d Hz, timing %u, traffic slots "
                       "%u\n",
                       blocks / BLOCKS_PER_SECOND,
                       rx->locked() ? "locked" : "not locked", rx->blocks(),
                       rx->acquisitions(), rx->residual(), rx->meanHz(),
                       rx->timingPhase(), r->events[TETRA_EV_TRAFFIC]);
        }
    }

    const struct tetra_cell *cell = rx->cell();
    printf("locked %u of %u blocks of samples, good blocks %u, "
           "acquisitions %u\n",
           lockedBlocks, blocks, rx->blocks(), rx->acquisitions());
    printf("residual %u, mean %d Hz, carrier offset %d Hz%s\n", rx->residual(),
           rx->meanHz(), offset, haveOffset ? "" : " (not known)");
    if (offsets != 0)
        printf("carrier offset estimates %u, their mean %d Hz\n", offsets,
               static_cast<int>(offsetSum / offsets));
    if (cell != nullptr)
        printf("cell %u/%u colour %u%s\n", cell->mcc, cell->mnc,
               cell->colour_code, cell->have_sysinfo ? " sysinfo" : "");
    printf("calls %u, traffic slots %u, speech frames %u of which bad %u, "
           "short data %u, retunes %u\n",
           r->events[TETRA_EV_CALL], r->events[TETRA_EV_TRAFFIC], r->frames,
           r->badFrames, r->events[TETRA_EV_SDS], r->retunes);

    rx->terminate();
    if (r->pcm != nullptr)
        fclose(r->pcm);

    return 0;
}

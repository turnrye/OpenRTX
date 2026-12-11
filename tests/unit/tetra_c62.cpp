/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The TETRA receiver of the C62 before a C62 was measured: the signals of
 * the receiver test through the MODEL of the C62's receive path
 * (DqpskChannel::FRONT_BK4819), received with the calibration made from
 * that model. The CS7000-PLUS model takes the same signals in
 * tetra_receiver.cpp and dqpsk_demodulator.cpp. Each comment gives what a
 * run measured; the limits are loose, as there.
 */

#include <catch2/catch_test_macros.hpp>

#include <tetra/tetra.h>
#include <tetra/tetra_sds.h>
#include <tetra/tetra_speech.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "DqpskChannel.hpp"
#include "TetraSignal.hpp"
#include "drivers/baseband/dqpsk_cal_AK2365A.h"
#include "drivers/baseband/dqpsk_cal_BK4819.h"
#include "protocols/TETRA/Receiver.hpp"
#include "protocols/modem/DqpskDemodulator.hpp"

static constexpr uint16_t MCC = 901;
static constexpr uint16_t MNC = 9999;
static constexpr uint8_t COLOUR = 5;
static constexpr uint16_t MAIN_CARRIER = 3700;
static constexpr uint16_t CALL_CARRIER = 3705;
static constexpr uint32_t MAIN_HZ = 392512500;
static constexpr uint32_t CALL_HZ = 392637500;
static constexpr uint32_t OUR_ISSI = 1001;
static constexpr uint32_t OUR_GROUP = 5000;
static constexpr uint32_t CALLER = 2002;
static constexpr uint16_t CALL_ID = 321;
static constexpr uint8_t MARKER = 9;
static constexpr uint16_t STATUS = 32770;
static constexpr size_t TRAFFIC_SLOTS = 60;
static constexpr size_t SLOT_SYMBOLS = 255;
static constexpr size_t BURST_START = 17; // symbols into a direct mode slot
static constexpr int32_t SLOT_SAMPLES = 680;
static constexpr double NOISY = 17.0;     // Es/N0 of the demodulator test, dB

/*
 * Es/N0 of the receiver test, and one a dB above the lowest whole dB the
 * weak cell case passed at, 13 dB, below which the model of the C62 loses
 * the signal (docs/tetra.md, "TETRA on the C62").
 */
static constexpr double ES_N0 = 20.0;
static constexpr double ES_N0_LOW = 14.0;

// What the receiver reported
struct heard {
    std::vector<struct tetra_call> calls;
    std::vector<struct tetra_retune> retunes;
    std::vector<std::string> texts;
    std::vector<uint16_t> statuses;
    std::vector<std::vector<uint8_t>> frames; // speech frames with good parity
    struct tetra_speech_ws speech;
    struct tetra_cell cell;
    uint32_t cells;
    uint32_t traffic;
    uint32_t locks;
};

static void onEvent(void *user, const struct tetra_event *ev)
{
    struct heard *h = static_cast<struct heard *>(user);

    switch (ev->type) {
        case TETRA_EV_SYNC:
            if (ev->u.sync.locked)
                h->locks++;
            break;
        case TETRA_EV_CELL:
            h->cell = *ev->u.cell;
            h->cells++;
            break;
        case TETRA_EV_CALL:
            h->calls.push_back(ev->u.call);
            break;
        case TETRA_EV_SDS: {
            struct tetra_sds_text text;
            char utf8[256];

            if (ev->u.sds.type == TETRA_SDS_STATUS)
                h->statuses.push_back(ev->u.sds.status);
            else if ((tetra_sds_parse_text(&ev->u.sds, &text) == 0)
                     && (tetra_sds_text_utf8(&text, utf8, sizeof(utf8)) >= 0))
                h->texts.push_back(utf8);
            break;
        }
        case TETRA_EV_TRAFFIC: {
            struct tetra_speech out;

            h->traffic++;
            tetra_speech_decode(&h->speech, &ev->u.traffic, &out);
            for (size_t i = 0; i < 2; i++) {
                if (out.bfi[i] == 0)
                    h->frames.emplace_back(out.bits[i], out.bits[i] + 137);
            }
            break;
        }
        default:
            break;
    }
}

static bool onRetune(void *user, const struct tetra_retune *r)
{
    static_cast<struct heard *>(user)->retunes.push_back(*r);

    return true;
}

static struct tetra_rx_config config(struct heard &h)
{
    static const uint32_t groups[] = { OUR_GROUP };
    struct tetra_rx_config cfg = {};

    cfg.cb = onEvent;
    cfg.user = &h;
    cfg.issi = OUR_ISSI;
    cfg.mni = (static_cast<uint32_t>(MCC) << 14) | MNC;
    cfg.groups = groups;
    cfg.ngroups = 1;
    cfg.retune = onRetune;

    return cfg;
}

static struct dqpskChannelSetup noisy(const double esN0)
{
    struct dqpskChannelSetup setup =
        DqpskChannel::clean(DqpskChannel::FRONT_BK4819);
    setup.esN0 = esN0;
    setup.noise = true;
    setup.carrierHz = 150.0;

    return setup;
}

static std::vector<uint8_t> speechFrame(const uint32_t seed)
{
    std::vector<uint8_t> frame(TetraDownlink::SPEECH_BITS);
    uint32_t r = seed;

    for (auto &bit : frame) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        bit = r & 1;
    }

    return frame;
}

static size_t count(const struct heard &h, const enum tetra_call_what what)
{
    size_t n = 0;
    for (const auto &call : h.calls)
        n += (call.what == what) ? 1 : 0;

    return n;
}

// The cell of the receiver test: messages, then a group call followed to
// its traffic channel and back
static std::vector<uint8_t> cellCall(std::vector<std::vector<uint8_t>> &sent)
{
    TetraDownlink cell(MCC, MNC, COLOUR, MAIN_CARRIER);

    cell.run(4 * 18 * 2);
    cell.sdsText(OUR_ISSI, CALLER, "Hello TETRA");
    cell.sdsStatus(OUR_ISSI, CALLER, STATUS);
    cell.setup(OUR_GROUP, CALLER, true, CALL_ID, CALL_CARRIER, 2, MARKER);
    cell.run(4 * 4);
    for (size_t i = 0; i < (2 * TRAFFIC_SLOTS); i++) {
        sent.push_back(speechFrame(1000 + i));
        cell.speech(sent.back().data());
    }
    cell.traffic(2, MARKER);
    cell.run(4 * 18 * 4);
    cell.traffic(0, 0);
    cell.txCeased(OUR_GROUP, CALL_ID);
    cell.release(OUR_GROUP, CALL_ID);
    cell.run(4 * 18);

    return cell.take();
}

/*
 * Receive the cell in blocks of all sizes, as a radio gives them, and
 * return the worst error of the slot times the receiver tells, in samples:
 * the cell's first slot, slot 1 of frame 17, starts at the first sample.
 */
static int32_t receive(TETRA::Receiver &rx, DqpskChannel &channel,
                       size_t &timed)
{
    static constexpr int32_t FIRST_FRAME = 17;
    const std::vector<int16_t> baseband = channel.samples();
    int32_t worst = 0;

    timed = 0;
    for (size_t pos = 0; pos < baseband.size();) {
        const size_t len = std::min(baseband.size() - pos,
                                    200 + ((pos * 7) % 1000));
        rx.process(&baseband[pos], len);
        pos += len;

        struct tetra_time time;
        int32_t ago;
        if (rx.slotTime(time, ago) == false)
            continue;

        const int32_t slot =
            (((((time.mn - 1) * 18) + time.fn - FIRST_FRAME) * 4) + time.tn
             - 1);
        const int32_t error = (static_cast<int32_t>(pos) - ago)
                            - (slot * SLOT_SAMPLES);
        worst = std::max(worst, std::abs(error));
        timed++;
    }

    return worst;
}

/*
 * Bit error rate of 18000 random symbols through a receive path at an
 * Es/N0, received with a calibration, whatever the delay
 */
static double errorRate(const struct dqpskFrontEnd &frontEnd,
                        const struct dqpskCalibration &calibration,
                        const double esN0)
{
    static constexpr size_t SYMBOLS = 18000;
    static constexpr size_t BLOCK = 1440;
    static constexpr size_t SETTLE_BITS = 4000;
    static constexpr size_t MATCH_BITS = 256;
    static constexpr size_t MAX_DELAY = 3000;
    std::mt19937 rng(3);
    std::vector<uint8_t> bits(2 * SYMBOLS);
    for (uint8_t &bit : bits)
        bit = rng() & 1;

    struct dqpskChannelSetup setup = DqpskChannel::clean(frontEnd);
    setup.noise = true;
    setup.esN0 = esN0;
    setup.seed = 7;
    DqpskChannel channel(setup);
    channel.transmit(bits);
    const std::vector<int16_t> baseband = channel.samples();

    Modem::DqpskDemodulator demodulator;
    std::vector<int8_t> soft;
    std::vector<int8_t> block(Modem::DqpskDemodulator::softCapacity(BLOCK));
    demodulator.init(calibration, Modem::DqpskDemodulator::Timing::CONTINUOUS);
    for (size_t i = 0; (i + BLOCK) <= baseband.size(); i += BLOCK) {
        const size_t n = demodulator.process(&baseband[i], BLOCK, block.data());
        soft.insert(soft.end(), block.begin(), block.begin() + n);
    }
    const bool locked = demodulator.locked();
    demodulator.terminate();
    if ((locked == false) || (soft.size() < (bits.size() / 2)))
        return 1.0;

    // The soft bits come later than the bits: find by how much
    auto errors = [&](const size_t delay, const size_t count) {
        size_t n = 0;
        for (size_t i = SETTLE_BITS;
             (i < (SETTLE_BITS + count)) && ((i + delay) < soft.size()); i++) {
            const int8_t value = soft[i + delay];
            if ((value == 0) || ((value > 0) != (bits[i] != 0)))
                n++;
        }
        return n;
    };
    size_t delay = 0;
    size_t fewest = MATCH_BITS;
    for (size_t d = 0; d < MAX_DELAY; d++) {
        const size_t n = errors(d, MATCH_BITS);
        if (n < fewest) {
            fewest = n;
            delay = d;
        }
    }

    const size_t count = std::min(bits.size(), soft.size() - delay)
                       - SETTLE_BITS;

    return static_cast<double>(errors(delay, count)) / count;
}

static size_t matched(const struct heard &h,
                      const std::vector<std::vector<uint8_t>> &sent)
{
    // The bits of the lowest class have no protection: allow a few errors
    static constexpr size_t MAX_ERRORS = 4;
    size_t n = 0;

    for (const auto &frame : h.frames) {
        for (const auto &original : sent) {
            size_t errors = 0;
            for (size_t i = 0; i < frame.size(); i++)
                errors += (frame[i] != original[i]) ? 1 : 0;
            if (errors <= MAX_ERRORS) {
                n++;
                break;
            }
        }
    }

    return n;
}

TEST_CASE("DQPSK demodulator receives through the model of the C62",
          "[tetra][c62]")
{
    // Measured: 3.9e-3, where the CS7000-PLUS model gives 8.9e-3
    REQUIRE(errorRate(DqpskChannel::FRONT_BK4819, dqpskCal_BK4819_model, NOISY)
            < 2e-2);
}

/*
 * The bit error rates of both models against Es/N0, for docs/tetra.md:
 * not run by default (tetra_c62_test "[margin]").
 */
TEST_CASE("DQPSK bit error rate of the C62 and CS7000-PLUS models",
          "[.][margin]")
{
    for (double esN0 = 8.0; esN0 <= 20.0; esN0 += 1.0) {
        const double c62 = errorRate(DqpskChannel::FRONT_BK4819,
                                     dqpskCal_BK4819_model, esN0);
        const double cs7000p = errorRate(DqpskChannel::FRONT_AK2365A,
                                         dqpskCal_AK2365A_model, esN0);
        printf("Es/N0 %4.1f dB: C62 %.2e, CS7000-PLUS %.2e\n", esN0, c62,
               cs7000p);
    }
}

TEST_CASE("TETRA receiver follows a cell through the model of the C62",
          "[tetra][c62]")
{
    auto h = std::make_unique<struct heard>();
    std::vector<std::vector<uint8_t>> sent;
    DqpskChannel channel(noisy(ES_N0));
    channel.transmit(cellCall(sent));

    TETRA::Receiver rx;
    rx.init(TETRA::Mode::TMO, config(*h), dqpskCal_BK4819_model);
    size_t timed;
    const int32_t worst = receive(rx, channel, timed);

    // The front-end delay of the calibration fits the model
    REQUIRE(timed > 100);
    REQUIRE(worst <= 1);

    REQUIRE(h->locks == 1);
    REQUIRE(h->cells >= 1);
    REQUIRE(h->cell.mcc == MCC);
    REQUIRE(h->cell.mnc == MNC);
    REQUIRE(h->cell.colour_code == COLOUR);
    REQUIRE(h->cell.dl_freq_hz == MAIN_HZ);

    int32_t offset;
    REQUIRE(rx.carrierOffset(offset));
    REQUIRE(offset > 0);
    REQUIRE(offset < 300);

    REQUIRE(h->texts.size() == 1);
    REQUIRE(h->texts[0] == "Hello TETRA");
    REQUIRE(h->statuses.size() == 1);
    REQUIRE(h->statuses[0] == STATUS);
    REQUIRE(count(*h, TETRA_CALL_SETUP) == 1);
    REQUIRE(count(*h, TETRA_CALL_TX_CEASED) == 1);
    REQUIRE(count(*h, TETRA_CALL_RELEASE) == 1);
    REQUIRE(h->retunes.size() == 2);
    REQUIRE(h->retunes[0].freq_hz == CALL_HZ);
    REQUIRE(h->retunes[1].freq_hz == MAIN_HZ);

    REQUIRE(h->traffic >= TRAFFIC_SLOTS);
    REQUIRE(matched(*h, sent) >= (2 * TRAFFIC_SLOTS) - 6);
}

TEST_CASE("TETRA receiver takes a weak cell through the model of the C62",
          "[tetra][c62]")
{
    auto h = std::make_unique<struct heard>();
    std::vector<std::vector<uint8_t>> sent;
    DqpskChannel channel(noisy(ES_N0_LOW));
    channel.transmit(cellCall(sent));

    TETRA::Receiver rx;
    rx.init(TETRA::Mode::TMO, config(*h), dqpskCal_BK4819_model);
    size_t timed;
    receive(rx, channel, timed);

    REQUIRE(h->locks >= 1);
    REQUIRE(h->cell.mcc == MCC);
    REQUIRE(count(*h, TETRA_CALL_SETUP) >= 1);
    REQUIRE(h->retunes.size() >= 1);
    REQUIRE(matched(*h, sent) >= TRAFFIC_SLOTS);
}

TEST_CASE("TETRA receiver hears direct mode through the model of the C62",
          "[tetra][c62]")
{
    auto h = std::make_unique<struct heard>();
    std::vector<TetraDirect::Slot> slots = TetraDirect::reference(1);

    DqpskChannel channel(noisy(ES_N0));
    channel.idle(9000);
    for (const auto &slot : slots) {
        if (slot.bits.empty()) {
            channel.idle(SLOT_SYMBOLS);
            continue;
        }

        channel.idle(BURST_START);
        channel.transmit(slot.bits);
        channel.idle(SLOT_SYMBOLS - BURST_START
                     - (TetraDirect::BURST_BITS / 2));
    }
    channel.idle(2000);

    struct tetra_rx_config cfg = config(*h);
    cfg.promiscuous = true;
    TETRA::Receiver rx;
    rx.init(TETRA::Mode::DMO, cfg, dqpskCal_BK4819_model);
    const std::vector<int16_t> baseband = channel.samples();
    for (size_t pos = 0; pos < baseband.size();
         pos += TETRA::Receiver::BLOCK_MAX) {
        rx.process(&baseband[pos], std::min(baseband.size() - pos,
                                            TETRA::Receiver::BLOCK_MAX + 0));
    }

    REQUIRE(h->locks >= 1);
    REQUIRE(count(*h, TETRA_CALL_SETUP) >= 1);
    REQUIRE(count(*h, TETRA_CALL_TX_CEASED) >= 1);
    REQUIRE(h->traffic >= (TetraDirect::REFERENCE_TRAFFIC - 1));
    REQUIRE(h->statuses.size() >= 1);
    REQUIRE(h->texts.size() >= 1);
}

/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstDecoder.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Demodulator.hpp"
#include "protocols/DMR/Fec.hpp"
#include "protocols/DMR/Modulator.hpp"

/*
 * The software DMR baseband's modem, end to end: bursts through the
 * modulator, its 48 kHz baseband taken down to the receiver's 24 kHz,
 * through the demodulator and the burst decoder.
 */

using namespace DMR;
using Burst = std::array<uint8_t, BURST_BYTES>;

static constexpr uint8_t COLOR_CODE = 7;
static constexpr size_t SLOT_SYMBOLS_DIRECT = FRAME_SYMBOLS - BURST_SYMBOLS;
static constexpr size_t LEAD_SYMBOLS = 3 * Modulator::CHUNK_SYMBOLS;
static constexpr size_t DECIMATION = Modulator::SAMPLE_RATE
                                   / Demodulator::SAMPLE_RATE;

/**
 * The modulator's baseband, as it goes out.
 */
static void collect(const int16_t *samples, size_t count, void *context)
{
    auto *out = static_cast<std::vector<int16_t> *>(context);
    out->insert(out->end(), samples, samples + count);
}

/**
 * How the receiver gets the baseband.
 */
struct Channel {
    float gain;     ///< Amplitude scale.
    int16_t offset; ///< DC offset.
    float noise;    ///< Standard deviation of the noise.
    bool invert;    ///< Discriminator turned over.
};

static constexpr Channel CLEAN = { 1.0f, 0, 0.0f, false };

/**
 * Modulate bursts and take the baseband down to the receiver's rate.
 *
 * @param bursts: the bursts, each followed by carrier to a frame.
 * @param ch: the channel.
 * @param gap: symbols of carrier after each burst.
 */
static std::vector<int16_t> transmit(const std::vector<Burst> &bursts,
                                     const Channel &ch,
                                     const size_t gap = SLOT_SYMBOLS_DIRECT)
{
    std::vector<int16_t> tx;
    Modulator mod;
    mod.init();
    mod.setSampleSink(collect, &tx);
    REQUIRE(mod.start());

    mod.sendCarrier(LEAD_SYMBOLS);
    for (const Burst &b : bursts) {
        mod.sendBurst(b.data());
        mod.sendCarrier(gap);
    }

    mod.sendCarrier(LEAD_SYMBOLS);
    mod.stop();
    mod.terminate();

    std::mt19937 rng(17);
    std::normal_distribution<float> noise(0.0f, std::max(ch.noise, 1.0f));
    std::vector<int16_t> rx;
    for (size_t i = 0; i < tx.size(); i += DECIMATION) {
        float s = (tx[i] * ch.gain) + ch.offset;
        if (ch.noise > 0.0f)
            s += noise(rng);
        if (ch.invert)
            s = -s;

        rx.push_back(
            static_cast<int16_t>(std::max(-32768.0f, std::min(32767.0f, s))));
    }

    return rx;
}

/**
 * Run the demodulator over a baseband and collect the bursts it found.
 */
static std::vector<Demodulator::Event>
receive(const std::vector<int16_t> &rx, const bool invert = false,
        const Demodulator::Link link = Demodulator::Link::DIRECT)
{
    Demodulator demod;
    demod.setLink(link);
    demod.invertPhase(invert);

    std::vector<Demodulator::Event> events;
    static constexpr size_t BLOCK = 480;
    for (size_t i = 0; i < rx.size(); i += BLOCK) {
        demod.process(&rx[i], std::min(BLOCK, rx.size() - i));

        Demodulator::Event ev;
        while (demod.popEvent(ev))
            events.push_back(ev);
    }

    return events;
}

static Burst dataBurst(const uint8_t dataType, const uint8_t seed,
                       const uint64_t sync = MS_DATA_SYNC)
{
    uint8_t content[24];
    for (size_t i = 0; i < sizeof(content); i++)
        content[i] = static_cast<uint8_t>((seed * 37) + (i * 11));

    Burst b;
    REQUIRE(buildDataBurst(dataType, content, COLOR_CODE, sync, b.data()) == 0);
    return b;
}

static std::vector<Burst> packet()
{
    return {
        dataBurst(DMR_DATA_CSBK, 1),      dataBurst(DMR_DATA_HEADER, 2),
        dataBurst(DMR_DATA_RATE_HALF, 3), dataBurst(DMR_DATA_RATE_3_4, 4),
        dataBurst(DMR_DATA_RATE_HALF, 5),
    };
}

/**
 * Check that the bursts came out as sent, in order, with their syncs.
 *
 * @return bits in error.
 */
static size_t checkBursts(const std::vector<Demodulator::Event> &events,
                          const std::vector<Burst> &sent)
{
    std::vector<Demodulator::Event> found;
    for (const auto &ev : events) {
        if ((ev.type == Demodulator::Event::BURST)
            && (ev.sync != SyncKind::NONE))
            found.push_back(ev);
    }

    REQUIRE(found.size() == sent.size());

    size_t errors = 0;
    for (size_t i = 0; i < sent.size(); i++) {
        for (size_t j = 0; j < BURST_BYTES; j++)
            errors += __builtin_popcount(found[i].burst[j] ^ sent[i][j]);
    }

    return errors;
}

TEST_CASE("DMR modem passes bursts bit for bit", "[dmr][soft][modem]")
{
    const std::vector<Burst> sent = packet();
    const auto events = receive(transmit(sent, CLEAN));

    REQUIRE(checkBursts(events, sent) == 0);
}

TEST_CASE("DMR modem ignores level, DC offset and phase", "[dmr][soft][modem]")
{
    const std::vector<Burst> sent = packet();

    SECTION("weak, offset")
    {
        const Channel ch = { 0.2f, 1500, 0.0f, false };
        REQUIRE(checkBursts(receive(transmit(sent, ch)), sent) == 0);
    }

    SECTION("clipped, inverted and turned back")
    {
        const Channel ch = { 1.6f, -800, 0.0f, true };
        REQUIRE(checkBursts(receive(transmit(sent, ch), true), sent) == 0);
    }
}

TEST_CASE("DMR modem and FEC survive noise", "[dmr][soft][modem]")
{
    const std::vector<Burst> sent = packet();
    const Channel ch = { 1.0f, 0, 1800.0f, false };
    const auto events = receive(transmit(sent, ch));

    // Bit errors there may be, but the codes take them out
    BurstDecoder decoder;
    std::array<struct dmrBurst, BurstDecoder::MAX_BURSTS> out;
    size_t good = 0;
    for (const auto &ev : events) {
        if ((ev.type != Demodulator::Event::BURST)
            || (ev.sync != SyncKind::DATA))
            continue;

        decoder.decode(ev.burst, ev.sync, DMR_SYNC_MS, DMR_SLOT_UNKNOWN, true,
                       out);
        REQUIRE(out[0].colorCode == COLOR_CODE);
        good += out[0].crcOk ? 1 : 0;
    }

    REQUIRE(good == sent.size());
}

TEST_CASE("DMR modem follows a voice superframe without syncs",
          "[dmr][soft][modem]")
{
    const uint8_t lc[LC_BYTES] = { 0x00, 0x00, 0x00, 0x00, 0x00,
                                   0x09, 0x00, 0x00, 0x01 };
    uint8_t coded[16];
    embeddedLcEncode(lc, coded);

    uint8_t payload[VOICE_BYTES];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = static_cast<uint8_t>(i * 29);

    std::vector<Burst> sent;
    for (size_t sf = 0; sf < 2; sf++) {
        for (size_t i = 0; i < 6; i++) {
            Burst b;
            buildVoiceBurst(b.data(), i, COLOR_CODE, MS_VOICE_SYNC, coded,
                            payload);
            sent.push_back(b);
        }
    }

    BurstDecoder decoder;
    std::array<struct dmrBurst, BurstDecoder::MAX_BURSTS> out;
    size_t bursts = 0;
    size_t lcs = 0;
    for (const auto &ev : receive(transmit(sent, CLEAN))) {
        if (ev.type != Demodulator::Event::BURST)
            continue;

        const size_t n = decoder.decode(ev.burst, ev.sync, DMR_SYNC_MS,
                                        DMR_SLOT_UNKNOWN, true, out);
        if (n == 0)
            continue;

        REQUIRE(memcmp(ev.burst, sent[bursts].data(), BURST_BYTES) == 0);
        bursts++;
        if (n == 2) {
            REQUIRE(memcmp(out[1].data, lc, LC_BYTES) == 0);
            lcs++;
        }

        if (bursts == sent.size())
            break;
    }

    REQUIRE(bursts == sent.size());
    REQUIRE(lcs == 2);
}

TEST_CASE("DMR modem loses a transmission that ends", "[dmr][soft][modem]")
{
    const auto events = receive(
        transmit({ dataBurst(DMR_DATA_CSBK, 9) }, CLEAN, 30 * FRAME_SYMBOLS));

    bool lost = false;
    for (const auto &ev : events)
        lost |= (ev.type == Demodulator::Event::LOST);

    REQUIRE(lost);
}

TEST_CASE("DMR modem tells a repeater's timeslots from the CACH",
          "[dmr][soft][modem]")
{
    // A repeater's downlink: a CACH then a burst, every 30 ms, TS1 and TS2
    std::vector<int16_t> tx;
    Modulator mod;
    mod.init();
    mod.setSampleSink(collect, &tx);
    REQUIRE(mod.start());
    mod.sendCarrier(LEAD_SYMBOLS);

    static constexpr size_t SLOTS = 8;
    std::vector<Burst> sent;
    for (size_t i = 0; i < SLOTS; i++) {
        uint8_t cach[CACH_BITS / 8];
        const struct Tact tact = {
            static_cast<uint8_t>(i % 2),
            LCSS_SINGLE,
            true,
        };
        setTact(cach, tact);

        Burst b = dataBurst(DMR_DATA_CSBK, i, BS_DATA_SYNC);
        mod.sendOctets(cach, sizeof(cach));
        mod.sendBurst(b.data());
        sent.push_back(b);
    }

    mod.sendCarrier(LEAD_SYMBOLS);
    mod.stop();
    mod.terminate();

    std::vector<int16_t> rx;
    for (size_t i = 0; i < tx.size(); i += DECIMATION)
        rx.push_back(tx[i]);

    std::vector<Demodulator::Event> found;
    for (const auto &ev : receive(rx, false, Demodulator::Link::REPEATER)) {
        if ((ev.type == Demodulator::Event::BURST)
            && (ev.sync == SyncKind::DATA))
            found.push_back(ev);
    }

    REQUIRE(found.size() == SLOTS);
    for (size_t i = 0; i < SLOTS; i++) {
        REQUIRE(memcmp(found[i].burst, sent[i].data(), BURST_BYTES) == 0);
        REQUIRE(found[i].slot == static_cast<int8_t>(i % 2));
    }
}

TEST_CASE("DMR modem does not take a repeater's bursts in direct mode",
          "[dmr][soft][modem]")
{
    const std::vector<Burst> sent = {
        dataBurst(DMR_DATA_CSBK, 1, BS_DATA_SYNC),
        dataBurst(DMR_DATA_CSBK, 2, BS_DATA_SYNC),
    };

    for (const auto &ev : receive(transmit(sent, CLEAN)))
        REQUIRE(ev.sync == SyncKind::NONE);
}

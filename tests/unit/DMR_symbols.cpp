/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * DMR on a symbol modem: the demodulator fed symbols in place of samples
 * finds the bursts, their syncs and a repeater's timeslots, and the baseband
 * of dmr_symbols.cpp hands them up through interfaces/dmr.h.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <vector>

#include "interfaces/dmr.h"
#include "interfaces/symbolmodem.h"
#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Demodulator.hpp"

using namespace DMR;
using Burst = std::array<uint8_t, BURST_BYTES>;

static constexpr uint8_t COLOR_CODE = 7;
static constexpr int16_t OUTER = 96; // The ID-5100 DSP's soft outer level

/**
 * A stream of symbols, as a symbol modem gives them.
 */
struct Stream {
    std::vector<struct softSymbol> symbols;

    /** Symbols of octets, two bits each: 01 +3, 00 +1, 10 -1, 11 -3. */
    void octets(const uint8_t *bytes, const size_t count, const bool invert)
    {
        static constexpr int8_t LEVEL[] = { +1, +3, -1, -3 };
        for (size_t i = 0; i < count; i++) {
            for (int shift = 6; shift >= 0; shift -= 2) {
                int v = (LEVEL[(bytes[i] >> shift) & 3] * OUTER) / 3;
                push(static_cast<int16_t>(invert ? -v : v), 0);
            }
        }
    }

    /** Symbols of no deviation: the carrier between bursts. */
    void carrier(const size_t count)
    {
        for (size_t i = 0; i < count; i++)
            push(0, 0);
    }

    void push(const int16_t value, const uint8_t flags)
    {
        struct softSymbol s;
        s.value = value;
        s.reliability = SYMBOL_RELIABLE;
        s.flags = flags;
        symbols.push_back(s);
    }
};

static Burst dataBurst(const uint8_t dataType, const uint8_t seed,
                       const uint64_t sync)
{
    uint8_t content[24];
    for (size_t i = 0; i < sizeof(content); i++)
        content[i] = static_cast<uint8_t>((seed * 37) + (i * 11));

    Burst b;
    REQUIRE(buildDataBurst(dataType, content, COLOR_CODE, sync, b.data()) == 0);
    return b;
}

/**
 * Feed a stream to a demodulator a slot at a time, and keep the bursts it
 * found with a sync.
 */
static std::vector<Demodulator::Event> receive(Demodulator &demod,
                                               const Stream &stream)
{
    std::vector<Demodulator::Event> found;
    static constexpr size_t CHUNK = 144;

    for (size_t i = 0; i < stream.symbols.size(); i += CHUNK) {
        const size_t n = std::min(CHUNK, stream.symbols.size() - i);
        demod.symbols(&stream.symbols[i], n, OUTER);

        Demodulator::Event ev;
        while (demod.popEvent(ev)) {
            if ((ev.type == Demodulator::Event::BURST)
                && (ev.sync != SyncKind::NONE))
                found.push_back(ev);
        }
    }

    return found;
}

TEST_CASE("DMR demodulator takes bursts from symbols bit for bit",
          "[dmr][symbols]")
{
    const bool invert = GENERATE(false, true);

    std::vector<Burst> sent;
    Stream s;
    s.carrier(300);
    for (uint8_t i = 0; i < 6; i++) {
        sent.push_back(dataBurst(DMR_DATA_CSBK, i, MS_DATA_SYNC));
        s.octets(sent.back().data(), BURST_BYTES, invert);
        s.carrier(FRAME_SYMBOLS - BURST_SYMBOLS);
    }
    s.carrier(300);

    Demodulator demod;
    demod.invertPhase(invert);
    const auto found = receive(demod, s);

    REQUIRE(found.size() == sent.size());
    for (size_t i = 0; i < sent.size(); i++) {
        REQUIRE(found[i].sync == SyncKind::DATA);
        REQUIRE(memcmp(found[i].burst, sent[i].data(), BURST_BYTES) == 0);
    }
}

TEST_CASE("DMR demodulator tells a repeater's timeslots from symbols",
          "[dmr][symbols]")
{
    static constexpr size_t SLOTS = 8;

    std::vector<Burst> sent;
    Stream s;
    s.carrier(300);
    for (size_t i = 0; i < SLOTS; i++) {
        uint8_t cach[CACH_BITS / 8];
        const struct Tact tact = { static_cast<uint8_t>(i % 2), LCSS_SINGLE,
                                   true };
        setTact(cach, tact);
        sent.push_back(
            dataBurst(DMR_DATA_CSBK, static_cast<uint8_t>(i), BS_DATA_SYNC));
        s.octets(cach, sizeof(cach), false);
        s.octets(sent.back().data(), BURST_BYTES, false);
    }
    s.carrier(300);

    Demodulator demod;
    demod.setLink(Demodulator::Link::REPEATER);
    const auto found = receive(demod, s);

    REQUIRE(found.size() == SLOTS);
    for (size_t i = 0; i < SLOTS; i++) {
        REQUIRE(memcmp(found[i].burst, sent[i].data(), BURST_BYTES) == 0);
        REQUIRE(found[i].slot == static_cast<int8_t>(i % 2));
    }
}

TEST_CASE("DMR demodulator lets a lock go at a break in the symbols",
          "[dmr][symbols]")
{
    Stream s;
    s.carrier(300);
    const Burst b = dataBurst(DMR_DATA_CSBK, 1, MS_DATA_SYNC);
    s.octets(b.data(), BURST_BYTES, false);

    Demodulator demod;
    REQUIRE(receive(demod, s).size() == 1);
    REQUIRE(demod.locked());

    Stream brk;
    brk.push(0, SYMBOL_EMPTY | SYMBOL_BREAK);
    receive(demod, brk);
    REQUIRE(demod.locked() == false);
}

/*
 * The baseband of dmr_symbols.cpp on a symbol modem of the test's own.
 */
static Stream air;
static size_t airPos;
static struct symbolFormat started;
static bool running;

static int srcStart(void *priv, struct symbolFormat *format)
{
    (void)priv;
    started = *format;
    format->outer = OUTER;
    format->idleMs = 250;
    format->trackLevels = false;
    running = true;
    airPos = 0;
    return 0;
}

static void srcStop(void *priv)
{
    (void)priv;
    running = false;
}

static int srcRead(void *priv, struct softSymbol *out, size_t max,
                   uint32_t waitMs)
{
    (void)priv;
    (void)waitMs;
    size_t n = 0;
    while ((n < max) && (airPos < air.symbols.size()))
        out[n++] = air.symbols[airPos++];
    return static_cast<int>(n);
}

static const struct symbol_source_ops SRC = { srcStart, srcStop, srcRead };

extern "C" const struct symbolModem *symbolModem_get(void)
{
    static const struct symbolModem modem = { &SRC, nullptr, nullptr, nullptr };
    return &modem;
}

static std::vector<struct dmrBurst> heard;
static size_t ends;

static enum dmrRxAction onBurst(const struct dmrBurst *burst)
{
    heard.push_back(*burst);
    return DMR_RX_NONE;
}

static void onVoice(const uint8_t *payload)
{
    (void)payload;
}

static void onEnded(const enum dmrCallEnd reason)
{
    (void)reason;
    ends++;
}

static bool onExpired(const long long now)
{
    (void)now;
    return false;
}

static const struct dmr_rx_ops RX_OPS = { onBurst, onVoice, onEnded,
                                          onExpired };

TEST_CASE("DMR baseband on a symbol modem hands up the channel's bursts",
          "[dmr][symbols]")
{
    air = Stream();
    air.carrier(300);
    for (uint8_t i = 0; i < 4; i++) {
        const Burst b = dataBurst(DMR_DATA_CSBK, i, MS_DATA_SYNC);
        air.octets(b.data(), BURST_BYTES, false);
        air.carrier(FRAME_SYMBOLS - BURST_SYMBOLS);
    }
    air.carrier(300);
    heard.clear();

    struct dmrConfig cfg = {};
    cfg.access = DMR_ACCESS_DIRECT;
    cfg.colorCode = COLOR_CODE;
    cfg.timeslot = 1;
    cfg.ownId = 3100001;
    dmr_init(&cfg, &RX_OPS);

    // The stream a modem picks DMR's physical layer by
    REQUIRE(running);
    REQUIRE(started.symbolRate == SYMBOL_RATE);
    REQUIRE(started.deviation == 1944);
    REQUIRE(started.levels == 4);
    REQUIRE(started.pulse == SYMBOL_PULSE_RRC);

    for (size_t i = 0; i < 40; i++)
        dmr_task();

    REQUIRE(heard.size() == 4);
    for (const auto &b : heard) {
        REQUIRE(b.kind == DMR_BURST_DATA);
        REQUIRE(b.dataType == DMR_DATA_CSBK);
        REQUIRE(b.colorCode == COLOR_CODE);
    }

    // It does not transmit
    REQUIRE(dmr_txReadiness() == DMR_TX_UNABLE);
    REQUIRE(dmr_sendData(nullptr, 1) == -ENOTSUP);

    dmr_terminate();
    REQUIRE(running == false);

    // Another colour code is another channel
    air.symbols.clear();
    const Burst other = dataBurst(DMR_DATA_CSBK, 9, MS_DATA_SYNC);
    air.carrier(300);
    air.octets(other.data(), BURST_BYTES, false);
    air.carrier(300);
    heard.clear();
    cfg.colorCode = 3;
    dmr_init(&cfg, &RX_OPS);
    for (size_t i = 0; i < 10; i++)
        dmr_task();
    REQUIRE(heard.empty());
    dmr_terminate();
}
